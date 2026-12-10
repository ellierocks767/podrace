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

#include <imgui.h>

#include "Common/FileUtil.h"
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
// The game's portrait bubble over a player it can't see (FindContext, fn_80102BE0,
// 0x80103010..0x80103194). 0x800AD23C sets +0xF28 bit 0x40 once the camera's ray to the player has
// been blocked for HIDDENTIME; a respawning player (+0xEEC -> +0x6F8 above 0) gets it too. It sits
// at (+0x90 x, +0x198 + 0.1, +0x98 z).
constexpr u32 kHiddenWord = 0xF28;
constexpr u32 kHidden = 0x40;
constexpr u32 kState = 0xEEC;
constexpr u32 kRespawn = 0x6F8;
constexpr u32 kBubbleX = 0x90;
constexpr u32 kBubbleZ = 0x98;
constexpr u32 kBubbleY = 0x198;
constexpr float kBubbleLift = 0.1f;
// The bubble's radius as a share of the picture height, measured off a 918-pixel capture. Only a
// fallback for when its size can't be read (BubbleRing).
constexpr float kBubbleRadius = 0.04f;
// How the game sizes the bubble each frame. FindContext queues it with Text3D (fn_800D5680) at
// 2 * lbl_804094D8 (0.16) with flags 0x87. Flag 4 makes fn_800D5EC8 set its scale to the NDC x
// span of that many world units along the camera's right axis (MenuHeader +0xB8) times
// lbl_804094A0 (0.525); fn_800D6028 then draws the ring's model at that scale at depth ~1 in the
// HUD view, whose half-height there is lbl_8040B094 = 224 / (1145 * 0.5) (fn_800D9784).
constexpr float kBubbleWorld = 0.32f;
constexpr float kBubbleScale = 0.525f;
constexpr float kHudHalfHeight = 224.0f / (1145.0f * 0.5f);
// The ring's model, level special 0xC8 (icon_back_green) or 0xC9 (icon_back_blue) in the table at
// level +0x76C, 16 bytes each (nuhspecial_s: scene, special, display). FindContext picks 0xC9
// when the player's +0x284 byte is 0.
constexpr u32 kSpecials = 0x76C;
constexpr u32 kSpecialSize = 16;
constexpr u32 kRingGreen = 0xC8;
constexpr u32 kRingBlue = 0xC9;
constexpr u32 kRingPick = 0x284;
// In its last two seconds a respawn blinks: shown while fmod(timer, 0.4) >= 0.2 (NuFmod,
// 0x8010305C, lbl_801A99B8/D0/D4).
constexpr float kRespawnSteady = 2.0f;
constexpr float kRespawnBlink = 0.4f;
constexpr float kRespawnBlinkOn = 0.2f;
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

// Why the game would draw its bubble over this player (GL5E4F.patches skips the draw): they are
// out of its sight, or its timer runs (a respawn or a character swap, the player in plain view),
// blinking under two seconds left.
enum class BubbleFor
{
  None,
  Hidden,
  Timer,
};

BubbleFor BubbleReason(GuestMemory& memory, u32 object)
{
  if (!Word(memory, object + kHiddenWord))
    return BubbleFor::None;
  if ((memory.Read32(object + kHiddenWord) & kHidden) != 0)
    return BubbleFor::Hidden;
  if (!Word(memory, object + kState))
    return BubbleFor::None;
  const u32 state = memory.Read32(object + kState);
  if (!InMem1(state) || !Word(memory, state + kRespawn))
    return BubbleFor::None;
  const float t = F32(memory, state + kRespawn);
  const bool shown =
      t > 0 && (t >= kRespawnSteady || std::fmod(t, kRespawnBlink) >= kRespawnBlinkOn);
  return shown ? BubbleFor::Timer : BubbleFor::None;
}

// Where the game would centre its bubble.
bool Bubble(GuestMemory& memory, u32 object, Vec3* centre)
{
  if (!Word(memory, object + kBubbleY))
    return false;
  const Vec3 at{F32(memory, object + kBubbleX), F32(memory, object + kBubbleY) + kBubbleLift,
                F32(memory, object + kBubbleZ)};
  if (!Finite(at.x) || !Finite(at.y) || !Finite(at.z))
    return false;
  if (std::fabs(at.x) > 1.0e5f || std::fabs(at.y) > 1.0e5f || std::fabs(at.z) > 1.0e5f)
    return false;
  *centre = at;
  return true;
}

// Half the width of the ring's model, in its own units (nuspecial.c fn_800137D0: the gobj's
// bounding box, or the display special's).
std::optional<float> RingModelRadius(GuestMemory& memory, u32 object)
{
  if (!Word(memory, kLevel) || !memory.Valid(object + kRingPick))
    return std::nullopt;
  const u32 level = memory.Read32(kLevel);
  const u32 index = memory.Read8(object + kRingPick) == 0 ? kRingBlue : kRingGreen;
  const u32 slot = level + kSpecials + index * kSpecialSize;
  if (!InMem1(level) || !Word(memory, slot + 8))
    return std::nullopt;
  const u32 scene = memory.Read32(slot);
  const u32 special = memory.Read32(slot + 4);
  const u32 display = memory.Read32(slot + 8);
  u32 box = 0;
  if (special != 0)
  {
    // gobjs[special->instance->objid], box min at +0x1C, max at +0x28.
    if (!InMem1(scene) || !InMem1(special) || !Word(memory, scene + 0x14) ||
        !Word(memory, special + 0x40))
      return std::nullopt;
    const u32 instance = memory.Read32(special + 0x40);
    if (!InMem1(instance) || !memory.Valid(instance + 0x41))
      return std::nullopt;
    const s16 id = static_cast<s16>(memory.Read16(instance + 0x40));
    const u32 gobjs = memory.Read32(scene + 0x14);
    if (id < 0 || !InMem1(gobjs) || !Word(memory, gobjs + id * 4u))
      return std::nullopt;
    const u32 gobj = memory.Read32(gobjs + id * 4u);
    if (!InMem1(gobj))
      return std::nullopt;
    box = gobj + 0x1C;
  }
  else if (InMem1(display))
  {
    box = display + 0x80;  // boundsMin, then boundsMax at +0x90
  }
  if (box == 0 || !Word(memory, box) || !Word(memory, box + 0x0C))
    return std::nullopt;
  const float half = (F32(memory, box + 0x0C) - F32(memory, box)) / 2;
  if (!Finite(half) || half < 0.01f || half > 100.0f)
    return std::nullopt;
  return half;
}

// The radius the game gives its bubble at `centre` this frame, as a share of the picture height.
std::optional<float> BubbleRing(GuestMemory& memory, u32 object, Vec3 centre, const Mtx& clip)
{
  const std::optional<float> model = RingModelRadius(memory, object);
  if (!model)
    return std::nullopt;
  // The camera's right axis: the clip matrix's x column is it times the projection's x scale.
  const float rx = clip[0], ry = clip[4], rz = clip[8];
  const float len = std::sqrt(rx * rx + ry * ry + rz * rz);
  if (!Finite(len) || len < 1.0e-6f)
    return std::nullopt;
  const Vec3 side{centre.x + rx / len * kBubbleWorld, centre.y + ry / len * kBubbleWorld,
                  centre.z + rz / len * kBubbleWorld};
  const Clip a = Transform(centre, clip);
  const Clip b = Transform(side, clip);
  if (!(a.w > 1.0e-4f) || !(b.w > 1.0e-4f))
    return std::nullopt;
  const float scale = std::fabs(b.x / b.w - a.x / a.w) * kBubbleScale;
  const float ring = *model * scale / kHudHalfHeight / 2;
  if (!Finite(ring) || ring <= 0.0f || ring > 1.0f)
    return std::nullopt;
  return ring;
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

// Where each port's name was last drawn (video thread only). A held spot is dropped when its port
// has no name, is hidden from the camera or comes back into view, or the picture changes size or
// place.
struct HeldPort
{
  Held held;
  bool hidden = false;
};
std::array<HeldPort, kPorts> g_held;
ImVec4 g_held_picture;

ImFont* FontForName(std::string_view name)
{
  if (!g_menu_font)
    return ImGui::GetFont();

  for (std::size_t i = 0; i < name.size();)
  {
    const char32_t code = GameFont::NextCodePoint(name, &i);
    if (code > IM_UNICODE_CODEPOINT_MAX || !g_menu_font->IsGlyphInFont(static_cast<ImWchar>(code)))
      return ImGui::GetFont();
  }
  return g_menu_font;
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

std::vector<Plate> FromGame(GuestMemory& memory, const Names& names)
{
  if (!HudShown(memory) || MenuUp(memory))
    return {};
  const float fade = HudIn(memory);
  if (fade <= 0.0f)
    return {};
  Mtx clip{};
  if (!ReadClip(memory, &clip))
    return {};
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
    const BubbleFor reason = BubbleReason(memory, object);
    Vec3 bubble;
    if (reason == BubbleFor::Hidden && Bubble(memory, object, &bubble))
    {
      plate.spot = Place(Transform(bubble, clip));
      plate.hidden = true;
      plate.ring = BubbleRing(memory, object, bubble, clip).value_or(0.0f);
    }
    // In plain view the name over the head already says who it is; the ring is only for a player
    // behind something, whose head would be hidden.
    plate.flagged = reason == BubbleFor::Timer;
    // In play the game keeps both players on camera; off it is a pan or a cut, so no name.
    if (!plate.spot.off_screen)
      plates.push_back(std::move(plate));
  }
  return plates;
}

void MarkersOnly(std::vector<Plate>* plates)
{
  std::erase_if(*plates, [](const Plate& plate) { return !plate.hidden && !plate.flagged; });
  for (Plate& plate : *plates)
  {
    if (plate.hidden)
      plate.name.clear();
    else
      plate.name = Shown("", plate.port);
  }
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

bool WantsFlipHook()
{
  return Lsw1();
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
  std::vector<Plate> plates;
  if (return_address == SWAP_FLIP_RETURN)
  {
    plates = FromGame(memory, LauncherNames());
    if (off || g_nameplates_hidden.load(std::memory_order_relaxed))
      MarkersOnly(&plates);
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
    MarkersOnly(&g_plates);
    MarkersOnly(&g_shown);
  }
  g_room_timer_hud_visible = fps_hud;
}

void Clear()
{
  std::lock_guard lock(g_lock);
  g_plates.clear();
  g_shown.clear();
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
}

namespace
{
// Lettering as the game draws it (LEGO_FONT_06): light letters inside a black outline about a
// twelfth of the capital height thick, on no backdrop.
void GameText(ImDrawList* dl, ImFont* font, float px, ImVec2 at, ImU32 letters, float fade,
              const char* text)
{
  const float stroke = std::max(1.0f, std::round(px * 0.055f));
  const ImU32 outline = IM_COL32(0, 0, 0, static_cast<int>(std::lround(255.0f * fade)));
  for (const float r : {stroke, std::max(1.0f, std::round(stroke / 2))})
  {
    for (const ImVec2 d : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1),
                           ImVec2(-0.7f, -0.7f), ImVec2(0.7f, -0.7f), ImVec2(-0.7f, 0.7f),
                           ImVec2(0.7f, 0.7f)})
    {
      dl->AddText(font, px, ImVec2(at.x + std::round(d.x * r), at.y + std::round(d.y * r)),
                  outline, text);
    }
  }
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

  const float px = 3.6f * unit;     // letter height
  const float gap = 0.4f * unit;    // between the head and the arrow's point
  const char* const arrow = "\xE2\x86\x93";  // the game's own down arrow (U+2193, byte 0x23)

  struct Laid
  {
    const Plate* plate;
    ImFont* font;
    ImVec2 min, max;  // the name's letters
    ImVec2 at;        // the head, or the centre of the game's bubble
    float ring;       // the radius of the ring in its place
    // The whole stack, name to arrow point or ring, for keeping two apart.
    float left, right, bottom;
    bool lifted;  // moved above the other's stack; its arrow would point into it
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
  ImFont* const arrow_font = FontForName(arrow);
  const ImVec2 arrow_size = arrow_font->CalcTextSizeA(px, FLT_MAX, 0, arrow);

  std::vector<Laid> laid;
  for (const Plate& plate : plates)
  {
    ImFont* const font = FontForName(plate.name);
    const ImVec2 size = font->CalcTextSizeA(px, FLT_MAX, 0, plate.name.c_str());
    ImVec2 at(x + plate.spot.u * w, y + plate.spot.v * h);
    if (plate.port >= 0 && plate.port < kPorts)
    {
      HeldPort& port = g_held[plate.port];
      seen[plate.port] = true;
      if (port.hidden != plate.hidden)
        port = {{}, plate.hidden};
      const auto [hx, hy] = Steady(&port.held, at.x, at.y, deadzone);
      at = ImVec2(hx, hy);
    }
    // The game's bubble grows and shrinks with the camera's distance, and so does the ring.
    const float ring = (plate.ring > 0 ? plate.ring : kBubbleRadius) * h;
    Laid l{&plate, font, {}, {}, at, ring, 0, 0, 0, false};
    // Above the head with the arrow down to it, or above the ring that replaces the bubble.
    const float bottom = plate.hidden ? at.y - ring - gap : at.y - gap - arrow_size.y;
    l.min = ImVec2(at.x - size.x / 2, bottom - size.y);
    l.max = ImVec2(l.min.x + size.x, bottom);
    const float half = std::max(size.x / 2, plate.hidden ? ring : arrow_size.x / 2);
    l.left = at.x - half;
    l.right = at.x + half;
    l.bottom = plate.hidden ? at.y + ring : at.y - gap;
    if (plate.name.empty())
      l.min.y = l.max.y = at.y - ring;
    laid.push_back(l);
  }

  for (int port = 0; port < kPorts; ++port)
  {
    if (!seen[port])
      g_held[port] = {};
  }

  // Two players close together: lift the higher name above the other's whole stack (its name
  // and arrow, or its name and ring). The lifted name keeps no arrow, which would point down
  // into the other name; it reads as the second name over that spot.
  if (laid.size() == 2)
  {
    Laid& a = laid[0];
    Laid& b = laid[1];
    const bool overlap = a.left < b.right && b.left < a.right && a.min.y < b.bottom &&
                         b.min.y < a.bottom;
    if (overlap)
    {
      Laid* upper = a.min.y <= b.min.y ? &a : &b;
      Laid* lower = upper == &a ? &b : &a;
      // Only a name can move; a ring stays where the game's bubble was.
      if (upper->plate->name.empty())
        std::swap(upper, lower);
      if (!upper->plate->name.empty())
      {
        const float lift = upper->max.y - lower->min.y + 0.3f * unit;
        if (lift > 0)
        {
          upper->min.y -= lift;
          upper->max.y -= lift;
        }
        upper->lifted = true;
      }
    }
  }

  const float margin = 0.8f * unit;
  for (const Laid& l : laid)
  {
    const int port = l.plate->port;
    const float fade = std::clamp(l.plate->fade, 0.0f, 1.0f);
    const ImU32 letters = SeatLetters(port, fade);
    // ImGui draws text at whole pixels.
    const ImVec2 at(std::round(l.at.x), std::round(l.at.y));

    if (l.plate->hidden)
    {
      const float ring = l.ring;
      // In place of the game's portrait bubble: a ring of its size in the seat colour, edged in
      // black like the game's icons, around the seat's "P1"/"P2" in the game's lettering.
      const ImU32 black = IM_COL32(0, 0, 0, static_cast<int>(std::lround(255.0f * fade)));
      const float band = std::max(2.0f, std::round(0.2f * ring));
      const float edge = std::max(1.0f, std::round(0.06f * ring));
      dl->AddCircleFilled(at, ring, IM_COL32(0, 0, 0, static_cast<int>(std::lround(110.0f * fade))),
                          48);
      dl->AddCircle(at, ring - band / 2, black, 48, band + 2 * edge);
      dl->AddCircle(at, ring - band / 2, SeatColour(port, fade), 48, band);
      const std::string seat = Shown("", port);
      ImFont* const seat_font = FontForName(seat);
      const float seat_px = std::min(px, 0.9f * ring);
      const ImVec2 seat_size = seat_font->CalcTextSizeA(seat_px, FLT_MAX, 0, seat.c_str());
      GameText(dl, seat_font, seat_px,
               ImVec2(std::round(at.x - seat_size.x / 2), std::round(at.y - seat_size.y / 2)),
               IM_COL32(255, 255, 255, static_cast<int>(std::lround(255.0f * fade))), fade,
               seat.c_str());
    }
    if (l.plate->name.empty())
      continue;

    // Keep the name on the picture.
    const float nw = l.max.x - l.min.x, nh = l.max.y - l.min.y;
    const ImVec2 name_at(std::round(std::clamp(l.min.x, x + margin, x + w - margin - nw)),
                         std::round(std::clamp(l.min.y, y + margin, y + h - margin - nh)));
    if (!l.plate->hidden && !l.lifted)
    {
      GameText(dl, arrow_font, px,
               ImVec2(std::round(at.x - arrow_size.x / 2), name_at.y + nh), letters, fade,
               arrow);
    }
    GameText(dl, l.font, px, name_at, letters, fade, l.plate->name.c_str());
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
