// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/RamWatch.h"

#include <cstdlib>
#include <span>
#include <utility>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include "Common/Logging/Log.h"
#include "Core/HW/Memmap.h"
#include "Core/System.h"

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

void RamWatch::Sample(Core::System& system, int frame)
{
  if (!m_out.IsOpen())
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
  if (!m_out.IsOpen())
    return;
  bool wrote = false;
  for (auto it = m_pending.begin(); it != m_pending.end() && it->first < final_frame;
       it = m_pending.erase(it))
  {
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
}
}  // namespace Rollback
