// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/Games/Lsw1/Nameplates.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <mutex>
#include <string_view>

#include <imgui.h>

#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/UX/Kit.h"
#include "Core/Orca/UX/Overlay.h"

namespace Orca::UX::Lsw1
{
namespace
{
// gPlayer1Pointer. DrawStats loads it with `lis r18, 0x801D; addi r9, r18, 0x5338`.
constexpr u32 kPlayers = 0x801D5338;
constexpr int kPorts = 2;
constexpr u32 kPosition = 0x6C;
constexpr u32 kCharacter = 0x64;
constexpr u32 kFlags = 0x20C;
constexpr u32 kInPlay = 0x01000000;
constexpr u32 kExtent0 = 0x1014;
constexpr u32 kExtent1 = 0x1018;
constexpr u32 kScale = 0x38;
// NuCameraGetClipMtx's first matrix, the one NuCameraTransformClip applies.
constexpr u32 kClipMtx = 0x801B1778;
// GameCube MEM1.
constexpr u32 kMem1 = 0x80000000;
constexpr u32 kMem1End = 0x81800000;
// NDC half-extent the name stays inside. 0.82 leaves a margin at the bezel.
constexpr float kLimit = 0.82f;
// How far above an on-camera point the name sits, in NDC.
constexpr float kAbove = 0.09f;

std::mutex g_lock;
std::vector<Plate> g_plates;

bool Finite(float v)
{
  return std::isfinite(v);
}

bool InMem1(u32 address)
{
  return address >= kMem1 && address < kMem1End;
}

bool Word(GuestMemory& memory, u32 address)
{
  return memory.Valid(address) && memory.Valid(address + 3);
}

float F32(GuestMemory& memory, u32 address)
{
  return std::bit_cast<float>(memory.Read32(address));
}

std::string Shown(std::string_view raw)
{
  while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
    raw.remove_prefix(1);
  while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
    raw.remove_suffix(1);
  std::string name(raw.substr(0, std::min<std::size_t>(raw.size(), 24)));
  while (!name.empty() && (static_cast<unsigned char>(name.back()) & 0xC0) == 0x80)
    name.pop_back();
  return name;
}

// Camera aim height from fn_800ACAF8, then up to the top of that extent so the name clears the head.
bool Head(GuestMemory& memory, u32 object, Vec3* head)
{
  if (!InMem1(object) || !Word(memory, object + kFlags) || !Word(memory, object + kPosition + 8))
    return false;
  if ((memory.Read32(object + kFlags) & kInPlay) == 0)
    return false;
  const Vec3 pos{F32(memory, object + kPosition), F32(memory, object + kPosition + 4),
                 F32(memory, object + kPosition + 8)};
  if (!Finite(pos.x) || !Finite(pos.y) || !Finite(pos.z))
    return false;
  if (std::fabs(pos.x) > 1.0e5f || std::fabs(pos.y) > 1.0e5f || std::fabs(pos.z) > 1.0e5f)
    return false;
  float lift = 1.5f;
  if (Word(memory, object + kCharacter) && Word(memory, object + kExtent1))
  {
    const u32 data = memory.Read32(object + kCharacter);
    if (InMem1(data) && Word(memory, data + kScale))
    {
      const float scale = F32(memory, data + kScale);
      const float a = F32(memory, object + kExtent0);
      const float b = F32(memory, object + kExtent1);
      // fn_800ACAF8: aim = pos.y + (a + b) * scale * 0.5. The name sits at the top of that box.
      if (Finite(scale) && Finite(a) && Finite(b) && scale > 0.05f && scale < 50.0f)
      {
        const float full = (a + b) * scale;
        if (Finite(full) && full > 0.2f && full < 30.0f)
          lift = full;
      }
    }
  }
  *head = pos;
  head->y += lift;
  return true;
}

bool ReadClip(GuestMemory& memory, Mtx* clip)
{
  if (!Word(memory, kClipMtx) || !Word(memory, kClipMtx + 60))
    return false;
  for (int i = 0; i < 16; ++i)
  {
    if (!Word(memory, kClipMtx + static_cast<u32>(i * 4)))
      return false;
    (*clip)[i] = F32(memory, kClipMtx + static_cast<u32>(i * 4));
    if (!Finite((*clip)[i]))
      return false;
  }
  // An uninitialised matrix is all zeroes; its w column cannot divide.
  const float wcol = std::fabs((*clip)[3]) + std::fabs((*clip)[7]) + std::fabs((*clip)[11]) +
                     std::fabs((*clip)[15]);
  return wcol > 1.0e-4f;
}

bool Lsw1()
{
  const Orca::Profile* profile = Orca::ActiveProfile();
  return profile && (profile->game_id == GAME_ID || profile->disc == GAME_ID);
}
}  // namespace

Clip Transform(Vec3 point, const Mtx& m)
{
  // nuvec.c NuVecMtxTransformH, before the reciprocal.
  const float x = point.x * m[0] + point.y * m[4] + point.z * m[8] + m[12];
  const float y = point.x * m[1] + point.y * m[5] + point.z * m[9] + m[13];
  const float z = point.x * m[2] + point.y * m[6] + point.z * m[10] + m[14];
  const float w = point.x * m[3] + point.y * m[7] + point.z * m[11] + m[15];
  return {x, y, z, w};
}

Spot Place(Clip clip)
{
  Spot spot;
  const bool behind = !(clip.w > 1.0e-4f);
  float x = clip.x;
  float y = clip.y;
  if (!behind)
  {
    const float inv = 1.0f / clip.w;
    x *= inv;
    y *= inv;
  }
  else
  {
    // They left through the opposite side of where the unflipped clip points.
    x = -x;
    y = -y;
  }
  if (!Finite(x) || !Finite(y))
  {
    spot.u = 0.92f;
    spot.v = 0.5f;
    spot.off_screen = true;
    return spot;
  }
  const bool inside = !behind && std::fabs(x) < kLimit && std::fabs(y) < kLimit;
  if (inside)
  {
    y = std::min(y + kAbove, kLimit);
  }
  else
  {
    if (std::fabs(x) < 1.0e-4f && std::fabs(y) < 1.0e-4f)
      x = 1.0f;
    const float tx = kLimit / std::max(std::fabs(x), 1.0e-6f);
    const float ty = kLimit / std::max(std::fabs(y), 1.0e-6f);
    const float t = std::min(tx, ty);
    x *= t;
    y *= t;
  }
  spot.off_screen = !inside;
  spot.u = x * 0.5f + 0.5f;
  spot.v = 0.5f - y * 0.5f;
  return spot;
}

std::vector<Plate> FromGame(GuestMemory& memory, std::span<const Events::PortInfo> ports)
{
  std::array<std::string, kPorts> names;
  for (const Events::PortInfo& port : ports)
  {
    if (port.port >= 0 && port.port < kPorts)
      names[port.port] = Shown(port.name);
  }
  Mtx clip{};
  if (!ReadClip(memory, &clip))
    return {};
  std::vector<Plate> plates;
  for (int port = 0; port < kPorts; ++port)
  {
    if (names[port].empty() || !Word(memory, kPlayers + static_cast<u32>(port * 4)))
      continue;
    const u32 object = memory.Read32(kPlayers + static_cast<u32>(port * 4));
    Vec3 head;
    if (!Head(memory, object, &head))
      continue;
    const Spot spot = Place(Transform(head, clip));
    plates.push_back(Plate{port, names[port], spot.u, spot.v, spot.off_screen});
  }
  return plates;
}

void Sample(const Core::CPUThreadGuard& guard, std::span<const Events::PortInfo> ports)
{
  if (!Lsw1())
  {
    Clear();
    return;
  }
  GuardMemory memory(guard);
  std::vector<Plate> plates = FromGame(memory, ports);
  std::lock_guard lock(g_lock);
  g_plates = std::move(plates);
}

void Clear()
{
  std::lock_guard lock(g_lock);
  g_plates.clear();
}

std::vector<Plate> Current()
{
  std::lock_guard lock(g_lock);
  return g_plates;
}

void Draw(ImDrawList* dl, float x, float y, float w, float h)
{
  if (!dl || !(w >= 1.0f) || !(h >= 1.0f))
    return;
  const std::vector<Plate> plates = Current();
  if (plates.empty())
    return;
  const float unit = Orca::UX::OverlayUnit(h);
  if (!(unit > 0))
    return;
  for (const Plate& plate : plates)
  {
    const ImVec2 at(x + plate.u * w, y + plate.v * h);
    Kit::LabelPlate(dl, at, unit, plate.name, plate.off_screen ? 2.6f : 2.2f, Kit::Align::Centre,
                    Kit::PortTone(plate.port));
  }
}
}  // namespace Orca::UX::Lsw1
