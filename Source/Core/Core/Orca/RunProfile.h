// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>

#include "Common/CommonTypes.h"

namespace Core
{
class System;
}

// A full run's cost, frame by frame, for tuning the shipped shader seed and JIT warm-up.
// ORCA_PROFILE_OUT=<path> turns it on (meant for replay playback; see
// Tools/podrace/profile-replay.sh). It writes:
//
//   <path>          CSV, one row per forward frame:
//                   frame,level,pending,wall_us,blocks,flushes,new_pipelines,sync_compiles,
//                   sync_compile_us,new_efb_copies,game_us,busy_us,shown_us
//                   wall_us is the time since the previous forward boundary; under an unthrottled
//                   replay it is what the frame cost this machine. blocks are JIT blocks
//                   finalized, flushes full JIT cache clears, new_pipelines GX pipeline UIDs the
//                   shader cache didn't know, sync_compiles on-demand pipeline compiles that
//                   blocked the frame. game_us is the frame's emulated time (16683 at 60 fps) and
//                   busy_us the part of it the game's CPU wasn't idle. shown_us is the time
//                   between the last two new pictures, or 0 if the frame showed none.
//   <path>.blocks   CSV of each JIT block's first compile: effective,physical,frame,level
//
// Observation only: host time and counters, never read by emulation.
namespace Orca::RunProfile
{
bool Enabled();

// JIT (CPU thread).
void NoteBlock(u32 effective, u32 physical);
void NoteFlush();
// Shader cache (video thread or CPU thread).
void NoteNewPipeline();
void NoteSyncCompile(std::chrono::nanoseconds time);
void NoteNewEFBCopy();
// A new picture was shown (not a repeat of the last one).
void NoteShown();

// A forward frame boundary (not a re-run).
void OnBoundary(Core::System& system);
}  // namespace Orca::RunProfile
