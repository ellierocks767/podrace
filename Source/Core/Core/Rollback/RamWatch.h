// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"
#include "Common/IOFile.h"

namespace Core
{
class System;
}

// RAM a Podrace launcher splits a run's replay by (the autosplitter's values), logged as each
// frame becomes final: "# <ranges>", then "<frame> <hex bytes>" whenever the bytes at a frame's
// start differ from the last line's. A link run writes it beside its recording (LinkMatch.h,
// ORCA_LINK_WATCH); a replay can write it again (LinkReplay.h), so the two must match.
namespace Rollback
{
class RamWatch
{
public:
  // `spec`: "<hex address>:<size>,..." in MEM1, at most 32 ranges and 256 bytes in all. False,
  // logged, if it is malformed or `path` can't be written.
  bool Open(const std::string& spec, const std::string& path);
  void EnableRoomTimer(const std::string& spec);
  bool IsOpen() const { return m_out.IsOpen(); }
  // The bytes at the start of `frame`, about to run. A rollback's re-runs sample their frames
  // again, so a frame's bytes are final once the frame is.
  void Sample(Core::System& system, int frame);
  // Writes the frames before `final_frame`.
  void Write(int final_frame);
  void Close();

  struct Range
  {
    u32 address = 0;
    u32 size = 0;
  };
  // Empty if malformed.
  static std::vector<Range> Parse(const std::string& spec);

private:
  void UpdateRoomTimer(int frame, const std::vector<u8>& bytes);

  struct RoomTimer
  {
    int level = -1;
    int start = 0;
    int elapsed = 0;
    bool running = false;
    bool waiting_for_load = true;
    bool last_lap_door = false;
  };
  std::optional<RoomTimer> m_timer;
  std::vector<Range> m_ranges;
  File::IOFile m_out;
  std::map<int, std::vector<u8>> m_pending;
  std::vector<u8> m_last;
};
}  // namespace Rollback
