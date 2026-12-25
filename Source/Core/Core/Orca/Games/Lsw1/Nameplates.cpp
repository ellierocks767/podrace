// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/Games/Lsw1/Nameplates.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>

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
constexpr int kPorts = 2;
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
constexpr u32 kMenuDepth = 0x80408A24;
constexpr u32 kMenuStack = 0x803D906C;
constexpr u32 kMenuEntry = 0xE0;
constexpr u32 kMenuEntries = 10;  // gMenuStack is 0x8C0 bytes
constexpr u32 kMenuId = 0x14;
// GameCube MEM1.
constexpr u32 kMem1 = 0x80000000;
constexpr u32 kMem1End = 0x81800000;

std::mutex g_lock;
std::optional<std::string> g_room_timer;
bool g_room_timer_hud_visible = false;

bool InMem1(u32 address)
{
  return address >= kMem1 && address < kMem1End;
}

bool Word(GuestMemory& memory, u32 address)
{
  return memory.Valid(address) && memory.Valid(address + 3);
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

bool Lsw1()
{
  const Orca::Profile* profile = Orca::ActiveProfile();
  return profile && (profile->game_id == GAME_ID || profile->disc == GAME_ID);
}

// The launcher's names and switch, read once.
const Names& LauncherNames()
{
  static const Names names = [] {
    Names out;
    const char* vars[kPorts] = {"ORCA_NAME_P1", "ORCA_NAME_P2"};
    // The names go into the game's memory, so both PCs must read the same bytes. std::getenv would
    // give Windows an accented name in its own code page.
    for (int port = 0; port < kPorts; ++port)
      out[port] = Shown(Orca::GetEnv(vars[port]), port);
    return out;
  }();
  return names;
}

bool LauncherEnabled()
{
  static const bool enabled = [] {
    const char* value = std::getenv("ORCA_NAMEPLATES");
    return !value || std::string_view(value) != "off";
  }();
  return enabled;
}

// The next code point of UTF-8 `text` from `*i`, or U+FFFD for a malformed sequence.
char32_t NextCodePoint(std::string_view text, std::size_t* i)
{
  const auto byte = [&](std::size_t at) { return static_cast<unsigned char>(text[at]); };
  const unsigned char lead = byte(*i);
  const std::size_t want = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 0;
  if (want == 0 || *i + want > text.size())
  {
    ++*i;
    return 0xFFFD;
  }
  char32_t code = want == 1 ? lead : lead & (0x7F >> want);
  for (std::size_t k = 1; k < want; ++k)
  {
    if ((byte(*i + k) & 0xC0) != 0x80)
    {
      ++*i;
      return 0xFFFD;
    }
    code = (code << 6) | (byte(*i + k) & 0x3F);
  }
  *i += want;
  return code;
}

// Latin-1's letters U+00C0..U+00FF without their accents ("" drops the character).
constexpr std::array<std::string_view, 64> kLatin1{
    "A", "A", "A", "A", "A", "A", "AE", "C", "E", "E",  "E", "E", "I", "I", "I", "I",
    "D", "N", "O", "O", "O", "O", "O",  "x", "O", "U",  "U", "U", "U", "Y", "Th", "ss",
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e",  "e", "e", "i", "i", "i", "i",
    "d", "n", "o", "o", "o", "o", "o",  "",  "o", "u",  "u", "u", "u", "y", "th", "y"};

// What the game's font can draw of one character.
std::string_view Letters(char32_t code, char* ascii)
{
  if (code == '~')
    code = '-';
  if (code < 0x20 || code == 0x7F)
    code = ' ';
  if (code >= 0x20 && code < 0x7F)
  {
    *ascii = static_cast<char>(code);
    return {ascii, 1};
  }
  if (code >= 0xC0 && code <= 0xFF)
    return kLatin1[code - 0xC0];
  return {};
}
}  // namespace

std::string Shown(std::string_view raw, int port)
{
  std::string name;
  std::size_t chars = 0;
  for (std::size_t i = 0; i < raw.size() && chars < kNameChars;)
  {
    char ascii;
    const std::string_view letters = Letters(NextCodePoint(raw, &i), &ascii);
    if (letters.empty() || (letters == " " && (name.empty() || name.back() == ' ')))
      continue;
    name += letters;
    ++chars;
  }
  while (!name.empty() && name.back() == ' ')
    name.pop_back();
  // An accent's replacement can run two letters; the field still holds it.
  name.resize(std::min(name.size(), kNameField - 1));
  return name.empty() ? "P" + std::to_string(port + 1) : name;
}

std::array<u8, kNametagHostSize> NametagHost(const Names& names, bool enabled)
{
  std::array<u8, kNametagHostSize> block{};
  const auto put32 = [&](std::size_t at, u32 value) {
    for (int k = 0; k < 4; ++k)
      block[at + k] = static_cast<u8>(value >> (24 - 8 * k));
  };
  put32(0, kNametagMagic);
  put32(4, enabled ? 1 : 0);
  for (int port = 0; port < kPorts; ++port)
  {
    const std::string name = Shown(names[port], port);
    std::memcpy(block.data() + 8 + port * kNameField, name.data(),
                std::min(name.size(), kNameField - 1));
  }
  return block;
}

bool WriteNametagHost(GuestMemory& memory, const Names& names, bool enabled)
{
  if (!Word(memory, kFmvEntry) || memory.Read32(kFmvEntry) != kBlr ||
      !Word(memory, kNametagHost + kNametagHostSize - 4))
  {
    return false;
  }
  const std::array<u8, kNametagHostSize> block = NametagHost(names, enabled);
  for (std::size_t at = 0; at < block.size(); at += 4)
  {
    const u32 word = (u32{block[at]} << 24) | (u32{block[at + 1]} << 16) |
                     (u32{block[at + 2]} << 8) | u32{block[at + 3]};
    const u32 address = kNametagHost + static_cast<u32>(at);
    if (memory.Read32(address) != word)
      memory.Write32(address, word);
  }
  return true;
}

void WriteNametags(const Core::CPUThreadGuard& guard)
{
  if (!Lsw1())
    return;
  GuardMemory memory(guard);
  WriteNametagHost(memory, LauncherNames(), LauncherEnabled());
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

void Sample(const Core::CPUThreadGuard& guard)
{
  if (!Lsw1())
  {
    Clear();
    return;
  }
  GuardMemory memory(guard);
  const bool fps_hud = FpsHudVisible(memory);
  std::lock_guard lock(g_lock);
  g_room_timer_hud_visible = fps_hud;
}

void Clear()
{
  std::lock_guard lock(g_lock);
  g_room_timer.reset();
  g_room_timer_hud_visible = false;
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

namespace
{
ImFont* g_menu_font = nullptr;  // Owned by the on-screen UI's ImGui atlas.

ImFont* FontFor(std::string_view text)
{
  if (!g_menu_font)
    return ImGui::GetFont();
  for (std::size_t i = 0; i < text.size();)
  {
    const char32_t code = GameFont::NextCodePoint(text, &i);
    if (code > IM_UNICODE_CODEPOINT_MAX || !g_menu_font->IsGlyphInFont(static_cast<ImWchar>(code)))
      return ImGui::GetFont();
  }
  return g_menu_font;
}
}  // namespace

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
    ImFont* const font = FontFor(*room_timer);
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
