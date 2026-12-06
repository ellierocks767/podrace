// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/RamWatch.h"

#include <cstdlib>
#include <span>
#include <string_view>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include "Common/Logging/Log.h"
#include "Core/HW/Memmap.h"
#include "Core/System.h"
#include "VideoCommon/OnScreenDisplay.h"

namespace Rollback
{
std::vector<RamWatch::Range> RamWatch::Parse(const std::string& spec)
{
  std::vector<Range> ranges;
  u32 total = 0;
  size_t at = 0;
  while (at < spec.size())
  {
    size_t comma = spec.find(',', at);
    if (comma == std::string::npos)
      comma = spec.size();
    const std::string item = spec.substr(at, comma - at);
    at = comma + 1;
    const size_t colon = item.find(':');
    if (colon == std::string::npos)
      return {};
    char* end = nullptr;
    const unsigned long address = std::strtoul(item.c_str(), &end, 16);
    if (end != item.c_str() + colon)
      return {};
    const int size = std::atoi(item.c_str() + colon + 1);
    // MEM1 is 24 MiB at 0x80000000.
    if (size <= 0 || size > 64 || address < 0x80000000ul || address + size > 0x81800000ul)
      return {};
    total += static_cast<u32>(size);
    ranges.push_back({static_cast<u32>(address), static_cast<u32>(size)});
    if (ranges.size() > 32 || total > 256)
      return {};
  }
  return ranges;
}

bool RamWatch::Open(const std::string& spec, const std::string& path)
{
  auto ranges = Parse(spec);
  if (ranges.empty())
  {
    ERROR_LOG_FMT(ROLLBACK, "RAM watch: \"{}\" isn't <hex address>:<size>,... in MEM1", spec);
    return false;
  }
  if (!m_out.Open(path, "wb") || !m_out.WriteString(fmt::format("# {}\n", spec)))
  {
    ERROR_LOG_FMT(ROLLBACK, "RAM watch: couldn't write {}", path);
    m_out.Close();
    return false;
  }
  m_ranges = std::move(ranges);
  return true;
}

void RamWatch::EnableRoomTimer(const std::string& spec)
{
  if (spec != "802E1CB8:1,804093B0:4,804093AC:4,80409118:4,801BB45D:1,801DC964:16")
    return;
  m_ranges = Parse(spec);
  m_timer.emplace();
}

void RamWatch::UpdateRoomTimer(int frame, const std::vector<u8>& bytes)
{
  auto& timer = *m_timer;
  const auto word = [&](size_t offset) {
    return (u32(bytes[offset]) << 24) | (u32(bytes[offset + 1]) << 16) |
           (u32(bytes[offset + 2]) << 8) | bytes[offset + 3];
  };
  const u32 pending = word(1);
  const u32 level = word(5);
  if (level >= 123)
  {
    timer = RoomTimer{};
    OSD::DiscardTypedMessage(OSD::MessageType::Lsw1RoomTimer);
    return;
  }

  // Baby Timer uses the pending-level word at 0x804093B0 to wait out a load.
  // Freeze on the request and start a new clock when the next room is ready.
  const std::string_view door_bytes(reinterpret_cast<const char*>(bytes.data() + 14), 16);
  const std::string_view door = door_bytes.substr(0, door_bytes.find('\0'));
  const bool maul_outro = level >= 44 && level <= 50 && door == "door_8" && bytes[13] == 1;
  const bool lap_door = door == "door_A" || door == "door_B";
  const bool lap_status = lap_door || (timer.last_lap_door && door.empty());
  const bool finishing = (bytes[0] == 1 && !lap_status) || maul_outro;
  if (pending != 0xffffffffu || finishing)
  {
    if (timer.running)
      timer.elapsed = frame - timer.start;
    timer.running = false;
    timer.waiting_for_load |= pending != 0xffffffffu;
  }
  else if (timer.waiting_for_load || timer.level != static_cast<int>(level))
  {
    timer = RoomTimer{static_cast<int>(level), frame, 0, true, false};
  }
  timer.last_lap_door = lap_door;
  if (timer.level == -1)
    return;
  if (timer.running)
    timer.elapsed = frame - timer.start;

  const int ms = timer.elapsed % 60 * 1000 / 60;
  // Keep the last time visible while the emulator is paused or waiting on a load.
  constexpr u32 hold_ms = 24 * 60 * 60 * 1000;
  OSD::AddTypedMessage(
      OSD::MessageType::Lsw1RoomTimer,
      fmt::format("Room  {}:{:02}.{:03}", timer.elapsed / 3600, timer.elapsed / 60 % 60, ms),
      hold_ms);
}

void RamWatch::Sample(Core::System& system, int frame)
{
  if (!m_out.IsOpen() && !m_timer)
    return;
  const Memory::MemoryManager& memory = system.GetMemory();
  std::vector<u8>& bytes = m_pending[frame];
  bytes.clear();
  for (const Range& range : m_ranges)
  {
    const std::span<u8> span = memory.GetSpanForAddress(range.address);
    if (span.size() >= range.size)
      bytes.insert(bytes.end(), span.begin(), span.begin() + range.size);
    else
      bytes.insert(bytes.end(), range.size, 0);
  }
}

void RamWatch::Write(int final_frame)
{
  if (!m_out.IsOpen() && !m_timer)
    return;
  bool wrote = false;
  for (auto it = m_pending.begin(); it != m_pending.end() && it->first < final_frame;
       it = m_pending.erase(it))
  {
    if (m_timer)
      UpdateRoomTimer(it->first, it->second);
    if (!m_out.IsOpen() || it->second == m_last)
      continue;
    const std::string line = fmt::format("{} {:02x}\n", it->first, fmt::join(it->second, ""));
    if (!m_out.WriteString(line))
    {
      ERROR_LOG_FMT(ROLLBACK, "RAM watch: couldn't write; it stops at frame {}", it->first);
      m_out.Close();
      continue;
    }
    m_last = it->second;
    wrote = true;
  }
  if (wrote && m_out.IsOpen())
    m_out.Flush();
}

void RamWatch::Close()
{
  m_out.Close();
  m_pending.clear();
  if (m_timer)
    OSD::DiscardTypedMessage(OSD::MessageType::Lsw1RoomTimer);
  m_timer.reset();
}
}  // namespace Rollback
