// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

// LSW1's nametags (Games/Lsw1/Nameplates.h): the names as the game's font draws them, the block
// the in-game code reads, written only once the patches free its space and only where it differs.

#include <map>
#include <string>

#include <gtest/gtest.h>

#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Games/Lsw1/Nameplates.h"

using namespace Orca::UX::Lsw1;

namespace
{
class FakeMemory final : public Orca::UX::GuestMemory
{
public:
  bool Valid(u32 address) const override { return bytes.contains(address); }
  u8 Read8(u32 address) const override { return bytes.at(address); }
  u16 Read16(u32 address) const override
  {
    return static_cast<u16>(Read8(address) << 8 | Read8(address + 1));
  }
  u32 Read32(u32 address) const override
  {
    return u32(Read16(address)) << 16 | Read16(address + 2);
  }
  void Write8(u32 address, u8 value) override
  {
    bytes[address] = value;
    ++writes;
  }
  void Write16(u32 address, u16 value) override
  {
    Write8(address, static_cast<u8>(value >> 8));
    Write8(address + 1, static_cast<u8>(value));
  }
  void Write32(u32 address, u32 value) override
  {
    Write16(address, static_cast<u16>(value >> 16));
    Write16(address + 2, static_cast<u16>(value));
  }
  void Fill(u32 address, u32 size, u8 value = 0)
  {
    for (u32 i = 0; i < size; ++i)
      bytes[address + i] = value;
  }
  void Put32(u32 address, u32 value)
  {
    for (int i = 0; i < 4; ++i)
      bytes[address + i] = static_cast<u8>(value >> (24 - 8 * i));
  }

  std::map<u32, u8> bytes;
  int writes = 0;
};

// fn_8010CA18 as the patches leave it, with its free space.
void Freed(FakeMemory& memory)
{
  memory.Put32(kFmvEntry, kBlr);
  memory.Fill(kNametagHost, kNametagHostSize);
}

std::string Field(const FakeMemory& memory, int port)
{
  std::string out;
  for (u32 i = 0; i < kNameField; ++i)
  {
    const u8 c = memory.Read8(kNametagHost + 8 + port * kNameField + i);
    if (c == 0)
      break;
    out += static_cast<char>(c);
  }
  return out;
}
}  // namespace

TEST(Lsw1Nameplates, ShownNames)
{
  EXPECT_EQ(Shown("  Ada\t", 0), "Ada");
  EXPECT_EQ(Shown("", 0), "P1");
  EXPECT_EQ(Shown("   ", 1), "P2");
  EXPECT_EQ(Shown("a\n\n  b", 0), "a b");
  // Accents come off; `~` would start a colour code.
  EXPECT_EQ(Shown("Ren\xc3\xa9" "e~\xc3\x86sir", 0), "Renee-AEsir");
  // Characters the font lacks go, and a name of nothing but those is the seat's.
  EXPECT_EQ(Shown("\xe2\x98\x85Star\xe2\x98\x85", 0), "Star");
  EXPECT_EQ(Shown("\xe6\x97\xa5\xe6\x9c\xac", 1), "P2");
  // Malformed UTF-8 is dropped, not passed through.
  EXPECT_EQ(Shown("A\xc3", 0), "A");
  // At most 24 characters, like the room servers.
  EXPECT_EQ(Shown(std::string(30, 'x'), 0), std::string(24, 'x'));
  EXPECT_EQ(Shown(std::string(23, 'x') + "\xc3\xa9z", 0), std::string(23, 'x') + "e");
  // An accent that becomes two letters still fits the field.
  std::string wide;
  for (int i = 0; i < 24; ++i)
    wide += "\xc3\x86";
  EXPECT_EQ(Shown(wide, 0).size(), kNameField - 1);
}

TEST(Lsw1Nameplates, HostBlockLayout)
{
  const auto block = NametagHost({"Ada", ""}, true);
  EXPECT_EQ(block.size(), 72u);
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(block.data()), 4), "NTAG");
  EXPECT_EQ(block[7], 1);
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(block.data() + 8)), "Ada");
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(block.data() + 8 + kNameField)), "P2");
  EXPECT_EQ(block[8 + kNameField - 1], 0);
  EXPECT_EQ(block[8 + 2 * kNameField - 1], 0);
  EXPECT_EQ(NametagHost({"Ada", "Bo"}, false)[7], 0);
}

TEST(Lsw1Nameplates, WritesOnlyOnceThePatchesFreeTheSpace)
{
  FakeMemory memory;
  memory.Put32(kFmvEntry, 0x9421FFF0);  // stwu r1: the retail function
  memory.Fill(kNametagHost, kNametagHostSize, 0xAB);
  EXPECT_FALSE(WriteNametagHost(memory, {"Ada", "Bo"}, true));
  EXPECT_EQ(memory.writes, 0);

  FakeMemory unmapped;
  unmapped.Put32(kFmvEntry, kBlr);
  EXPECT_FALSE(WriteNametagHost(unmapped, {"Ada", "Bo"}, true));
  EXPECT_EQ(unmapped.writes, 0);
}

TEST(Lsw1Nameplates, WritesTheBlockAndOnlyWhatChanged)
{
  FakeMemory memory;
  Freed(memory);
  EXPECT_TRUE(WriteNametagHost(memory, {"Ada", "Kenobi_Fan"}, true));
  EXPECT_EQ(memory.Read32(kNametagHost), kNametagMagic);
  EXPECT_EQ(memory.Read32(kNametagHost + 4), 1u);
  EXPECT_EQ(Field(memory, 0), "Ada");
  EXPECT_EQ(Field(memory, 1), "Kenobi_Fan");

  // The same block again (each re-run of a frame) writes nothing.
  const int before = memory.writes;
  EXPECT_TRUE(WriteNametagHost(memory, {"Ada", "Kenobi_Fan"}, true));
  EXPECT_EQ(memory.writes, before);

  // Switched off: one word.
  EXPECT_TRUE(WriteNametagHost(memory, {"Ada", "Kenobi_Fan"}, false));
  EXPECT_EQ(memory.Read32(kNametagHost + 4), 0u);
  EXPECT_EQ(memory.writes, before + 4);

  // A shorter name clears the old one's tail.
  EXPECT_TRUE(WriteNametagHost(memory, {"Ada", "Bo"}, true));
  EXPECT_EQ(Field(memory, 1), "Bo");
  for (u32 i = 2; i < kNameField; ++i)
    EXPECT_EQ(memory.Read8(kNametagHost + 8 + kNameField + i), 0);
}
