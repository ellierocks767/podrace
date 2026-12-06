// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>

namespace Core
{
class System;
}

// Plays back a Podrace run the launcher recorded (ORCA_LINK_RECORD, LinkMatch.h): both seats'
// recorded pads at each frame boundary, checking
// the run's own RAM checksums so a replay that drifts says so instead of playing on wrong.
//
// The launcher starts Orca with the run's disc and Gecko codes (ORCA_LINK_GECKO) and:
//   ORCA_SESSION=1
//   ORCA_LINK_REPLAY=<file>       the recording
//   ORCA_LINK_REPLAY_START=<frame> first frame on the clip timeline (default 0)
//   ORCA_LINK_REPLAY_FROM=<frame> frames before it run unseen, silent and unthrottled (default 0)
//   ORCA_LINK_REPLAY_TO=<frame>   close the game after this frame (default: the recording's end)
//   ORCA_LINK_WATCH, ORCA_LINK_WATCH_OUT  as in a link run (RamWatch.h): logs the replay's RAM, to
//                                 split a recording made without it
// and reads its status on stdout as LinkMatch's "lk" lines: "seeking" (detail
// "<begin>/<frame>/<target>", every second of game time), "playing", "paused", and "ended" with the
// reason. Timeline clicks seek within the running process using local checkpoints.
namespace Rollback::LinkReplay
{
// ORCA_LINK_REPLAY is set in a session that isn't a link run.
bool Enabled();

// Controls drawn over the replay picture. Pointer coordinates are fractions of the window size.
void DrawControls();
bool ClickControls(float x, float y);

// Present an occasional frame during fast-forward so the timeline can display progress.
bool ShowSeekPreview();

// At each frame boundary, on the CPU thread, like LinkMatch::OnBoundary.
std::optional<int> OnBoundary(Core::System& system);
}  // namespace Rollback::LinkReplay
