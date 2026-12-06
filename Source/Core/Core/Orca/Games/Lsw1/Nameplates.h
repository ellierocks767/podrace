// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/Orca/Session/Events.h"

struct ImDrawList;

namespace Core
{
class CPUThreadGuard;
}

namespace Orca::UX
{
class GuestMemory;
}

// Co-op nameplates for LEGO Star Wars (GameCube NTSC-U GL5E4F). Each joined port's name is drawn
// over the presented picture: above that player's head while they are on camera, and at the screen
// edge in their direction when they are not. The game's own corner portrait (DrawStats, fn_800D756C,
// calling DrawPlayerIcon, fn_800D6968) stays, hearts and all. The edge name takes the job of saying
// who walked off camera.
//
// Layout, from the matching decomp (lsw1-decomp, config/GL5E4F):
//   gPlayer1Pointer  0x801D5338  two pointers, port 0 then port 1 (DrawStats indexes this base)
//   NUGAMEOBJECT_s (include/game/creature.h, gamecamera.c fn_800ACAF8):
//     +0x6C position, +0x64 character data, +0x20C flags (0x01000000: in play),
//     +0x1014/+0x1018 vertical extents; the camera aims at pos.y plus half their scaled sum
//   character data +0x38  the scale those extents are multiplied by
//   lbl_801B1778  the clip matrix NuCameraTransformClip multiplies world points by
//   NuVecMtxTransformH (src/numath/nuvec.c) does that multiply and divides by w
//
// Nothing here writes guest memory. The frame hook only reads, and the draw is host-side, so a
// rollback re-run cannot desync on it. Names are the session's synced port names.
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

// Clip-space point, before the divide. w <= 0 is behind the camera (the clip test treats
// negative w as outside).
struct Clip
{
  float x = 0;
  float y = 0;
  float z = 0;
  float w = 0;
};

// Picture position, origin top-left, both axes 0..1 of the presented picture.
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
  float u = 0;
  float v = 0;
  bool off_screen = false;
};

// NuVec4MtxTransform / the multiply inside NuVecMtxTransformH.
Clip Transform(Vec3 point, const Mtx& clip);
// Post-divide NDC mapped onto the picture. On camera, the spot sits above the point. Off camera
// (or behind it), the spot is on the inset edge in that direction.
Spot Place(Clip clip);

// Players in play, projected with the live clip matrix, named from `ports` (port 0 and 1).
std::vector<Plate> FromGame(GuestMemory& memory, std::span<const Events::PortInfo> ports);

// Host snapshot the video thread draws. Sample publishes; Clear drops it.
void Sample(const Core::CPUThreadGuard& guard, std::span<const Events::PortInfo> ports);
void Clear();
std::vector<Plate> Current();

// `x,y,w,h` is the presented picture in overlay pixels.
void Draw(ImDrawList* dl, float x, float y, float w, float h);
}  // namespace Orca::UX::Lsw1
