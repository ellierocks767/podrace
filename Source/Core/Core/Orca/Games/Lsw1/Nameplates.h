// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "Common/CommonTypes.h"

struct ImDrawList;

namespace Core
{
class CPUThreadGuard;
}

namespace Orca::UX
{
class GuestMemory;
}

// Co-op nametags for LEGO Star Wars (GameCube NTSC-U GL5E4F), so anyone watching a stream can
// tell the players apart.
//
// The game draws them itself. Tools/podrace/lsw1-nametags/nametags.c is PowerPC code that gen.py
// links into the dead title-movie player and writes into Data/Sys/Orca/GL5E4F.patches. The HUD
// pass calls it after the game projects its floating text, and it draws each joined player's name
// over their head (or over the game's portrait bubble) with the game's own text renderer, in the
// seat's HUD colour. So the names are part of the game's picture: its font, its frame, under its
// menus, in replays and rollback alike, at no host cost.
//
// The host's only part is the block below: the room's on/off switch and the two names, written
// at each frame boundary once the code is in place. Both peers write the same bytes (the names
// and the switch come from the room, ORCA_NAME_P1/P2 and ORCA_NAMEPLATES), so the block, like
// the tags' own easing state beside it, is part of the synced game.
namespace Orca::UX::Lsw1
{
inline constexpr std::string_view GAME_ID = "GL5E4F";

// fn_8010CA18 (the FMV callback setter), which Podrace's patches make return at once; the rest
// of its body is free. The tags keep their state at 0x8010CA28 and read this block.
inline constexpr u32 kFmvEntry = 0x8010CA18;
inline constexpr u32 kBlr = 0x4E800020;
inline constexpr u32 kNametagHost = 0x8010CAF0;
inline constexpr u32 kNametagMagic = 0x4E544147;  // 'NTAG'
// Bytes per name, the terminator included.
inline constexpr std::size_t kNameField = 32;
inline constexpr std::size_t kNametagHostSize = 8 + 2 * kNameField;
// The most characters a name keeps; the room servers cut names to this many too.
inline constexpr std::size_t kNameChars = 24;

using Names = std::array<std::string, 2>;

// A name as the game draws it: trimmed, Latin letters without their accents, other characters
// the game's font lacks dropped, at most kNameChars characters; "P1"/"P2" if nothing is left. The
// game's font has printable ASCII; `~` starts its colour codes, so it becomes `-`.
std::string Shown(std::string_view raw, int port);

// The block nametags.c reads: magic, enable, then each name in a 32-byte zero-padded field.
std::array<u8, kNametagHostSize> NametagHost(const Names& names, bool enabled);
// Writes the block once the patches have freed its space (fn_8010CA18 returns at once), only the
// words that differ. Returns whether the block is in place.
bool WriteNametagHost(GuestMemory& memory, const Names& names, bool enabled);
// At each frame boundary, first runs and re-runs, after the game patches: the launcher's names
// and switch (ORCA_NAME_P1/P2, ORCA_NAMEPLATES=off) for LSW1, nothing for other games.
void WriteNametags(const Core::CPUThreadGuard& guard);

// Whether the game's own bottom-right FPS HUD (fn_800D8038) would draw on this frame:
// level has HUD on, not HUD-off, not in a cutscene, and not in menu 0x18.
bool FpsHudVisible(GuestMemory& memory);

// At each shown frame boundary (CPU thread): the FPS HUD's visibility, for the room timer. Clear
// drops everything.
void Sample(const Core::CPUThreadGuard& guard);
void Clear();
// Host-side room timer text (e.g. "0:15.700"), shown at the in-game FPS HUD spot while
// FpsHudVisible is true. Cleared with std::nullopt or Clear().
void SetRoomTimer(std::optional<std::string> text);
std::optional<std::string> CurrentRoomTimer();

// `x,y,w,h` is the presented picture in output pixels.
void DrawRoomTimer(ImDrawList* dl, float x, float y, float w, float h);
// The timer's font (Podrace Menu), registered with the on-screen ImGui atlas before its first
// frame and cleared on shutdown.
void LoadFont();
void ClearFont();
}  // namespace Orca::UX::Lsw1
