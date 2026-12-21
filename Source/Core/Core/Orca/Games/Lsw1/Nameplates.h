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
// tell the players apart. While the game shows its HUD, each joined (dropped-in) player's name
// floats over their character's head: a solid seat-coloured "P1"/"P2" tag (blue and green, as in
// the launcher) beside the name, in the game's lettering (Podrace Menu, from LEGO_FONT_06) tinted
// toward the seat colour inside a thick black outline. The tag reads at stream bitrates where
// coloured letters alone blur together.
// The game's own portrait bubble (a round icon in a P1/P2 ring) stays as shipped, over a player it
// can't see or for a while after a respawn or a character swap; the name then sits just above it.
// Names above a bubble use the game's projected centre, draw scale and ring model bounds.
// Nothing shows while a menu (the pause menu) is up, or for a player off camera, which in play
// only happens in camera pans and cuts. Names fade in, fade out toward the picture's edge, and
// fade back over the HUD's corners and the room timer, so they never cover what a runner reads.
//
// The launcher passes the names (ORCA_NAME_P1, ORCA_NAME_P2); a port without one reads "P1"/"P2".
// ORCA_NAMEPLATES=off (the launcher's "Player names" setting) turns them off, and holding Z for
// one second toggles them for the current run; the game's bubble marks players either way.
//
// Timing: the names are read at the start of the game's flip (fn_80036D50, an HLE start hook,
// HLE.cpp), and the presenter latches them when it shows the next XFB copy, so each picture gets
// the positions it was drawn with. Every flip path (the frame swap at 0x80025AD4, the loader's
// screens, FMV) first busy-waits on draw sync 0xB000 (fn_80037188), which the swap's begin-frame
// (fn_800356FC) sets behind the previous frame's copy. So when the flip starts, the previous copy
// has been processed and shown, and this frame's copy (GXCopyDisp inside the flip) hasn't been
// issued. In a level the loop (fn_800CA4AC) updates, renders (fn_800274BC .. fn_80027564), then
// swaps, so what the flip reads is what the picture shows. The frame boundary (the pad read, after
// the copy) was a frame late whenever the copy was shown before it, and which of the two came first
// moved with the GPU's load.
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
//   lbl_803FD4E0  Text3D message table. FindContext queues the ring models, then the HUD
//     projects and scales them before drawing.
//   GetMenuID (fn_800B2ED4): gMenuStack[gMenuDepth] +0x14, -1 with no menu up
//   lbl_8040A6BC  DrawStats' slide-in, 0 while intros and cutscenes keep the hearts off screen
//   HUD shown, DrawStats' own test: lbl_80408F00 == lbl_801A53CC, and the level's flags
//     (*(*0x80409410 + 0x1A8) + 4) have 0x2 set and 0x4000 clear
//
// Nothing here writes guest memory: the sample only reads, and the draw is host-side, so it cannot
// desync a run.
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
// player's head, or the centre of the game's bubble over them. Off camera, the point on the inset
// edge toward them.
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
  // The game's bubble is over this player (out of its sight, or its timer after a respawn or a
  // character swap). This is the distance from its centre to its top as a share of picture
  // height, or 0 without a bubble. When positive, `spot` holds the centre.
  float bubble = 0;
  // The name's size against its usual one, following the camera or the drawn ring.
  float scale = 1;
  // Follows the game's hearts sliding in, 0..1.
  float fade = 1.0f;
};

using Names = std::array<std::string, 2>;

// NuVec4MtxTransform / the multiply inside NuVecMtxTransformH.
Clip Transform(Vec3 point, const Mtx& clip);
// Post-divide NDC mapped onto the picture, or onto its inset edge when off camera or behind it.
Spot Place(Clip clip);
// A name as shown: trimmed, at most 20 bytes, never a cut UTF-8 sequence; "P1"/"P2" if empty.
std::string Shown(std::string_view raw, int port);

// Motion and fading, for the draw (video thread). Names follow their anchor exactly on every
// picture; only the offsets around it ease (the jump between the head and the game's bubble, and
// the lift that stacks two overlapping names), so a name never trails its player.
//
// `value` moved toward `target` by an exponential ease with time constant `tau` over `dt` seconds.
float Approach(float value, float target, float dt, float tau);
// How visible a name is whose anchor sits at picture position (u, v): 1 well inside the picture,
// falling to 0 at its edge, so a player walking off camera fades out instead of popping.
float EdgeFade(float u, float v);

// A box in picture fractions (0..1 both ways, origin top-left).
struct Box
{
  float x0 = 0;
  float y0 = 0;
  float x1 = 0;
  float y1 = 0;
};
// The share of `name` covering the game's HUD: the portraits and hearts in the top corners, and the
// room timer bottom right while it shows. A name over the HUD fades back so it never hides it.
float HudCover(const Box& name, bool room_timer);
// Which of two overlapping names (0 = a, 1 = b) goes on top, or -1 when they don't overlap.
// `previous` is the last answer; it holds while the two still overlap within `slack` (picture
// fractions), so crossing players don't make the names swap places back and forth. A name over the
// game's bubble stays below one that isn't, so the bubble's name sits right on its ring.
int StackOrder(int previous, const Box& a, const Box& b, bool a_bubble, bool b_bubble, float slack);

// How big the game's bubble at `point` is against its measured size (1), or 0 when the camera
// can't tell. FindContext queues it with Text3D (fn_800D5680) at 2 * lbl_804094D8 (0.32) with
// flags 0x87; fn_800D5EC8 sets its scale to the NDC x span of that many world units along the
// camera's right axis times 0.525, and fn_800D6028 draws it at that scale at depth 1 in view
// space. So it grows and shrinks with that span: nearer the camera, bigger.
float BubbleScale(Vec3 point, const Mtx& clip);
// The plates for this frame: one per joined port on camera, while the HUD is up and no menu is.
std::vector<Plate> FromGame(GuestMemory& memory, const Names& names,
                            const std::optional<Mtx>& text_clip = std::nullopt);
// Whether the game's own bottom-right FPS HUD (fn_800D8038) would draw on this frame:
// level has HUD on, not HUD-off, not in a cutscene, and not in menu 0x18.
bool FpsHudVisible(GuestMemory& memory);

// The game's flip, and the instruction expected there (stwu r1, -0x10(r1)).
inline constexpr u32 FLIP = 0x80036D50;
inline constexpr u32 FLIP_WORD = 0x9421FFF0;
// Where the frame swap (NuRndrFootPrints) returns to after its flip (bl at 0x80025AD4). The disc
// loader's loading screens (0x80009DDC, 0x80009E3C) and the FMV player (0x80048B9C) flip too.
inline constexpr u32 SWAP_FLIP_RETURN = 0x80025AD8;
// fn_800D5EC8 projects the game's Text3D messages before the panel restores the world camera.
inline constexpr u32 TEXT_PROJECTION = 0x800D5EC8;
bool WantsNameplateHooks();
void OnTextProjection(const Core::CPUThreadGuard& guard);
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

// `x,y,w,h` is the presented picture in output pixels. Names use Podrace Menu from Sys/Orca/Fonts
// at the output's own resolution and at sub-pixel positions; draw the list with a linear sampler.
void DrawNameplates(ImDrawList* dl, float x, float y, float w, float h);
void DrawRoomTimer(ImDrawList* dl, float x, float y, float w, float h);
// Register with the on-screen ImGui atlas before its first frame and clear on shutdown.
void LoadFont();
void ClearFont();
}  // namespace Orca::UX::Lsw1
