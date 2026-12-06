// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include <map>

#include <gtest/gtest.h>

#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Games/Lsw1/DropOut.h"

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
  void Write8(u32 address, u8 value) override { bytes[address] = value; }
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

  std::map<u32, u8> bytes;
};

constexpr u32 kPlayers = 0x801D5338;
constexpr u32 kP0 = 0x80400000;
constexpr u32 kP1 = 0x80402000;
constexpr u32 kFlags = 0x20C;
constexpr u32 kJoined = 0x01000000;
constexpr u32 kLevel = 0x80409410;
constexpr u32 kLevelData = 0x80600000;
constexpr u32 kLevelInfo = 0x80601000;
constexpr u32 kMenuDepth = 0x80408A24;
constexpr u32 kMenuStack = 0x803D906C;
constexpr u32 kCutsceneActive = 0x8040AFAC;
constexpr u32 kPaused = 0x8040912C;
constexpr u32 kInputDisabled = 0x80409118;
constexpr u32 kForceMode1 = 0x80408FA0;
constexpr u32 kPendingLevel = 0x804093B0;
constexpr u32 kDemoState = 0x80408EA8;

void Gameplay(FakeMemory& mem, bool p0_joined, bool p1_joined)
{
  mem.Write32(kCutsceneActive, 0);
  mem.Write32(kPaused, 0);
  mem.Write32(kInputDisabled, 0);
  mem.Write32(kForceMode1, 0);
  mem.Write32(kDemoState, 0);
  mem.Write32(kPendingLevel, 0xFFFFFFFFu);

  mem.Write32(kMenuDepth, 0);
  mem.Fill(kMenuStack, 0x8C0, 0xFF);

  mem.Write32(kLevel, kLevelData);
  mem.Write32(kLevelData + 0x198, 0x10);  // normal gameplay area
  mem.Write32(kLevelData + 0x1A8, kLevelInfo);
  mem.Write32(kLevelInfo + 4, 0x2);  // HUD on, HUD-off clear

  mem.Write32(kPlayers, kP0);
  mem.Write32(kPlayers + 4, kP1);
  mem.Write32(kP0 + kFlags, p0_joined ? kJoined : 0);
  mem.Write32(kP1 + kFlags, p1_joined ? kJoined : 0);
}
}  // namespace

TEST(Lsw1DropOut, DetectsSingleDroppedOutSeat)
{
  FakeMemory mem;
  Gameplay(mem, true, false);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), 1);

  Gameplay(mem, false, true);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), 0);

  // Null second player pointer while P1 is joined also counts as P2 dropped out.
  Gameplay(mem, true, false);
  mem.Write32(kPlayers + 4, 0);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), 1);
}

TEST(Lsw1DropOut, RejectsBothJoinedOrNeitherJoined)
{
  FakeMemory mem;
  Gameplay(mem, true, true);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), std::nullopt);

  Gameplay(mem, false, false);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), std::nullopt);
}

TEST(Lsw1DropOut, RejectsMenusPauseCutscenesTransitionsAndSpecialAreas)
{
  FakeMemory mem;

  // Pause menu open
  Gameplay(mem, true, false);
  mem.Write32(kPaused, 1);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), std::nullopt);

  // Non-empty menu stack
  Gameplay(mem, true, false);
  mem.Write16(kMenuStack + 0x14, 2);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), std::nullopt);

  // Cutscene active
  Gameplay(mem, true, false);
  mem.Write32(kCutsceneActive, 1);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), std::nullopt);

  // Pending level load
  Gameplay(mem, true, false);
  mem.Write32(kPendingLevel, 0x25);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), std::nullopt);

  // Title / status / hidden frontend areas
  for (const u32 area : {0x7Cu, 0x7Du, 0x7Eu})
  {
    Gameplay(mem, true, false);
    mem.Write32(kLevelData + 0x198, area);
    EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), std::nullopt);
  }

  // HUD-off status/special screen flag
  Gameplay(mem, true, false);
  mem.Write32(kLevelInfo + 4, 0x4000);
  EXPECT_EQ(Orca::Lsw1::DroppedOutSeat(mem), std::nullopt);
}
