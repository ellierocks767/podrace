// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/RamWatch.h"

#include <array>
#include <cstdlib>
#include <span>
#include <string_view>
#include <utility>

#include <fmt/format.h>
#include <fmt/ranges.h>
#include <picojson.h>

#include "Common/Logging/Log.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/SafeJson.h"
#include "Core/System.h"
#include "VideoCommon/OnScreenDisplay.h"

namespace Rollback
{
namespace
{
// Story chapter level-table ranges, matching Launcher/podrace/src/replays.rs and the autosplitter.
constexpr std::array<std::pair<int, int>, 18> kChapters = {{
    {0, 6},      // Negotiations
    {7, 13},     // Invasion of Naboo
    {14, 22},    // Escape from Naboo
    {23, 32},    // Mos Espa Podrace
    {33, 43},    // Retake Theed Palace
    {44, 50},    // Darth Maul
    {52, 61},    // Discovery on Kamino
    {62, 71},    // Droid Factory
    {72, 75},    // Jedi Battle
    {76, 78},    // Gunship Cavalry
    {79, 83},    // Count Dooku
    {86, 87},    // Battle over Coruscant
    {88, 97},    // Chancellor in Peril
    {98, 99},    // General Grievous
    {100, 104},  // Defense of Kashyyyk
    {105, 110},  // Ruin of the Jedi
    {111, 115},  // Darth Vader
    {119, 122},  // Bonus
}};
constexpr int kPodraceChapter = 3;
constexpr int kMaulChapter = 5;
// How long to hold a finished split when no level load follows (e.g. Podrace laps).
constexpr int kNonLoadHoldFrames = 180;

int ChapterOf(int level)
{
  for (size_t i = 0; i < kChapters.size(); ++i)
  {
    if (level >= kChapters[i].first && level <= kChapters[i].second)
      return static_cast<int>(i);
  }
  return -1;
}
}  // namespace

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

void RamWatch::EnableRoomTimer(const std::string& spec, const std::string& rules)
{
  if (spec != "802E1CB8:1,804093B0:4,804093AC:4,80409118:4,801BB45D:1,801DC964:16")
    return;
  picojson::value json;
  if (!Orca::Json::ParseJson(rules, &json) || !json.is<picojson::array>())
    return;

  std::vector<RoomRule> parsed;
  const auto index = [](const picojson::value& value) -> int {
    if (!value.is<double>())
      return -1;
    const double number = value.get<double>();
    return number >= 0 && number < 123 ? static_cast<int>(number) : -1;
  };
  for (const auto& entry : json.get<picojson::array>())
  {
    if (!entry.is<picojson::array>())
      return;
    const auto& fields = entry.get<picojson::array>();
    if (fields.size() != 4 || !fields[2].is<std::string>())
      return;
    const int first = index(fields[0]);
    const int last = index(fields[1]);
    if (first < 0 || first > last)
      return;
    const auto& kind = fields[2].get<std::string>();
    if (kind == "level" && index(fields[3]) >= 0)
      parsed.push_back({first, last, index(fields[3]), {}, false});
    else if ((kind == "in" || kind == "out") && fields[3].is<std::string>())
      parsed.push_back({first, last, -1, fields[3].get<std::string>(), kind == "out"});
    else
      return;
  }
  m_room_rules = std::move(parsed);
  m_ranges = Parse(spec);
  m_timer.emplace();
}

void RamWatch::ResetRoomSplitsIfChapterChanged(int level)
{
  if (ChapterOf(m_timer->loaded) != ChapterOf(level))
  {
    m_timer->laps = 0;
    for (auto& rule : m_room_rules)
      rule.taken = false;
  }
}

bool RamWatch::IsRoomSplit(int level, int pending, std::string_view door)
{
  auto& timer = *m_timer;
  const bool moved = door != timer.door;
  if (ChapterOf(level) == kPodraceChapter && moved && door == "door_B" && ++timer.laps <= 2)
    return true;

  for (auto& rule : m_room_rules)
  {
    const bool here = (level >= rule.first && level <= rule.last) ||
                      (pending >= rule.first && pending <= rule.last);
    const bool reached =
        rule.level >= 0 ?
            level == rule.level && level != timer.loaded :
            here && moved && (rule.leave ? timer.door == rule.door : door == rule.door);
    if (reached && !rule.taken)
    {
      rule.taken = true;
      return true;
    }
  }
  return false;
}

void RamWatch::UpdateRoomTimer(int frame, const std::vector<u8>& bytes)
{
  if (bytes.size() < 30)
    return;
  auto& timer = *m_timer;
  const auto word = [&](size_t offset) {
    return (u32(bytes[offset]) << 24) | (u32(bytes[offset + 1]) << 16) |
           (u32(bytes[offset + 2]) << 8) | bytes[offset + 3];
  };
  const int pending = static_cast<int>(word(1));
  const int level = static_cast<int>(word(5));
  const bool new_game = word(9) != 0;
  if (level < 0 || pending == 124 || (level == 124 && !new_game))
  {
    if (timer.level >= 0 || timer.any_percent)
      OSD::DiscardTypedMessage(OSD::MessageType::Lsw1RoomTimer);
    timer = RoomTimer{};
    for (auto& rule : m_room_rules)
      rule.taken = false;
    return;
  }
  if (new_game && !timer.new_game)
  {
    timer = RoomTimer{};
    timer.any_percent = true;
    timer.segment_start = frame;
    for (auto& rule : m_room_rules)
      rule.taken = false;
  }
  timer.new_game = new_game;

  // Baby Timer uses this pending-level word to wait out a load.
  const std::string_view door_bytes(reinterpret_cast<const char*>(bytes.data() + 14), 16);
  const std::string_view door = door_bytes.substr(0, door_bytes.find('\0'));
  const int chapter = ChapterOf(level);
  const bool maul = chapter == kMaulChapter;
  const bool maul_outro = maul && door == "door_8" && bytes[13] == 1;
  const bool lap_door = door == "door_A" || door == "door_B";
  const bool lap_status = lap_door || (timer.last_lap_door && door.empty());
  const bool status = bytes[0] == 1;

  if (timer.any_percent)
  {
    ResetRoomSplitsIfChapterChanged(level);
    const bool chapter_end = !timer.status && status && !lap_status && !maul;
    const bool room_end = !chapter_end && !maul_outro && IsRoomSplit(level, pending, door);
    if (!timer.finished && (chapter_end || maul_outro || room_end))
    {
      timer.elapsed = frame - timer.segment_start;
      timer.segment_start = frame;
      timer.finished = maul_outro;
      if (chapter_end)
      {
        timer.waiting_for_chapter = true;
        timer.finished_chapter = chapter;
        timer.left_chapter = false;
        timer.hold_until_load = false;
      }
      else if (!maul_outro)
      {
        // Hold the finished split time through door fades and loads, or briefly when a split
        // doesn't load another room (such as Podrace laps).
        timer.waiting_for_chapter = false;
        timer.hold_until_load = true;
        timer.hold_saw_load = pending >= 0;
        timer.hold_level = level;
        timer.hold_deadline = frame + kNonLoadHoldFrames;
      }
      if (level < 123)
        timer.level = level;
    }
    else if (!timer.finished)
    {
      if (timer.waiting_for_chapter)
      {
        if (chapter != timer.finished_chapter)
          timer.left_chapter = true;
        if (pending < 0 && chapter >= 0 && timer.left_chapter)
          timer.waiting_for_chapter = false;
      }
      if (timer.hold_until_load)
      {
        if (pending >= 0)
          timer.hold_saw_load = true;
        const bool loaded_next = pending < 0 && (timer.hold_saw_load || level != timer.hold_level);
        if (loaded_next || (!timer.hold_saw_load && frame >= timer.hold_deadline))
          timer.hold_until_load = false;
      }
      if (!timer.waiting_for_chapter && !timer.hold_until_load && pending < 0 && level < 123)
        timer.elapsed = frame - timer.segment_start;
    }
  }
  else if (level >= 123)
  {
    if (timer.level >= 0)
      OSD::DiscardTypedMessage(OSD::MessageType::Lsw1RoomTimer);
    timer = RoomTimer{};
    return;
  }
  else
  {
    // A loaded save has no previous Any% split. Time actual room loads for practice.
    if (pending >= 0 || (status && !lap_status) || maul_outro)
    {
      if (timer.running)
        timer.elapsed = frame - timer.start;
      timer.running = false;
      timer.waiting_for_load |= pending >= 0;
    }
    else if (timer.waiting_for_load || timer.level != level)
    {
      timer.start = frame;
      timer.elapsed = 0;
      timer.running = true;
      timer.waiting_for_load = false;
    }
    if (timer.running)
      timer.elapsed = frame - timer.start;
  }
  timer.status = status;
  timer.last_lap_door = lap_door;
  timer.door = door;
  timer.loaded = level;
  if (level < 123 && (pending < 0 || timer.level >= 0))
    timer.level = level;
  if (timer.level < 0)
    return;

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
