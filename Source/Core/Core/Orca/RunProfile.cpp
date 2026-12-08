// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/RunProfile.h"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_set>

#include <fmt/format.h>

#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Core/Rollback/PodraceReplay.h"

namespace Orca::RunProfile
{
namespace
{
struct State
{
  bool enabled = false;
  File::IOFile frames;
  File::IOFile blocks;
  std::unordered_set<u64> seen_blocks;
  int frame = 0;
  s32 level = -1;
  std::chrono::steady_clock::time_point last{};
  bool has_last = false;
};

std::atomic<u64> s_blocks{0};
std::atomic<u64> s_flushes{0};
std::atomic<u64> s_new_pipelines{0};
std::atomic<u64> s_sync_compiles{0};
std::atomic<s64> s_sync_compile_ns{0};
std::atomic<u64> s_new_efb_copies{0};
std::mutex s_mutex;

State& TheState()
{
  static State* state = [] {
    auto* s = new State;
    const char* out = std::getenv("ORCA_PROFILE_OUT");
    if (out && *out)
    {
      s->frames.Open(out, "wb");
      s->blocks.Open(std::string(out) + ".blocks", "wb");
      s->enabled = s->frames.IsOpen() && s->blocks.IsOpen();
      if (s->enabled)
      {
        constexpr std::string_view frames_header =
            "frame,level,pending,wall_us,blocks,flushes,new_pipelines,sync_compiles,"
            "sync_compile_us,new_efb_copies\n";
        constexpr std::string_view blocks_header = "effective,physical,frame,level\n";
        s->frames.WriteString(frames_header);
        s->blocks.WriteString(blocks_header);
        NOTICE_LOG_FMT(CORE, "Run profile: writing {}", out);
      }
      else
      {
        ERROR_LOG_FMT(CORE, "Run profile: can't write {}", out);
      }
    }
    return s;
  }();
  return *state;
}
}  // namespace

bool Enabled()
{
  return TheState().enabled;
}

void NoteBlock(u32 effective, u32 physical)
{
  State& s = TheState();
  if (!s.enabled)
    return;
  s_blocks.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard lock(s_mutex);
  if (s.seen_blocks.insert((u64{effective} << 32) | physical).second)
    s.blocks.WriteString(fmt::format("{:08x},{:08x},{},{}\n", effective, physical, s.frame, s.level));
}

void NoteFlush()
{
  if (Enabled())
    s_flushes.fetch_add(1, std::memory_order_relaxed);
}

void NoteNewPipeline()
{
  if (Enabled())
    s_new_pipelines.fetch_add(1, std::memory_order_relaxed);
}

void NoteSyncCompile(std::chrono::nanoseconds time)
{
  if (!Enabled())
    return;
  s_sync_compiles.fetch_add(1, std::memory_order_relaxed);
  s_sync_compile_ns.fetch_add(time.count(), std::memory_order_relaxed);
}

void NoteNewEFBCopy()
{
  if (Enabled())
    s_new_efb_copies.fetch_add(1, std::memory_order_relaxed);
}

void OnBoundary(Core::System& system)
{
  State& s = TheState();
  if (!s.enabled)
    return;
  const auto now = std::chrono::steady_clock::now();
  const s64 wall_us =
      s.has_last ? std::chrono::duration_cast<std::chrono::microseconds>(now - s.last).count() :
                   0;
  s.last = now;
  s.has_last = true;

  s32 pending = -1;
  std::lock_guard lock(s_mutex);
  if (const auto progress = Rollback::PodraceReplay::ReadLsw1Progress(system))
  {
    s.level = progress->level;
    pending = progress->pending;
  }
  s.frames.WriteString(fmt::format(
      "{},{},{},{},{},{},{},{},{},{}\n", s.frame, s.level, pending, wall_us,
      s_blocks.exchange(0, std::memory_order_relaxed),
      s_flushes.exchange(0, std::memory_order_relaxed),
      s_new_pipelines.exchange(0, std::memory_order_relaxed),
      s_sync_compiles.exchange(0, std::memory_order_relaxed),
      s_sync_compile_ns.exchange(0, std::memory_order_relaxed) / 1000,
      s_new_efb_copies.exchange(0, std::memory_order_relaxed)));
  // Playback ends by closing the game, so keep at most a second unwritten.
  if (++s.frame % 60 == 0)
  {
    s.frames.Flush();
    s.blocks.Flush();
  }
}
}  // namespace Orca::RunProfile
