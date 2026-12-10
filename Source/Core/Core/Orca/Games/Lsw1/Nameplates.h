// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

// Co-op nameplates for LEGO Star Wars (GameCube NTSC-U GL5E4F), so anyone watching a stream can
// tell the players apart. While the game shows its HUD, each joined (dropped-in)
// player's name floats over their character, with the game's down arrow to their head. Both are
// drawn as the game draws its own text: its lettering (Podrace Menu, from LEGO_FONT_06) in a thick
// black outline, no backdrop, tinted toward the seat colour (P1 blue, P2 green, as in the
// launcher) the way Text3D tints its white letters. A player the game can't see would get the
// game's portrait bubble, a round icon in a P1/P2 ring; GL5E4F.patches skips that draw in every
// session (it has to be both games, as the RAM checksum covers the code) and Podrace draws a ring
// of the same size there instead, in the seat colour around "P1"/"P2", with the name above it.
// The game also shows the bubble over a player in plain view for a while after a respawn or a
// character swap; there the usual name stands in for it.
// Nothing shows while a menu (the pause menu) is up, or for a player off camera, which in play
// only happens in camera pans and cuts.
//
// The launcher passes the names (ORCA_NAME_P1, ORCA_NAME_P2); a port without one reads "P1"/"P2".
// ORCA_NAMEPLATES=off (the launcher's "Player names" setting) turns them off, and holding Z for
// one second toggles them for the current run; a hidden player still gets the ring, and one the
// game would flag after a respawn or swap gets a "P1"/"P2" name, blinking as the bubble did.
//
// Timing: the names are read at the start of the game's flip (fn_80036D50, an HLE start hook,
// HLE.cpp), and the presenter latches them when it shows the next XFB copy, so each picture gets
// the positions it was drawn with. Every flip path (the frame swap at 0x80025AD4, the loader's
// screens, FMV) first busy-waits on draw sync 0xB000 (fn_80037188), which the swap's begin-frame
// (fn_800356FC) sets behind the previous frame's copy. So when the flip starts, the previous copy has
// been processed and shown, and this frame's copy (GXCopyDisp inside the flip) hasn't been issued.
// In a level the loop (fn_800CA4AC) updates, renders (fn_800274BC .. fn_80027564), then swaps, so
// what the flip reads is what the picture shows. The frame boundary (the pad read, after the copy)
// was a frame late whenever the copy was shown before it, and which of the two came first moved
// with the GPU's load.
//
// Layout, from the matching decomp (lsw1-decomp, config/GL5E4F):
//   gPlayer1Pointer  0x801D5338  two pointers, port 0 then port 1 (DrawStats indexes this base)
//   NUGAMEOBJECT_s (gamecamera.c fn_800ACAF8):
//     +0x6C position, +0x64 character data, +0x1014/+0x1018 vertical extents; the camera aims at
//     pos.y plus half their scaled sum
//     +0x20C flags: 0x01000000 is a joined player. DrawStats (fn_800D756C) draws a port's hearts
//     only with it; the AI partner of a lone player has it clear.
//   character data +0x38  the scale those extents are multiplied by
//   lbl_801B1778  the clip matrix NuCameraTransformClip multiplies world points by
//   NuVecMtxTransformH (src/numath/nuvec.c) does that multiply and divides by w
//   +0xF28 bit 0x40 (or a respawn timer): the game's own portrait bubble would be up, FindContext
//     (fn_80102BE0) would draw it at (+0x90, +0x198 + 0.1, +0x98)
//   The bubble's size (Text3D flag 4, fn_800D5EC8 and fn_800D6028): the NDC x span of 0.32 world
//     units along the camera's right axis, times 0.525, scales the ring's model (the level's
//     special 0xC8/0xC9, icon_back_green/blue) in a HUD view 640/1222 by 224/(1145 * 0.5) wide
//     at depth 1. So it shrinks and grows with the camera's distance, as a world-space disc would.
//   GetMenuID (fn_800B2ED4): gMenuStack[gMenuDepth] +0x14, -1 with no menu up
//   lbl_8040A6BC  DrawStats' slide-in, 0 while intros and cutscenes keep the hearts off screen
//   HUD shown, DrawStats' own test: lbl_80408F00 == lbl_801A53CC, and the level's flags
//     (*(*0x80409410 + 0x1A8) + 4) have 0x2 set and 0x4000 clear
//
// Nothing here writes guest memory: the sample only reads, and the draw is host-side, so it cannot
// desync a run. The one game change, skipping the bubble, is a session patch in GL5E4F.patches.
namespace Orca::UX::Lsw1
{
inline constexpr std::string_view GAME_ID = "GL5E4F";

struct Vec3
{
  float x = 0;
  float y = 0;
  float z = 0;
};

// Row-major, the decomp's numtx_s order: _00 _01 _02 _03, _10 ...
using Mtx = std::array<float, 16>;

// Clip-space point, before the divide. w <= 0 is behind the camera.
struct Clip
{
  float x = 0;
  float y = 0;
  float z = 0;
  float w = 0;
};

// Picture position, origin top-left, both axes 0..1 of the presented picture. On camera, the
// player's head (or where the centre of the game's bubble over them would be). Off camera, the
// point on the inset edge toward them.
struct Spot
{
  float u = 0;
  float v = 0;
  bool off_screen = false;
};

struct Plate
{
  int port = 0;
  std::string name;
  Spot spot;
  // The game can't see this player: `spot` is where it would centre its portrait bubble, and
  // Podrace's ring sits there.
  bool hidden = false;
  // In plain view, but the game would show its bubble anyway: its timer after a respawn or a
  // character swap, blinking under two seconds left. The name over the head stands in for it.
  bool flagged = false;
  // Follows the game's hearts sliding in, 0..1.
  float fade = 1.0f;
  // With `hidden`: the radius of the game's bubble there, as a share of the picture height. The
  // game sizes it by the camera's distance each frame; 0 if it couldn't be read.
  float ring = 0;
};

using Names = std::array<std::string, 2>;

// NuVec4MtxTransform / the multiply inside NuVecMtxTransformH.
Clip Transform(Vec3 point, const Mtx& clip);
// Post-divide NDC mapped onto the picture, or onto its inset edge when off camera or behind it.
Spot Place(Clip clip);
// A name as shown: trimmed, at most 20 bytes, never a cut UTF-8 sequence; "P1"/"P2" if empty.
std::string Shown(std::string_view raw, int port);

// Where a name was last drawn, in picture pixels. The game moves a standing player's projected
// head by fractions of a pixel (camera easing and shake, fn_800AC8C8), and names snap to whole
// pixels of a game-resolution target that is then scaled up, so such drift made a name hop by a
// whole game pixel back and forth.
struct Held
{
  bool valid = false;
  float x = 0;
  float y = 0;
};
// Each axis keeps its held value while the new one is within `deadzone` of it, and is otherwise
// pulled along to `deadzone` behind it, so a moving name keeps pace. Returns the position to draw.
std::array<float, 2> Steady(Held* held, float x, float y, float deadzone);

// The plates for this frame: one per joined port on camera, while the HUD is up and no menu is.
std::vector<Plate> FromGame(GuestMemory& memory, const Names& names);
// With names off (ORCA_NAMEPLATES=off) or held away with Z, a hidden player still needs the
// ring that replaces the game's bubble: keep only those, without their names. A player flagged
// after a respawn or swap keeps a "P1"/"P2" name in the bubble's place.
void MarkersOnly(std::vector<Plate>* plates);
// Whether the game's own bottom-right FPS HUD (fn_800D8038) would draw on this frame:
// level has HUD on, not HUD-off, not in a cutscene, and not in menu 0x18.
bool FpsHudVisible(GuestMemory& memory);

// The game's flip, and the instruction expected there (stwu r1, -0x10(r1)).
inline constexpr u32 FLIP = 0x80036D50;
inline constexpr u32 FLIP_WORD = 0x9421FFF0;
// Where the frame swap (NuRndrFootPrints) returns to after its flip (bl at 0x80025AD4). The disc
// loader's loading screens (0x80009DDC, 0x80009E3C) and the FMV player (0x80048B9C) flip too.
inline constexpr u32 SWAP_FLIP_RETURN = 0x80025AD8;
// Whether this session's game is LSW1, so HLE installs the flip hook.
bool WantsFlipHook();
// The flip hook, given the return address: reads this frame's names at the swap's flip (CPU
// thread, re-runs included, so a rollback's corrected picture gets its own). Loading screens and
// FMV show none.
void OnFlip(const Core::CPUThreadGuard& guard, u32 return_address);
// The presenter, when an XFB copy becomes the picture (ImmediateSwap/ViSwap): the names read at the
// flip that issued it become the ones drawn.
void LatchForPicture();

// At each shown frame boundary (CPU thread): the Z hold and the FPS HUD's visibility. Clear drops
// everything.
void Sample(const Core::CPUThreadGuard& guard);
void Clear();
// The names drawn with the current picture.
std::vector<Plate> Current();
// Host-side room timer text (e.g. "0:15.700"), shown at the in-game FPS HUD spot while
// FpsHudVisible is true. Cleared with std::nullopt or Clear().
void SetRoomTimer(std::optional<std::string> text);
std::optional<std::string> CurrentRoomTimer();

// `x,y,w,h` is the presented picture in overlay pixels. Names use Podrace Menu from
// Sys/Orca/Fonts, drawn as the game draws its text (see the top of this file).
void DrawNameplates(ImDrawList* dl, float x, float y, float w, float h);
void DrawRoomTimer(ImDrawList* dl, float x, float y, float w, float h);
// Register with the on-screen ImGui atlas before its first frame and clear on shutdown.
void LoadFont();
void ClearFont();
}  // namespace Orca::UX::Lsw1
