// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>

namespace Core
{
class System;
}

namespace Orca::UX
{
class GuestMemory;
}

// Detects when one player is dropped out in LEGO Star Wars: The Video Game (GameCube NTSC-U,
// GL5E4F) and gameplay is in a state where LSW1's input loop (fn_8009ED84, game/main.c) only checks
// that port's Start button for drop-in (mode 2) or ignores it completely (mode 0).
//
// Nothing here writes guest memory: reads only, so it cannot alter emulation.
namespace Orca::Lsw1
{
// Returns the dropped-out seat (0 or 1) when exactly one player is joined and active gameplay is
// running (no menu, pause, cutscene, status/title area, or pending level transition). Returns
// std::nullopt whenever both players are active, neither is active, or non-gameplay screens are up.
std::optional<int> DroppedOutSeat(const Orca::UX::GuestMemory& memory);

// Convenience wrapper for the CPU thread at a frame boundary (checks that GL5E4F is active).
std::optional<int> DroppedOutSeat(Core::System& system);
}  // namespace Orca::Lsw1
