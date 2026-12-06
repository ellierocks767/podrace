// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/Games/Lsw1/Nameplates.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cfloat>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>

#include <imgui.h>

#include "Common/Buffer.h"
#include "Common/FileUtil.h"
#include "Common/Image.h"
#include "Common/Logging/Log.h"
#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/UX/Overlay.h"
#include "VideoCommon/AbstractGfx.h"
#include "VideoCommon/AbstractTexture.h"
#include "VideoCommon/RenderState.h"
#include "VideoCommon/TextureConfig.h"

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
constexpr u32 kLevelInfo = 0x1A8;
constexpr u32 kHudOn = 0x2;
constexpr u32 kHudOff = 0x4000;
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
// The bubble's radius as a share of the picture height, measured off a 918-pixel capture.
constexpr float kBubbleRadius = 0.04f;
// GameCube MEM1.
constexpr u32 kMem1 = 0x80000000;
constexpr u32 kMem1End = 0x81800000;
// NDC half-extent an off-camera name sits on.
constexpr float kEdge = 0.86f;
constexpr std::size_t kNameBytes = 20;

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

bool MenuUp(GuestMemory& memory)
{
  if (!Word(memory, kMenuDepth))
    return true;
  const u32 depth = memory.Read32(kMenuDepth);
  if (depth >= kMenuEntries)
    return true;
  const u32 at = kMenuStack + depth * kMenuEntry + kMenuId;
  if (!memory.Valid(at) || !memory.Valid(at + 1))
    return true;
  return static_cast<s16>(memory.Read16(at)) != -1;
}

// Where the game draws its bubble over this player, when it does.
bool Bubble(GuestMemory& memory, u32 object, Vec3* centre)
{
  if (!Word(memory, object + kHiddenWord) || !Word(memory, object + kBubbleY))
    return false;
  bool shown = (memory.Read32(object + kHiddenWord) & kHidden) != 0;
  if (!shown && Word(memory, object + kState))
  {
    const u32 state = memory.Read32(object + kState);
    shown = InMem1(state) && Word(memory, state + kRespawn) && F32(memory, state + kRespawn) > 0;
  }
  if (!shown)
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

// The top of the box the camera aims into (fn_800ACAF8), so the name clears the head.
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
      // fn_800ACAF8: aim = pos.y + (a + b) * scale * 0.5. The name sits at the top of that box.
      if (Finite(scale) && Finite(a) && Finite(b) && scale > 0.05f && scale < 50.0f)
      {
        const float full = (a + b) * scale;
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

// The game's menu font (LEGO_FONT_06, as the launcher draws it): white letters with a black
// outline baked in, so a white tint keeps both. Sys/Orca/Fonts holds the atlas and the .FNT: a
// glyph index per Latin-1 code from offset 32, then from offset 288 five little-endian floats per
// glyph (u0 v0 u1 v1, unused) in atlas units. Video thread only.
struct LegoFont
{
  static constexpr float GAP = -1.0f;   // atlas pixels between letters: they overlap by one
  static constexpr float SPACE = 16.0f; // atlas pixels: the font has no space glyph
  static constexpr u32 LEVELS = 4;

  const AbstractGfx* gfx = nullptr;
  bool tried = false;
  std::unique_ptr<AbstractTexture> texture;
  std::array<u8, 256> map{};
  std::vector<std::array<float, 4>> boxes;
  float atlas_w = 0, atlas_h = 0;
  float line = 0;  // a glyph's height in atlas pixels

  const std::array<float, 4>* Glyph(unsigned char c) const
  {
    const u8 index = map[c];
    return index < boxes.size() ? &boxes[index] : nullptr;
  }

  template <typename F>
  float Lay(std::string_view text, float px, F&& f) const
  {
    const float scale = px / line;
    float pen = 0;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
      if (i > 0)
        pen += GAP * scale;
      const unsigned char c = static_cast<unsigned char>(text[i]);
      if (const auto* g = Glyph(c))
      {
        const float gw = ((*g)[2] - (*g)[0]) * atlas_w * scale;
        f(*g, pen, gw);
        pen += gw;
      }
      else
      {
        pen += SPACE * scale;
      }
    }
    return std::max(0.0f, pen);
  }

  float Measure(std::string_view text, float px) const
  {
    return Lay(text, px, [](const auto&, float, float) {});
  }

  void Draw(ImDrawList* dl, ImVec2 pos, float px, std::string_view text, ImU32 tint) const
  {
    dl->AddCallback(&LinearSampler, nullptr);
    dl->PushTexture(*texture);
    Lay(text, px, [&](const std::array<float, 4>& g, float pen, float gw) {
      dl->AddImage(*texture, ImVec2(pos.x + pen, pos.y), ImVec2(pos.x + pen + gw, pos.y + px),
                   ImVec2(g[0], g[1]), ImVec2(g[2], g[3]), tint);
    });
    dl->PopTexture();
    dl->AddCallback(&PointSampler, nullptr);
  }

  static void LinearSampler(const ImDrawList*, const ImDrawCmd*)
  {
    if (g_gfx)
      g_gfx->SetSamplerState(0, RenderState::GetLinearSamplerState());
  }
  static void PointSampler(const ImDrawList*, const ImDrawCmd*)
  {
    if (g_gfx)
      g_gfx->SetSamplerState(0, RenderState::GetPointSamplerState());
  }
};
LegoFont g_font;

// Halves an RGBA8 image, averaging colour by alpha so the clear surround doesn't darken edges.
std::vector<u8> HalfSize(const std::vector<u8>& in, u32 w, u32 h)
{
  const u32 ow = std::max(1u, w / 2), oh = std::max(1u, h / 2);
  std::vector<u8> out(std::size_t{ow} * oh * 4);
  for (u32 y = 0; y < oh; ++y)
  {
    for (u32 x = 0; x < ow; ++x)
    {
      float rgb[3] = {}, a = 0;
      for (u32 k = 0; k < 4; ++k)
      {
        const u32 sx = std::min(w - 1, x * 2 + (k & 1)), sy = std::min(h - 1, y * 2 + (k >> 1));
        const u8* p = &in[(std::size_t{sy} * w + sx) * 4];
        const float pa = p[3] / 255.0f;
        for (int c = 0; c < 3; ++c)
          rgb[c] += p[c] * pa;
        a += pa;
      }
      u8* o = &out[(std::size_t{y} * ow + x) * 4];
      for (int c = 0; c < 3; ++c)
        o[c] = static_cast<u8>(a > 0 ? std::lround(rgb[c] / a) : 0);
      o[3] = static_cast<u8>(std::lround(a / 4 * 255));
    }
  }
  return out;
}

void LoadFont(LegoFont& font)
{
  const std::string dir = File::GetSysDirectory() + "Orca/Fonts/";
  std::string png, fnt;
  if (!File::ReadFileToString(dir + "lego_font_06.png", png) ||
      !File::ReadFileToString(dir + "lego_font_06.fnt", fnt) || fnt.size() < 288 + 20)
  {
    WARN_LOG_FMT(ROLLBACK, "LSW1 names: the game font is missing from {}", dir);
    return;
  }
  Common::UniqueBuffer<u8> pixels;
  u32 w = 0, h = 0;
  if (!Common::LoadPNG(std::span(reinterpret_cast<const u8*>(png.data()), png.size()), &pixels, &w,
                       &h) ||
      w == 0 || h == 0)
  {
    WARN_LOG_FMT(ROLLBACK, "LSW1 names: could not decode the game font");
    return;
  }
  std::memcpy(font.map.data(), fnt.data() + 32, 256);
  font.boxes.clear();
  for (std::size_t at = 288; at + 20 <= fnt.size(); at += 20)
  {
    std::array<float, 4> box{};
    for (int i = 0; i < 4; ++i)
    {
      u32 bits = 0;
      std::memcpy(&bits, fnt.data() + at + 4 * i, 4);  // little-endian on every host we build
      box[i] = std::bit_cast<float>(bits);
    }
    font.boxes.push_back(box);
  }
  font.atlas_w = static_cast<float>(w);
  font.atlas_h = static_cast<float>(h);
  font.line = (font.boxes.front()[3] - font.boxes.front()[1]) * font.atlas_h;
  if (!(font.line > 1.0f))
    return;

  const TextureConfig config(w, h, LegoFont::LEVELS, 1, 1, AbstractTextureFormat::RGBA8, 0,
                             AbstractTextureType::Texture_2DArray);
  font.texture = g_gfx->CreateTexture(config, "LSW1 name font");
  if (!font.texture)
    return;
  std::vector<u8> level(pixels.begin(), pixels.end());
  u32 lw = w, lh = h;
  for (u32 i = 0; i < LegoFont::LEVELS; ++i)
  {
    font.texture->Load(i, lw, lh, lw, level.data(), level.size());
    if (i + 1 < LegoFont::LEVELS)
    {
      level = HalfSize(level, lw, lh);
      lw = std::max(1u, lw / 2);
      lh = std::max(1u, lh / 2);
    }
  }
}

// The font, loaded on first use; null if it couldn't be.
const LegoFont* Font()
{
  if (!g_gfx)
    return nullptr;
  if (g_font.gfx != g_gfx.get())
  {
    (void)g_font.texture.release();  // the old backend's texture: its device is gone (as Kit)
    g_font.gfx = g_gfx.get();
    g_font.tried = false;
  }
  if (!g_font.tried)
  {
    g_font.tried = true;
    LoadFont(g_font);
  }
  return g_font.texture ? &g_font : nullptr;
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
    Vec3 bubble;
    if (Bubble(memory, object, &bubble))
    {
      plate.spot = Place(Transform(bubble, clip));
      plate.bubble = true;
    }
    // In play the game keeps both players on camera; off it is a pan or a cut, so no name.
    if (!plate.spot.off_screen)
      plates.push_back(std::move(plate));
  }
  return plates;
}

void Sample(const Core::CPUThreadGuard& guard)
{
  // The launcher's "Player names" setting.
  static const bool off = Orca::GetEnv("ORCA_NAMEPLATES") == "off";
  if (off || !Lsw1())
  {
    Clear();
    return;
  }
  GuardMemory memory(guard);
  std::vector<Plate> plates = FromGame(memory, LauncherNames());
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

void ReleaseGpu()
{
  g_font.texture.reset();
  g_font.gfx = nullptr;
  g_font.tried = false;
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
  const LegoFont* font = Font();

  const float px = 4.2f * unit;      // letter height
  const float pad_x = 0.9f * unit, pad_y = 0.35f * unit;
  const float tip = 1.1f * unit;     // the pointer's length
  const float gap = 0.5f * unit;     // between the head and the pointer's tip
  const float half = 0.9f * unit;    // the pointer's half width at its base

  struct Laid
  {
    const Plate* plate;
    ImVec2 min, max;  // the backdrop
    ImVec2 tip;       // where the pointer touches
    float text_w;
  };
  std::vector<Laid> laid;
  for (const Plate& plate : plates)
  {
    const float tw = font ? font->Measure(plate.name, px) :
                            ImGui::GetFont()->CalcTextSizeA(px, FLT_MAX, 0, plate.name.c_str()).x;
    const float pw = tw + 2 * pad_x, ph = px + 2 * pad_y;
    const ImVec2 at(x + plate.spot.u * w, y + plate.spot.v * h);
    Laid l{&plate, {}, {}, {}, tw};
    // Above the head, pointer down to it; over the game's bubble, pointer down to the bubble.
    const float clear = plate.bubble ? kBubbleRadius * h : 0.0f;
    l.tip = ImVec2(at.x, at.y - clear - gap);
    l.min = ImVec2(at.x - pw / 2, l.tip.y - tip - ph);
    l.max = ImVec2(l.min.x + pw, l.min.y + ph);
    laid.push_back(l);
  }

  // Two players side by side: lift the higher name clear of the other.
  if (laid.size() == 2)
  {
    Laid& a = laid[0];
    Laid& b = laid[1];
    const bool overlap = a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y &&
                         b.min.y < a.max.y;
    if (overlap)
    {
      Laid& upper = a.min.y <= b.min.y ? a : b;
      const Laid& lower = &upper == &a ? b : a;
      const float lift = upper.max.y - lower.min.y + 0.3f * unit;
      upper.min.y -= lift;
      upper.max.y -= lift;
    }
  }

  const float margin = 0.8f * unit;
  for (Laid& l : laid)
  {
    // Keep the name on the picture.
    const float sx = std::clamp(l.min.x, x + margin, x + w - margin - (l.max.x - l.min.x)) - l.min.x;
    const float sy = std::clamp(l.min.y, y + margin, y + h - margin - (l.max.y - l.min.y)) - l.min.y;
    l.min = ImVec2(l.min.x + sx, l.min.y + sy);
    l.max = ImVec2(l.max.x + sx, l.max.y + sy);
    const ImVec2 centre((l.min.x + l.max.x) / 2, (l.min.y + l.max.y) / 2);
    const float hw = (l.max.x - l.min.x) / 2, hh = (l.max.y - l.min.y) / 2;
    const float round = std::min(hh, 1.0f * unit);

    const int port = l.plate->port;
    const float fade = std::clamp(l.plate->fade, 0.0f, 1.0f);
    const ImU32 fill = SeatColour(port, 0.5f * fade);
    const ImU32 white = IM_COL32(255, 255, 255, static_cast<int>(std::lround(255.0f * fade)));

    // Pointer: from where the line to the tip leaves the backdrop, so the see-through shapes
    // don't overlap and darken.
    float dx = l.tip.x - centre.x, dy = l.tip.y - centre.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len > 1.0f)
    {
      dx /= len;
      dy /= len;
      const float t = std::min(std::fabs(dx) > 1e-4f ? hw / std::fabs(dx) : FLT_MAX,
                               std::fabs(dy) > 1e-4f ? hh / std::fabs(dy) : FLT_MAX);
      if (len > t + 1.0f)
      {
        const ImVec2 base(centre.x + dx * t, centre.y + dy * t);
        dl->AddTriangleFilled(ImVec2(base.x - dy * half, base.y + dx * half),
                              ImVec2(base.x + dy * half, base.y - dx * half), l.tip, fill);
      }
    }
    dl->AddRectFilled(l.min, l.max, fill, round);

    const ImVec2 text_at(centre.x - l.text_w / 2, l.min.y + pad_y);
    if (font)
    {
      font->Draw(dl, text_at, px, l.plate->name, white);
    }
    else
    {
      dl->AddText(nullptr, px, ImVec2(text_at.x + 1, text_at.y + 1), IM_COL32(0, 0, 0, static_cast<int>(std::lround(200.0f * fade))),
                  l.plate->name.c_str());
      dl->AddText(nullptr, px, text_at, white, l.plate->name.c_str());
    }
  }
}
}  // namespace Orca::UX::Lsw1
