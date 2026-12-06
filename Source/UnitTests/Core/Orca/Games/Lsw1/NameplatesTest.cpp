// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

// Co-op nameplates (Games/Lsw1/Nameplates.h). The projection is the decomp's clip multiply
// (NuVecMtxTransformH), and a player off that clip lands on the picture edge.

#include <bit>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Games/Lsw1/Nameplates.h"
#include "Core/Orca/Session/Events.h"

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
  void PutF(u32 address, float value) { Put32(address, std::bit_cast<u32>(value)); }

  std::map<u32, u8> bytes;
  int writes = 0;
};

constexpr u32 kPlayers = 0x801D5338;
constexpr u32 kClip = 0x801B1778;
constexpr u32 kP0 = 0x80400000;
constexpr u32 kP1 = 0x80402000;

Mtx Identity()
{
  Mtx m{};
  m[0] = m[5] = m[10] = m[15] = 1;
  return m;
}

void ClipIdentity(FakeMemory& memory)
{
  memory.Fill(kClip, 64);
  for (int i = 0; i < 4; ++i)
    memory.PutF(kClip + static_cast<u32>(i * 20), 1);
}

// In play, no character data, so the name sits 1.5 above `pos`.
void Player(FakeMemory& memory, int port, u32 object, float x, float y, float z, bool playing)
{
  memory.Put32(kPlayers + static_cast<u32>(port * 4), object);
  memory.Fill(object, 0x1020);
  memory.Put32(object + 0x20C, playing ? 0x01000000 : 0);
  memory.PutF(object + 0x6C, x);
  memory.PutF(object + 0x70, y);
  memory.PutF(object + 0x74, z);
}

Orca::Events::PortInfo Port(int port, std::string name)
{
  Orca::Events::PortInfo info;
  info.port = port;
  info.name = std::move(name);
  return info;
}
}  // namespace

TEST(Lsw1Nameplates, ClipMultiplyMatchesTheDecomp)
{
  // NuVecMtxTransformH: x' = x*_00 + y*_10 + z*_20 + _30, and the same for y, z, w.
  const Mtx m{2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 5, 6, 7, 8};
  const Clip clip = Transform({1, 1, 1}, m);
  EXPECT_FLOAT_EQ(clip.x, 7);
  EXPECT_FLOAT_EQ(clip.y, 9);
  EXPECT_FLOAT_EQ(clip.z, 11);
  EXPECT_FLOAT_EQ(clip.w, 8);
}

TEST(Lsw1Nameplates, OnCameraSitsAboveThePoint)
{
  const Spot spot = Place(Transform({0, 0, 0}, Identity()));
  EXPECT_FALSE(spot.off_screen);
  EXPECT_NEAR(spot.u, 0.5f, 1e-4f);
  EXPECT_LT(spot.v, 0.5f);
}

TEST(Lsw1Nameplates, OffCameraClampsToThatEdge)
{
  const Spot right = Place({4, 0, 0, 1});
  EXPECT_TRUE(right.off_screen);
  EXPECT_GT(right.u, 0.9f);
  EXPECT_NEAR(right.v, 0.5f, 1e-3f);

  const Spot behind = Place({0.2f, 0, 0, -1});
  EXPECT_TRUE(behind.off_screen);
  EXPECT_LT(behind.u, 0.1f);
}

TEST(Lsw1Nameplates, NamesFollowThePlayersInPlay)
{
  FakeMemory memory;
  ClipIdentity(memory);
  // Head y = -1.5 + 1.5 = 0, so the identity clip puts them on the centre.
  Player(memory, 0, kP0, 0, -1.5f, 0, true);
  Player(memory, 1, kP1, 5, -1.5f, 0, true);
  const int writes = memory.writes;
  const std::vector<Plate> plates =
      FromGame(memory, std::vector{Port(0, "Ada"), Port(1, "  Bo  ")});
  EXPECT_EQ(memory.writes, writes);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_EQ(plates[0].name, "Ada");
  EXPECT_EQ(plates[0].port, 0);
  EXPECT_FALSE(plates[0].off_screen);
  EXPECT_NEAR(plates[0].u, 0.5f, 1e-3f);
  EXPECT_EQ(plates[1].name, "Bo");
  EXPECT_TRUE(plates[1].off_screen);
  EXPECT_GT(plates[1].u, 0.9f);
}

TEST(Lsw1Nameplates, SkipsAPlayerWhoIsNotInPlay)
{
  FakeMemory memory;
  ClipIdentity(memory);
  Player(memory, 0, kP0, 0, -1.5f, 0, false);
  memory.Put32(kPlayers + 4, 0);
  const std::vector<Plate> plates = FromGame(memory, std::vector{Port(0, "Ada"), Port(1, "Bo")});
  EXPECT_TRUE(plates.empty());
}

TEST(Lsw1Nameplates, UsesTheCharacterExtentForTheHead)
{
  FakeMemory memory;
  ClipIdentity(memory);
  Player(memory, 0, kP0, 0, 0, 0, true);
  constexpr u32 kData = 0x80500000;
  memory.Put32(kP0 + 0x64, kData);
  memory.Fill(kData, 0x40);
  memory.PutF(kData + 0x38, 2);
  memory.PutF(kP0 + 0x1014, 1);
  memory.PutF(kP0 + 0x1018, 1);
  // Full extent (1+1)*2 = 4, so the head is at y=4, off the top of an identity clip.
  const std::vector<Plate> plates = FromGame(memory, std::vector{Port(0, "Ada")});
  ASSERT_EQ(plates.size(), 1u);
  EXPECT_TRUE(plates[0].off_screen);
  EXPECT_LT(plates[0].v, 0.1f);
}

TEST(Lsw1Nameplates, NoClipMatrixDrawsNothing)
{
  FakeMemory memory;
  Player(memory, 0, kP0, 0, -1.5f, 0, true);
  EXPECT_TRUE(FromGame(memory, std::vector{Port(0, "Ada")}).empty());
}
