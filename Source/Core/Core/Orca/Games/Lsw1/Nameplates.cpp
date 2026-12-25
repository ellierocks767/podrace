// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/Games/Lsw1/Nameplates.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Profile.h"

namespace Orca::UX::Lsw1
{
namespace
{
constexpr int kPorts = 2;

bool Word(GuestMemory& memory, u32 address)
{
  return memory.Valid(address) && memory.Valid(address + 3);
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
}  // namespace Orca::UX::Lsw1
