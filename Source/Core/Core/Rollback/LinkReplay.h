// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <optional>

#include "InputCommon/GCPadStatus.h"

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
// reason.
namespace Rollback::LinkReplay
{
enum class ReplayKey
{
  Space,
  K,
  J,
  L,
  Left,
  Right,
  Comma,
  Period,
  Minus,
  Plus,
  Zero,
  N,
  P,
  PageUp,
  PageDown,
  Home,
  Q,
  Escape,
};

// ORCA_LINK_REPLAY is set in a session that isn't a link run.
bool Enabled();

// Controls drawn over the replay picture.
void DrawControls();

// Pointer events with coordinates as fractions [0, 1] of the window size.
// Returns true if the replay bar consumed the event.
bool PointerMove(float x, float y);
bool PointerButton(float x, float y, bool down);
// Convenience wrapper for a single left-click press+release.
bool ClickControls(float x, float y);

// Keyboard shortcut event in replay mode. Returns true if consumed.
bool KeyEvent(ReplayKey key, bool repeat = false);

// Present an occasional frame during fast-forward so the timeline can display progress.
bool ShowSeekPreview();

// Skip rendering intermediate frames during fast playback (>1x) so VSync does not cap speed.
bool SkipRenderFrame();

// Mute audio while paused, seeking, or playing at non-1x speed.
bool MuteAudio();

// At each frame boundary, on the CPU thread, like LinkMatch::OnBoundary.
std::optional<int> OnBoundary(Core::System& system,
                              const std::function<GCPadStatus()>& read_local_pad = {});
}  // namespace Rollback::LinkReplay
