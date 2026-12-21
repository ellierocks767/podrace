// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>

#include "Common/CommonTypes.h"
#include "Core/Orca/Session/Session.h"
#include "InputCommon/GCPadStatus.h"

namespace Core
{
class System;
}

// A Podrace solo run (Orca::SoloRun): the launcher's Play solo, with no link and no session. Each
// frame boundary reads the pads once, right before the SI relatch, so the game sees them on the
// frame they were read: no input delay and no rollback. The game's port 1 is the player's own
// controller (Rollback.cpp, ReadLocalPad), its port 2 the GameCube adapter's port 2, so two players
// can share one adapter.
//
// The launcher records it as it does a link run, with the same variables (LinkMatch.h):
//   ORCA_LINK_RECORD=<file>               the run's pads and RAM checksums, a YG_PADREC recording
//                                         that LinkReplay.h plays back and checks
//   ORCA_LINK_WATCH, ORCA_LINK_WATCH_OUT  the RAM it splits replays by (RamWatch.h)
namespace Rollback::SoloRun
{
// At each frame boundary, on the CPU thread, before the SI relatch. `local` is the player's own
// controller; `reset` is set while the reset button is held (RequestSyncedReset).
void OnBoundary(Core::System& system, const GCPadStatus& local, bool reset);

// The game's port 2 in a solo run or a spectated one (LinkMatch.h, ORCA_LINK_SPECTATE): the
// GameCube adapter's port 2 when a controller is plugged in there, else Dolphin's port 2 mapping,
// unplugged while its device is.
Orca::Net::Pad PortTwoPad();

// The pad for the game's `port` this frame, reset bit included; nullopt before the first boundary
// or for ports 3 and 4.
std::optional<GCPadStatus> Pad(int port);
}  // namespace Rollback::SoloRun
