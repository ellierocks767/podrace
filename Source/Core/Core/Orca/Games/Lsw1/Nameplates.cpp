// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/Games/Lsw1/Nameplates.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <utility>

#include <imgui.h>

#include "Common/FileUtil.h"
#include "Common/SmallVector.h"
#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/UX/GameFont.h"
#include "Core/Orca/UX/Overlay.h"

namespace Orca::UX::Lsw1
{
namespace
{
// gPlayer1Pointer. DrawStats loads it with `lis r18, 0x801D; addi r9, r18, 0x5338`.
constexpr u32 kPlayers = 0x801D5338;
constexpr int kPorts = 2;
constexpr u32 kShoulderButtons = 0x802292C1;
constexpr u8 kZButton = 0x10;
constexpr auto kZHoldTime = std::chrono::seconds(1);
constexpr u32 kPosition = 0x6C;
constexpr u32 kCharacter = 0x64;
constexpr u32 kFlags = 0x20C;
constexpr u32 kJoined = 0x01000000;
constexpr u32 kExtent0 = 0x1014;
constexpr u32 kExtent1 = 0x1018;
constexpr u32 kScale = 0x38;
// NuCameraGetClipMtx's first matrix, the one NuCameraTransformClip applies.
constexpr u32 kClipMtx = 0x801B1778;
// DrawStats' opening test (fn_800D756C, 0x800D759C..0x800D75CC).
constexpr u32 kHudFade = 0x80408F00;
constexpr u32 kHudFadeShown = 0x801A53CC;
// DrawStats slides the hearts in by sin(this * 0x4000 / 0x10000 turns): 0 off screen, 1 in.
constexpr u32 kHudSlide = 0x8040A6BC;
constexpr u32 kLevel = 0x80409410;
constexpr u32 kLevelId = 0x198;
constexpr u32 kLevelHiddenId = 0x7E;
constexpr u32 kLevelInfo = 0x1A8;
constexpr u32 kHudOn = 0x2;
constexpr u32 kHudOff = 0x4000;
// fn_800D8038 (levels_6.c) and fn_8011D6A4 (cut.c): in-game FPS HUD visibility.
constexpr u32 kCutsceneActive = 0x8040AFAC;
constexpr u32 kCutsceneHideHud = 0x8040AFE0;
constexpr u32 kStreamLevel = 0x8040AF64;
constexpr u32 kStreamHide = 0x8040AF90;
constexpr s16 kFpsHiddenMenu = 0x18;
// GetMenuID (fn_800B2ED4): the halfword at +0x14 of gMenuStack[gMenuDepth] is -1 with no menu up.
// The game's own hidden-player test (0x800AD23C) skips while it isn't, as the pause menu shows.
constexpr u32 kMenuDepth = 0x80408A24;
constexpr u32 kMenuStack = 0x803D906C;
constexpr u32 kMenuEntry = 0xE0;
constexpr u32 kMenuEntries = 10;  // gMenuStack is 0x8C0 bytes
constexpr u32 kMenuId = 0x14;
// FindContext queues the portrait and the seat's ring as Text3D messages. DrawGameMessages
// (0x800D6028) uses the projected centre and model scale already written by 0x800D5EC8.
constexpr u32 kGameMessages = 0x803FD4E0;
constexpr u32 kMessageCount = 64;
constexpr u32 kMessageStride = 0x9C;
constexpr u32 kMessageProjected = 0x48;
constexpr u32 kMessageScale = 0x60;
constexpr u32 kMessageFlags = 0x7C;
constexpr u32 kMessageModel = 0x86;
constexpr u32 kMessageActive = 0x8B;
constexpr u32 kMessageCulled = 0x8E;
constexpr u16 kRingFlags = 0x87;
constexpr std::array<u16, kPorts> kRingModels{0xC9, 0xC8};
constexpr u32 kPanelHalfHeight = 0x8040B094;
// DrawGameMessages looks up the model in the level's special table. The display-special
// path (0x800119C8) uses its model-space bounding box at +0x80/+0x90.
constexpr u32 kPanelSpecials = 0x76C;
constexpr u32 kSpecialStride = 0x10;
constexpr u32 kSpecialDisplay = 0x08;
constexpr u32 kBoundsMaxY = 0x94;
constexpr u32 kPlayerState = 0xEEC;
constexpr u32 kPortraitTimer = 0x6F8;
constexpr u32 kPortraitX = 0x90;
constexpr u32 kPortraitY = 0x198;
constexpr u32 kPortraitZ = 0x98;
constexpr float kPortraitLift = 0.1f;
constexpr float kTypicalRingTop = 0.04f;
constexpr float kBubbleWorld = 0.32f;
constexpr float kBubbleFactor = 0.525f;
constexpr float kUsualModelScale = 0.08f * (224.0f / (1145.0f * 0.5f));
constexpr float kScaleMin = 0.75f;
constexpr float kScaleMax = 1.25f;
// GameCube MEM1.
constexpr u32 kMem1 = 0x80000000;
constexpr u32 kMem1End = 0x81800000;
// NDC half-extent an off-camera name sits on.
constexpr float kEdge = 0.86f;
constexpr std::size_t kNameBytes = 20;

std::mutex g_lock;
// Read at the last flip, and latched for the picture on screen.
std::vector<Plate> g_plates;
std::vector<Plate> g_shown;
std::optional<Mtx> g_text_clip;
std::atomic<bool> g_nameplates_hidden = false;
std::optional<std::chrono::steady_clock::time_point> g_z_pressed_at;
bool g_z_hold_handled = false;
std::optional<std::string> g_room_timer;
bool g_room_timer_hud_visible = false;

void UpdateNameplateVisibility(bool z_pressed, std::chrono::steady_clock::time_point now)
{
  if (!z_pressed)
  {
    g_z_pressed_at.reset();
    g_z_hold_handled = false;
    return;
  }
  if (!g_z_pressed_at)
    g_z_pressed_at = now;
  if (!g_z_hold_handled && now - *g_z_pressed_at >= kZHoldTime)
  {
    g_nameplates_hidden.store(!g_nameplates_hidden.load());
    g_z_hold_handled = true;
  }
}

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

std::optional<s16> MenuId(GuestMemory& memory)
{
  if (!Word(memory, kMenuDepth))
    return std::nullopt;
  const u32 depth = memory.Read32(kMenuDepth);
  if (depth >= kMenuEntries)
    return std::nullopt;
  const u32 at = kMenuStack + depth * kMenuEntry + kMenuId;
  if (!memory.Valid(at) || !memory.Valid(at + 1))
    return std::nullopt;
  return static_cast<s16>(memory.Read16(at));
}

bool MenuUp(GuestMemory& memory)
{
  const auto id = MenuId(memory);
  return !id || *id != -1;
}

struct PortraitRing
{
  Spot centre;
  float model_scale;
};

std::array<std::optional<PortraitRing>, kPorts> PortraitRings(GuestMemory& memory)
{
  std::array<std::optional<PortraitRing>, kPorts> rings{};
  for (u32 i = 0; i < kMessageCount; ++i)
  {
    const u32 at = kGameMessages + i * kMessageStride;
    if (!Word(memory, at + kMessageActive) || memory.Read8(at + kMessageActive) == 0 ||
        memory.Read8(at + kMessageCulled) != 0 || !Word(memory, at + kMessageFlags) ||
        !Word(memory, at + kMessageModel) || memory.Read16(at + kMessageFlags) != kRingFlags)
    {
      continue;
    }
    const u16 model = memory.Read16(at + kMessageModel);
    const auto seat = std::ranges::find(kRingModels, model);
    if (seat == kRingModels.end() || !Word(memory, at + kMessageProjected) ||
        !Word(memory, at + kMessageProjected + 4) || !Word(memory, at + kMessageScale))
    {
      continue;
    }

    const float x = F32(memory, at + kMessageProjected);
    const float y = F32(memory, at + kMessageProjected + 4);
    const float scale = F32(memory, at + kMessageScale);
    const Spot centre = Place({x, y, 0, 1});
    if (Finite(scale) && scale > 0 && !centre.off_screen)
      rings[seat - kRingModels.begin()] = PortraitRing{centre, scale};
  }
  return rings;
}

float RingTop(GuestMemory& memory, int port, float model_scale)
{
  if (!Word(memory, kLevel) || !Word(memory, kPanelHalfHeight))
    return 0;
  const float half_height = F32(memory, kPanelHalfHeight);
  const u32 level = memory.Read32(kLevel);
  const u32 display_ptr = level + kPanelSpecials + kSpecialStride * kRingModels[port] +
                          kSpecialDisplay;
  if (!InMem1(level) || !InMem1(display_ptr) || !Word(memory, display_ptr) ||
      !Finite(half_height) || half_height <= 0)
  {
    return 0;
  }
  const u32 display = memory.Read32(display_ptr);
  if (!InMem1(display) || !InMem1(display + kBoundsMaxY) || !Word(memory, display + kBoundsMaxY))
    return 0;
  const float top = F32(memory, display + kBoundsMaxY) * model_scale / (2 * half_height);
  return Finite(top) && top > 0 && top < 0.5f ? top : 0;
}

std::optional<PortraitRing> BlinkingRing(GuestMemory& memory, u32 object, const Mtx& clip)
{
  if (!Word(memory, object + kPlayerState))
    return std::nullopt;
  const u32 state = memory.Read32(object + kPlayerState);
  if (!InMem1(state) || !InMem1(state + kPortraitTimer) || !Word(memory, state + kPortraitTimer))
    return std::nullopt;
  // FindContext uses a two-second timer after a swap or respawn and only queues the ring for
  // the second half of each 0.4-second cycle. Keep its anchor during the dark half.
  const float timer = F32(memory, state + kPortraitTimer);
  if (!(timer > 0 && timer < 2.0f && std::fmod(timer, 0.4f) < 0.2f) ||
      !Word(memory, object + kPortraitY) || !Word(memory, object + kPortraitX) ||
      !Word(memory, object + kPortraitZ))
  {
    return std::nullopt;
  }
  const Vec3 world{F32(memory, object + kPortraitX),
                   F32(memory, object + kPortraitY) + kPortraitLift,
                   F32(memory, object + kPortraitZ)};
  const Spot centre = Place(Transform(world, clip));
  if (centre.off_screen)
    return std::nullopt;
  return PortraitRing{centre, BubbleScale(world, clip) * kUsualModelScale};
}

bool HudShown(GuestMemory& memory)
{
  if (!Word(memory, kHudFade) || !Word(memory, kHudFadeShown) || !Word(memory, kLevel))
    return false;
  if (F32(memory, kHudFade) != F32(memory, kHudFadeShown))
    return false;
  const u32 level = memory.Read32(kLevel);
  if (!InMem1(level) || !Word(memory, level + kLevelInfo))
    return false;
  const u32 info = memory.Read32(level + kLevelInfo);
  if (!InMem1(info) || !Word(memory, info + 4))
    return false;
  const u32 flags = memory.Read32(info + 4);
  return (flags & kHudOn) != 0 && (flags & kHudOff) == 0;
}

// How far DrawStats has slid the hearts in, 0..1 on the same curve; 0 in intros and cutscenes.
float HudIn(GuestMemory& memory)
{
  if (!Word(memory, kHudSlide))
    return 0.0f;
  const float slide = F32(memory, kHudSlide);
  if (!Finite(slide) || slide <= 0.0f)
    return 0.0f;
  return std::sin(std::min(slide, 1.0f) * 1.5707964f);
}

// The name clears the head using the character extents.
bool Head(GuestMemory& memory, u32 object, Vec3* head)
{
  if (!InMem1(object) || !Word(memory, object + kFlags) || !Word(memory, object + kPosition + 8))
    return false;
  if ((memory.Read32(object + kFlags) & kJoined) == 0)
    return false;
  const Vec3 pos{F32(memory, object + kPosition), F32(memory, object + kPosition + 4),
                 F32(memory, object + kPosition + 8)};
  if (!Finite(pos.x) || !Finite(pos.y) || !Finite(pos.z))
    return false;
  if (std::fabs(pos.x) > 1.0e5f || std::fabs(pos.y) > 1.0e5f || std::fabs(pos.z) > 1.0e5f)
    return false;
  float lift = 1.0f;
  if (Word(memory, object + kCharacter) && Word(memory, object + kExtent1))
  {
    const u32 data = memory.Read32(object + kCharacter);
    if (InMem1(data) && Word(memory, data + kScale))
    {
      const float scale = F32(memory, data + kScale);
      const float a = F32(memory, object + kExtent0);
      const float b = F32(memory, object + kExtent1);
      // fn_800ACAF8 adds the extents to find the camera aim. Yoda straddles the
      // origin (-0.16 to +0.16), so use the upper extent for his head clearance.
      if (Finite(scale) && Finite(a) && Finite(b) && scale > 0.05f && scale < 50.0f)
      {
        const float full = (std::max(a, 0.0f) + b) * scale;
        if (Finite(full) && full > 0.1f && full < 30.0f)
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
  for (int i = 0; i < 16; ++i)
  {
    const u32 at = kClipMtx + static_cast<u32>(i * 4);
    if (!Word(memory, at))
      return false;
    (*clip)[i] = F32(memory, at);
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

// The launcher's names, read once.
const Names& LauncherNames()
{
  static const Names names = [] {
    Names out;
    const char* vars[kPorts] = {"ORCA_NAME_P1", "ORCA_NAME_P2"};
    for (int port = 0; port < kPorts; ++port)
    {
      const char* value = std::getenv(vars[port]);
      out[port] = value ? value : "";
    }
    return out;
  }();
  return names;
}

ImFont* g_menu_font = nullptr;  // Owned by the on-screen UI's ImGui atlas.

struct CachedFont
{
  std::string name;
  ImFont* font = nullptr;
};
std::array<CachedFont, kPorts + 1> g_font_cache;
std::size_t g_font_cache_next = 0;

// Where each port's name was last drawn (video thread only). A held spot is dropped when its port
// has no name, gets the game's bubble or loses it, or the picture changes size or place.
struct HeldPort
{
  Held held;
  bool bubble = false;
};
std::array<HeldPort, kPorts> g_held;
ImVec4 g_held_picture;

ImFont* FontForName(std::string_view name)
{
  if (!g_menu_font)
    return ImGui::GetFont();

  for (const CachedFont& entry : g_font_cache)
  {
    if (entry.font && entry.name == name)
      return entry.font;
  }

  ImFont* chosen = g_menu_font;
  for (std::size_t i = 0; i < name.size();)
  {
    const char32_t code = GameFont::NextCodePoint(name, &i);
    if (code > IM_UNICODE_CODEPOINT_MAX || !g_menu_font->IsGlyphInFont(static_cast<ImWchar>(code)))
    {
      chosen = ImGui::GetFont();
      break;
    }
  }
  CachedFont& slot = g_font_cache[g_font_cache_next];
  slot.name.assign(name);
  slot.font = chosen;
  g_font_cache_next = (g_font_cache_next + 1) % g_font_cache.size();
  return chosen;
}

ImU32 SeatColour(int port, float alpha)
{
  const int a = static_cast<int>(std::lround(255.0f * std::clamp(alpha, 0.0f, 1.0f)));
  // The launcher's seat colours (Launcher/podrace/src/ui.rs): P1 #4b8dff, P2 #45d158.
  return port == 0 ? IM_COL32(0x4b, 0x8d, 0xff, a) : IM_COL32(0x45, 0xd1, 0x58, a);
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
    // Behind the camera the unflipped point mirrors through the centre.
    x = -x;
    y = -y;
  }
  if (!Finite(x) || !Finite(y))
    x = 1.0f, y = 0.0f;
  const bool inside = !behind && std::fabs(x) <= 1.0f && std::fabs(y) <= 1.0f;
  if (!inside)
  {
    if (std::fabs(x) < 1.0e-4f && std::fabs(y) < 1.0e-4f)
      x = 1.0f;
    const float t = kEdge / std::max(std::fabs(x), std::fabs(y));
    x *= t;
    y *= t;
  }
  spot.off_screen = !inside;
  spot.u = x * 0.5f + 0.5f;
  spot.v = 0.5f - y * 0.5f;
  return spot;
}

std::string Shown(std::string_view raw, int port)
{
  while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
    raw.remove_prefix(1);
  while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
    raw.remove_suffix(1);
  std::string name(raw.substr(0, std::min(raw.size(), kNameBytes)));
  // Drop a multi-byte sequence the cut left short.
  std::size_t lead = name.size();
  while (lead > 0 && (static_cast<unsigned char>(name[lead - 1]) & 0xC0) == 0x80)
    --lead;
  if (lead > 0)
  {
    const unsigned char first = static_cast<unsigned char>(name[lead - 1]);
    const std::size_t want = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 1;
    if (name.size() - (lead - 1) < want)
      name.resize(lead - 1);
  }
  for (char& c : name)
  {
    if (static_cast<unsigned char>(c) < 0x20)
      c = ' ';
  }
  return name.empty() ? "P" + std::to_string(port + 1) : name;
}

std::array<float, 2> Steady(Held* held, float x, float y, float deadzone)
{
  if (!held->valid)
  {
    *held = {true, x, y};
    return {x, y};
  }
  // A deadband: the point may wander `deadzone` either side of what is drawn before it pulls it
  // along, so a moving name keeps the player's pace (trailing by at most the deadzone) rather
  // than holding and then jumping to catch up.
  held->x = std::clamp(held->x, x - deadzone, x + deadzone);
  held->y = std::clamp(held->y, y - deadzone, y + deadzone);
  return {held->x, held->y};
}

float BubbleScale(Vec3 point, const Mtx& clip)
{
  // The camera's right axis: the clip matrix's x column is it times the projection's x scale.
  const float rx = clip[0], ry = clip[4], rz = clip[8];
  const float len = std::sqrt(rx * rx + ry * ry + rz * rz);
  if (!Finite(len) || len < 1.0e-6f)
    return 0;
  const Vec3 side{point.x + rx / len * kBubbleWorld, point.y + ry / len * kBubbleWorld,
                  point.z + rz / len * kBubbleWorld};
  const Clip a = Transform(point, clip);
  const Clip b = Transform(side, clip);
  if (!(a.w > 1.0e-4f) || !(b.w > 1.0e-4f))
    return 0;
  const float scale = std::fabs(b.x / b.w - a.x / a.w) * kBubbleFactor / kUsualModelScale;
  return Finite(scale) ? scale : 0;
}

std::vector<Plate> FromGame(GuestMemory& memory, const Names& names,
                            const std::optional<Mtx>& text_clip)
{
  if (!HudShown(memory) || MenuUp(memory))
    return {};
  const float fade = HudIn(memory);
  if (fade <= 0.0f)
    return {};
  Mtx clip{};
  if (!ReadClip(memory, &clip))
    return {};
  const auto rings = PortraitRings(memory);
  std::vector<Plate> plates;
  for (int port = 0; port < kPorts; ++port)
  {
    const u32 slot = kPlayers + static_cast<u32>(port * 4);
    if (!Word(memory, slot))
      continue;
    // A seat nobody has dropped into holds the AI partner, without the joined flag: no name.
    const u32 object = memory.Read32(slot);
    Vec3 head;
    if (!Head(memory, object, &head))
      continue;
    Plate plate{port, Shown(names[port], port), Place(Transform(head, clip))};
    plate.fade = fade;
    auto ring = rings[port];
    if (!ring && text_clip)
      ring = BlinkingRing(memory, object, *text_clip);
    if (ring)
    {
      const float top = RingTop(memory, port, ring->model_scale);
      if (top > 0)
      {
        plate.spot = ring->centre;
        plate.bubble = top;
        plate.scale = top / kTypicalRingTop;
      }
    }
    if (plate.bubble == 0)
      plate.scale = BubbleScale(head, clip);
    plate.scale = std::clamp(plate.scale, kScaleMin, kScaleMax);
    // In play the game keeps both players on camera; off it is a pan or a cut, so no name.
    if (!plate.spot.off_screen)
      plates.push_back(std::move(plate));
  }
  return plates;
}


bool FpsHudVisible(GuestMemory& memory)
{
  if (!Word(memory, kCutsceneActive) || !Word(memory, kCutsceneHideHud) || !Word(memory, kLevel) ||
      !Word(memory, kStreamLevel) || !Word(memory, kStreamHide))
  {
    return false;
  }
  if (memory.Read32(kCutsceneActive) != 0 || memory.Read32(kCutsceneHideHud) != 0)
    return false;
  if (static_cast<s32>(memory.Read32(kStreamLevel)) != -1 && memory.Read32(kStreamHide) != 0)
    return false;
  const auto menu = MenuId(memory);
  if (!menu || *menu == kFpsHiddenMenu)
    return false;
  const u32 level = memory.Read32(kLevel);
  if (!InMem1(level) || !Word(memory, level + kLevelId) || !Word(memory, level + kLevelInfo))
    return false;
  if (memory.Read32(level + kLevelId) == kLevelHiddenId)
    return false;
  const u32 info = memory.Read32(level + kLevelInfo);
  if (!InMem1(info) || !Word(memory, info + 4))
    return false;
  const u32 flags = memory.Read32(info + 4);
  return (flags & kHudOn) != 0 && (flags & kHudOff) == 0;
}

bool WantsNameplateHooks()
{
  return Lsw1();
}

void OnTextProjection(const Core::CPUThreadGuard& guard)
{
  if (!Lsw1())
    return;
  GuardMemory memory(guard);
  if (!Word(memory, TEXT_PROJECTION) || memory.Read32(TEXT_PROJECTION) != 0x9421FFC0)
    return;

  Mtx clip{};
  const bool valid = ReadClip(memory, &clip);
  std::lock_guard lock(g_lock);
  g_text_clip = valid ? std::optional{clip} : std::nullopt;
}

void OnFlip(const Core::CPUThreadGuard& guard, u32 return_address)
{
  if (!Lsw1())
    return;
  GuardMemory memory(guard);
  // A launcher's loader runs before the game is in RAM.
  if (!Word(memory, FLIP) || memory.Read32(FLIP) != FLIP_WORD)
    return;
  // The launcher's "Player names" setting.
  static const bool off = Orca::GetEnv("ORCA_NAMEPLATES") == "off";
  std::optional<Mtx> text_clip;
  {
    std::lock_guard lock(g_lock);
    text_clip = std::exchange(g_text_clip, std::nullopt);
  }
  std::vector<Plate> plates;
  if (return_address == SWAP_FLIP_RETURN && !off &&
      !g_nameplates_hidden.load(std::memory_order_relaxed))
  {
    plates = FromGame(memory, LauncherNames(), text_clip);
  }
  std::lock_guard lock(g_lock);
  g_plates = std::move(plates);
}

void LatchForPicture()
{
  std::lock_guard lock(g_lock);
  g_shown = g_plates;
}

void Sample(const Core::CPUThreadGuard& guard)
{
  if (!Lsw1())
  {
    Clear();
    return;
  }
  GuardMemory memory(guard);
  const bool fps_hud = FpsHudVisible(memory);
  const bool z_pressed =
      memory.Valid(kShoulderButtons) && (memory.Read8(kShoulderButtons) & kZButton) != 0;
  std::lock_guard lock(g_lock);
  UpdateNameplateVisibility(z_pressed, std::chrono::steady_clock::now());
  // Hidden now, not from the next picture on.
  if (g_nameplates_hidden.load(std::memory_order_relaxed))
  {
    g_plates.clear();
    g_shown.clear();
  }
  g_room_timer_hud_visible = fps_hud;
}

void Clear()
{
  std::lock_guard lock(g_lock);
  g_plates.clear();
  g_shown.clear();
  g_text_clip.reset();
  g_nameplates_hidden = false;
  g_z_pressed_at.reset();
  g_z_hold_handled = false;
  g_room_timer.reset();
  g_room_timer_hud_visible = false;
}

std::vector<Plate> Current()
{
  std::lock_guard lock(g_lock);
  return g_shown;
}

void SetRoomTimer(std::optional<std::string> text)
{
  std::lock_guard lock(g_lock);
  g_room_timer = std::move(text);
}

std::optional<std::string> CurrentRoomTimer()
{
  std::lock_guard lock(g_lock);
  if (!g_room_timer_hud_visible)
    return std::nullopt;
  return g_room_timer;
}

void LoadFont()
{
  const std::string path = File::GetSysDirectory() + "Orca/Fonts/PodraceMenu-Regular.ttf";
  ImFontConfig config;
  config.Flags |= ImFontFlags_NoLoadError;
  g_menu_font = ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), 0.0f, &config);
}

void ClearFont()
{
  g_menu_font = nullptr;
  g_font_cache = {};
  g_font_cache_next = 0;
}

namespace
{
float OutlineWidth(float px)
{
  return std::max(1.0f, std::round(px * 0.055f));
}

// ImGui's text size includes line spacing. Use the bottom of the rendered glyphs for the gap.
float InkBottom(ImFont* font, float px, std::string_view text)
{
  ImFontBaked* const baked = font->GetFontBaked(px);
  float bottom = 0;
  for (std::size_t i = 0; i < text.size();)
  {
    const char32_t code = GameFont::NextCodePoint(text, &i);
    const auto* glyph = baked->FindGlyph(
        code <= IM_UNICODE_CODEPOINT_MAX ? static_cast<ImWchar>(code) : IM_UNICODE_CODEPOINT_INVALID);
    if (glyph && glyph->Visible)
      bottom = std::max(bottom, glyph->Y1);
  }
  return bottom * px / baked->Size + OutlineWidth(px);
}

// Lettering as the game draws it (LEGO_FONT_06): light letters inside a black outline about a
// twelfth of the capital height thick, on no backdrop.
void GameText(ImDrawList* dl, ImFont* font, float px, ImVec2 at, ImU32 letters, float fade,
              const char* text)
{
  const float stroke = OutlineWidth(px);
  const float inner = std::max(1.0f, std::round(stroke / 2));
  const ImU32 outline = IM_COL32(0, 0, 0, static_cast<int>(std::lround(255.0f * fade)));
  const auto draw_ring = [&](float r) {
    for (const ImVec2 d : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1),
                           ImVec2(-0.7f, -0.7f), ImVec2(0.7f, -0.7f), ImVec2(-0.7f, 0.7f),
                           ImVec2(0.7f, 0.7f)})
    {
      dl->AddText(font, px, ImVec2(at.x + std::round(d.x * r), at.y + std::round(d.y * r)),
                  outline, text);
    }
  };
  draw_ring(stroke);
  if (inner != stroke)
    draw_ring(inner);
  dl->AddText(font, px, at, letters, text);
}

// The seat colour lifted toward white, as the game tints its white lettering (Text3D's colour).
ImU32 SeatLetters(int port, float fade)
{
  const ImVec4 seat = ImGui::ColorConvertU32ToFloat4(SeatColour(port, 1.0f));
  constexpr float lift = 0.45f;
  return ImGui::ColorConvertFloat4ToU32(ImVec4(seat.x + (1 - seat.x) * lift,
                                               seat.y + (1 - seat.y) * lift,
                                               seat.z + (1 - seat.z) * lift, fade));
}
}  // namespace

void DrawNameplates(ImDrawList* dl, float x, float y, float w, float h)
{
  if (!dl || !(w >= 1.0f) || !(h >= 1.0f))
    return;
  const std::vector<Plate> plates = Current();
  if (plates.empty())
  {
    g_held = {};
    return;
  }
  const float unit = Orca::UX::OverlayUnit(h);
  if (!(unit > 0))
    return;

  struct Laid
  {
    const Plate* plate;
    ImFont* font;
    float px;         // letter height
    ImVec2 min, max;  // the name's letters
  };
  const ImVec4 picture(x, y, w, h);
  if (picture.x != g_held_picture.x || picture.y != g_held_picture.y ||
      picture.z != g_held_picture.z || picture.w != g_held_picture.w)
  {
    g_held = {};
    g_held_picture = picture;
  }
  std::array<bool, kPorts> seen{};
  // A game pixel of the 480-line picture, in this target's pixels.
  const float deadzone = std::max(1.0f, h / 480.0f);

  Common::SmallVector<Laid, kPorts> laid;
  for (const Plate& plate : plates)
  {
    if (plate.name.empty())
      continue;
    const bool bubble = plate.bubble > 0;
    const float scale = plate.scale;
    const float px = 3.2f * unit * scale;
    ImFont* const font = FontForName(plate.name);
    const ImVec2 size = font->CalcTextSizeA(px, FLT_MAX, 0, plate.name.c_str());
    ImVec2 at(x + plate.spot.u * w, y + plate.spot.v * h);
    if (plate.port >= 0 && plate.port < kPorts)
    {
      HeldPort& port = g_held[plate.port];
      seen[plate.port] = true;
      if (port.bubble != bubble)
        port = {{}, bubble};
      if (!bubble)
      {
        const auto [hx, hy] = Steady(&port.held, at.x, at.y, deadzone);
        at = ImVec2(hx, hy);
      }
    }
    // Just over the head, or over the top of the game's bubble.
    const float gap = (bubble ? 0.2f : 0.4f * scale) * unit;
    const float bottom = at.y - (bubble ? plate.bubble * h : 0) - gap;
    Laid l{&plate, font, px, {}, {}};
    const float ink_bottom = bubble ? InkBottom(font, px, plate.name) : size.y;
    l.min = ImVec2(at.x - size.x / 2, bottom - ink_bottom);
    l.max = ImVec2(l.min.x + size.x, bottom);
    laid.push_back(l);
  }

  for (int port = 0; port < kPorts; ++port)
  {
    if (!seen[port])
      g_held[port] = {};
  }

  // Give a ring-anchored name priority when two names overlap.
  if (laid.size() == 2)
  {
    Laid& a = laid[0];
    Laid& b = laid[1];
    if (a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y)
    {
      Laid* upper = a.min.y <= b.min.y ? &a : &b;
      if ((a.plate->bubble > 0) != (b.plate->bubble > 0))
        upper = a.plate->bubble > 0 ? &b : &a;
      const Laid* lower = upper == &a ? &b : &a;
      const float lift = upper->max.y - lower->min.y + 0.3f * unit;
      upper->min.y -= lift;
      upper->max.y -= lift;
    }
  }

  const float margin = 0.8f * unit;
  for (const Laid& l : laid)
  {
    const float fade = std::clamp(l.plate->fade, 0.0f, 1.0f);
    // Keep the name on the picture; ImGui draws text at whole pixels.
    const float nw = l.max.x - l.min.x, nh = l.max.y - l.min.y;
    const ImVec2 name_at(
        std::round(std::clamp(l.min.x, x + margin, std::max(x + margin, x + w - margin - nw))),
        std::round(std::clamp(l.min.y, y + margin, std::max(y + margin, y + h - margin - nh))));
    GameText(dl, l.font, l.px, name_at, SeatLetters(l.plate->port, fade), fade,
             l.plate->name.c_str());
  }
}

void DrawRoomTimer(ImDrawList* dl, float x, float y, float w, float h)
{
  if (!dl || !(w >= 1.0f))
    return;
  const std::optional<std::string> room_timer = CurrentRoomTimer();
  const float unit = Orca::UX::OverlayUnit(h);
  if (room_timer && !room_timer->empty() && unit > 0)
  {
    // Matches LSW1's in-game FPS display (levels_6.c fn_800D8038):
    // Text3D(buf, 0.85f, -0.85f, 1.0f, 0.4f, 0.4f, 0.4f, 0xC, 0xFF, 0xFF, 0xFF)
    // NDC (0.85, -0.85) -> picture (0.925, 0.925), right/bottom-aligned in the HUD font.
    const float timer_px = 4.6f * unit;
    ImFont* const font = FontForName(*room_timer);
    const char* const text = room_timer->c_str();
    const ImVec2 size = font->CalcTextSizeA(timer_px, FLT_MAX, 0, text);
    const ImVec2 text_at(std::round(x + 0.925f * w - size.x), std::round(y + 0.925f * h - size.y));
    const float stroke = std::max(1.0f, std::round(timer_px * 0.045f));
    const ImU32 outline = IM_COL32(0, 0, 0, 230);
    const ImU32 white = IM_COL32(255, 255, 255, 255);
    for (const ImVec2 offset :
         {ImVec2(-stroke, 0), ImVec2(stroke, 0), ImVec2(0, -stroke), ImVec2(0, stroke),
          ImVec2(-stroke, -stroke), ImVec2(stroke, -stroke), ImVec2(-stroke, stroke),
          ImVec2(stroke, stroke)})
    {
      dl->AddText(font, timer_px, ImVec2(text_at.x + offset.x, text_at.y + offset.y), outline,
                  text);
    }
    dl->AddText(font, timer_px, text_at, white, text);
  }
}
}  // namespace Orca::UX::Lsw1
