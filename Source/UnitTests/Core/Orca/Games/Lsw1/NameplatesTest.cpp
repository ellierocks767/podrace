// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

// Co-op nameplates (Games/Lsw1/Nameplates.h). The projection is the decomp's clip multiply
// (NuVecMtxTransformH), each joined port gets a name while the HUD is up and no menu
// is, a player off camera gets none, and and a player the game would mark with its bubble
// is flagged for Podrace's marker in its place.

#include <bit>
#include <cmath>
#include <map>
#include <string>
#include <vector>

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
  void PutF(u32 address, float value) { Put32(address, std::bit_cast<u32>(value)); }

  std::map<u32, u8> bytes;
  int writes = 0;
};

constexpr u32 kPlayers = 0x801D5338;
constexpr u32 kClip = 0x801B1778;
constexpr u32 kP0 = 0x80400000;
constexpr u32 kP1 = 0x80402000;
constexpr u32 kHudFade = 0x80408F00;
constexpr u32 kHudFadeShown = 0x801A53CC;
constexpr u32 kHudSlide = 0x8040A6BC;
constexpr u32 kLevel = 0x80409410;
constexpr u32 kLevelData = 0x80600000;
constexpr u32 kLevelInfo = 0x80601000;
constexpr u32 kMenuDepth = 0x80408A24;
constexpr u32 kMenuStack = 0x803D906C;
constexpr u32 kCutsceneActive = 0x8040AFAC;
constexpr u32 kCutsceneHideHud = 0x8040AFE0;
constexpr u32 kStreamLevel = 0x8040AF64;
constexpr u32 kStreamHide = 0x8040AF90;

Mtx Identity()
{
  Mtx m{};
  m[0] = m[5] = m[10] = m[15] = 1;
  return m;
}

// Menu `id` open at stack depth `depth`; -1 is none.
void Menu(FakeMemory& memory, u32 depth, s16 id)
{
  memory.Put32(kMenuDepth, depth);
  memory.Fill(kMenuStack, 0x8C0, 0xFF);
  memory.Write16(kMenuStack + depth * 0xE0 + 0x14, static_cast<u16>(id));
}

// The HUD up, no menu, an identity clip matrix.
void Scene(FakeMemory& memory, u32 flags = 0x2)
{
  Menu(memory, 0, -1);
  memory.PutF(kHudFade, 1);
  memory.PutF(kHudFadeShown, 1);
  memory.PutF(kHudSlide, 1);
  memory.Put32(kLevel, kLevelData);
  memory.Fill(kLevelData, 0x1B0);
  memory.Put32(kLevelData + 0x1A8, kLevelInfo);
  memory.Fill(kLevelInfo, 8);
  memory.Put32(kLevelInfo + 4, flags);
  memory.Put32(kCutsceneActive, 0);
  memory.Put32(kCutsceneHideHud, 0);
  memory.Put32(kStreamLevel, 0xFFFFFFFFu);
  memory.Put32(kStreamHide, 0);
  memory.Fill(kClip, 64);
  for (int i = 0; i < 4; ++i)
    memory.PutF(kClip + static_cast<u32>(i * 20), 1);
}

// No character data, so the head is 1 above `pos`.
void Player(FakeMemory& memory, int port, u32 object, float x, float y, float z, bool joined)
{
  memory.Put32(kPlayers + static_cast<u32>(port * 4), object);
  memory.Fill(object, 0x1080);
  memory.Put32(object + 0x20C, joined ? 0x01000000 : 0);
  memory.PutF(object + 0x6C, x);
  memory.PutF(object + 0x70, y);
  memory.PutF(object + 0x74, z);
}

const Names kNames{"Ada", "  Bo  "};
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

TEST(Lsw1Nameplates, OnCameraIsThePoint)
{
  const Spot spot = Place(Transform({0.5f, 0.5f, 0}, Identity()));
  EXPECT_FALSE(spot.off_screen);
  EXPECT_NEAR(spot.u, 0.75f, 1e-4f);
  EXPECT_NEAR(spot.v, 0.25f, 1e-4f);
}

TEST(Lsw1Nameplates, OffCameraClampsToThatEdge)
{
  const Spot right = Place({4, 0, 0, 1});
  EXPECT_TRUE(right.off_screen);
  EXPECT_GT(right.u, 0.9f);
  EXPECT_LT(right.u, 1.0f);
  EXPECT_NEAR(right.v, 0.5f, 1e-3f);

  const Spot behind = Place({0.2f, 0, 0, -1});
  EXPECT_TRUE(behind.off_screen);
  EXPECT_LT(behind.u, 0.1f);
}

TEST(Lsw1Nameplates, NamesFollowBothPlayers)
{
  FakeMemory memory;
  Scene(memory);
  // Head y = -1 + 1 = 0, so the identity clip puts them on the centre.
  Player(memory, 0, kP0, 0, -1, 0, true);
  Player(memory, 1, kP1, 5, -1, 0, true);
  const int writes = memory.writes;
  const std::vector<Plate> plates = FromGame(memory, kNames);
  EXPECT_EQ(memory.writes, writes);
  ASSERT_EQ(plates.size(), 1u);
  EXPECT_EQ(plates[0].name, "Ada");
  EXPECT_EQ(plates[0].port, 0);
  EXPECT_FALSE(plates[0].spot.off_screen);
  EXPECT_NEAR(plates[0].spot.u, 0.5f, 1e-3f);
  EXPECT_NEAR(plates[0].spot.v, 0.5f, 1e-3f);
  // Bo is off camera, which in play is a pan or a cut: no name.
  Player(memory, 1, kP1, 0.5f, -1, 0, true);
  const std::vector<Plate> both = FromGame(memory, kNames);
  ASSERT_EQ(both.size(), 2u);
  EXPECT_EQ(both[1].name, "Bo");
  EXPECT_NEAR(both[1].spot.u, 0.75f, 1e-3f);
}

TEST(Lsw1Nameplates, YodaUsesTheUpperExtent)
{
  FakeMemory memory;
  Scene(memory);
  Player(memory, 0, kP0, 0, 0.1f, 0, true);
  constexpr u32 kCharacter = 0x80500100;
  memory.Put32(kP0 + 0x64, kCharacter);
  memory.PutF(kCharacter + 0x38, 1.0f);
  memory.PutF(kP0 + 0x1014, -0.16f);
  memory.PutF(kP0 + 0x1018, 0.16f);

  const auto plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 1u);
  EXPECT_NEAR(plates[0].spot.v, 0.37f, 1e-4f);
}

TEST(Lsw1Nameplates, HiddenWhileAMenuIsUp)
{
  FakeMemory memory;
  Scene(memory);
  Player(memory, 0, kP0, 0, -1, 0, true);
  Player(memory, 1, kP1, 0, -1, 0, true);
  ASSERT_EQ(FromGame(memory, kNames).size(), 2u);
  Menu(memory, 1, 26);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
  Menu(memory, 0, 2);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
  Menu(memory, 1, -1);
  EXPECT_EQ(FromGame(memory, kNames).size(), 2u);
  memory.Put32(kMenuDepth, 40);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
}

TEST(Lsw1Nameplates, MarkerTakesTheGamesBubble)
{
  FakeMemory memory;
  Scene(memory);
  Player(memory, 0, kP0, 0, -1, 0, true);
  Player(memory, 1, kP1, 0, -1, 0, true);
  // The bubble's point: (+0x90, +0x198 + 0.1, +0x98).
  memory.PutF(kP1 + 0x90, 0.5f);
  memory.PutF(kP1 + 0x198, 0.3f);
  memory.PutF(kP1 + 0x98, 0);
  EXPECT_FALSE(FromGame(memory, kNames)[1].hidden);
  // Hidden from the camera long enough.
  memory.Put32(kP1 + 0xF28, 0x40);
  std::vector<Plate> plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_FALSE(plates[0].hidden);
  EXPECT_TRUE(plates[1].hidden);
  EXPECT_NEAR(plates[1].spot.u, 0.75f, 1e-3f);
  EXPECT_NEAR(plates[1].spot.v, 0.3f, 1e-3f);
  // The game's timer (a respawn or a swap) flags a player in plain view: their name stays over
  // their head, with no ring.
  memory.Put32(kP1 + 0xF28, 0);
  constexpr u32 kState = 0x80500100;
  memory.Fill(kState, 0x700);
  memory.Put32(kP1 + 0xEEC, kState);
  memory.PutF(kState + 0x6F8, 1.5f);
  plates = FromGame(memory, kNames);
  EXPECT_FALSE(plates[1].hidden);
  EXPECT_TRUE(plates[1].flagged);
  EXPECT_NEAR(plates[1].spot.v, plates[0].spot.v, 1e-3f);
  // It blinks as the game's did under two seconds left: off for 0.2 of every 0.4.
  memory.PutF(kState + 0x6F8, 1.3f);
  EXPECT_FALSE(FromGame(memory, kNames)[1].flagged);
  memory.PutF(kState + 0x6F8, 2.5f);
  EXPECT_TRUE(FromGame(memory, kNames)[1].flagged);
  memory.PutF(kState + 0x6F8, 0);
  EXPECT_FALSE(FromGame(memory, kNames)[1].flagged);
  // Out of sight wins over the timer.
  memory.PutF(kState + 0x6F8, 2.5f);
  memory.Put32(kP1 + 0xF28, 0x40);
  EXPECT_TRUE(FromGame(memory, kNames)[1].hidden);
  EXPECT_FALSE(FromGame(memory, kNames)[1].flagged);
}

TEST(Lsw1Nameplates, RingScalesWithTheCamerasDistance)
{
  FakeMemory memory;
  Scene(memory);
  // A perspective clip: x and y scaled by 2, w = z (the camera looks down +z).
  memory.Fill(kClip, 64);
  memory.PutF(kClip + 0, 2);
  memory.PutF(kClip + 20, 2);
  memory.PutF(kClip + 40, 1);
  memory.PutF(kClip + 44, 1);
  Player(memory, 0, kP0, 0, -1, 4, true);
  Player(memory, 1, kP1, 0, -1, 4, true);
  memory.Put32(kP1 + 0xF28, 0x40);
  memory.PutF(kP1 + 0x90, 0);
  memory.PutF(kP1 + 0x198, -0.1f);
  memory.PutF(kP1 + 0x98, 4);
  // Unreadable ring model: no size, so the draw falls back to the measured one.
  std::vector<Plate> plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  ASSERT_TRUE(plates[1].hidden);
  EXPECT_EQ(plates[1].ring, 0.0f);

  // Level special 0xC9 (P1/blue, picked by +0x284 == 0): scene, special, display.
  constexpr u32 kScene = 0x80610000, kSpecial = 0x80611000, kInstance = 0x80612000;
  constexpr u32 kGobjs = 0x80613000, kGobj = 0x80614000;
  const u32 slot = kLevelData + 0x76C + 0xC9 * 16;
  memory.Fill(kLevelData, 0x76C + 0x100 * 16);
  memory.Put32(kLevelData + 0x1A8, kLevelInfo);
  memory.Put32(kLevelInfo + 4, 0x2);  // the table runs over the level info; put its flags back
  memory.Put32(slot, kScene);
  memory.Put32(slot + 4, kSpecial);
  memory.Put32(slot + 8, 0);
  memory.Fill(kScene, 0x20);
  memory.Put32(kScene + 0x14, kGobjs);
  memory.Fill(kSpecial, 0x50);
  memory.Put32(kSpecial + 0x40, kInstance);
  memory.Fill(kInstance, 0x50);
  memory.Write16(kInstance + 0x40, 2);
  memory.Fill(kGobjs, 16);
  memory.Put32(kGobjs + 8, kGobj);
  memory.Fill(kGobj, 0x50);
  memory.PutF(kGobj + 0x1C, -1.5f);  // box min x
  memory.PutF(kGobj + 0x28, 1.5f);   // box max x

  plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  // At depth 4: 0.32 world units span 2 * 0.32 / 4 = 0.16 of NDC x, so the game scales the model
  // by 0.16 * 0.525 and its half-width 1.5 is that over a HUD half-height of 224 / 572.5.
  const float hud = 224.0f / 572.5f;
  const float near_ring = 1.5f * 0.16f * 0.525f / hud / 2;
  EXPECT_NEAR(plates[1].ring, near_ring, 1e-5f);
  // Twice as far, half the size.
  memory.PutF(kP1 + 0x98, 8);
  Player(memory, 0, kP0, 0, -1, 8, true);
  plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_NEAR(plates[1].ring, near_ring / 2, 1e-5f);
}

TEST(Lsw1Nameplates, NamesOffStillMarkHiddenPlayers)
{
  std::vector<Plate> plates{{0, "Anakin", {0.2f, 0.4f}, false}, {1, "Obi-Wan", {0.7f, 0.3f}, true}};
  MarkersOnly(&plates);
  ASSERT_EQ(plates.size(), 1u);
  EXPECT_EQ(plates[0].port, 1);
  EXPECT_TRUE(plates[0].hidden);
  // The ring shows the seat, not a name.
  EXPECT_TRUE(plates[0].name.empty());
  // One the game flags after a respawn or swap gets the seat as its name.
  plates = {{0, "Anakin", {0.2f, 0.4f}, false, true}};
  MarkersOnly(&plates);
  ASSERT_EQ(plates.size(), 1u);
  EXPECT_EQ(plates[0].name, "P1");
}

TEST(Lsw1Nameplates, OnlyJoinedPlayersGetNames)
{
  // A lone player's partner is the AI, without the joined flag.
  FakeMemory memory;
  Scene(memory);
  Player(memory, 0, kP0, 0, -1, 0, true);
  Player(memory, 1, kP1, 0, -1, 0, false);
  auto plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 1u);
  EXPECT_EQ(plates[0].port, 0);
  memory.Put32(kPlayers + 4, 0);
  EXPECT_EQ(FromGame(memory, kNames).size(), 1u);

  // Player two alone, after player one dropped out.
  Player(memory, 0, kP0, 0, -1, 0, false);
  Player(memory, 1, kP1, 0, -1, 0, true);
  plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 1u);
  EXPECT_EQ(plates[0].port, 1);

  Player(memory, 1, kP1, 0, -1, 0, false);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
}

TEST(Lsw1Nameplates, HiddenWithTheHud)
{
  FakeMemory memory;
  Player(memory, 0, kP0, 0, -1, 0, true);
  Player(memory, 1, kP1, 0, -1, 0, true);
  Scene(memory, 0x2 | 0x4000);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
  Scene(memory, 0);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
  Scene(memory);
  memory.PutF(kHudFade, 0.5f);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
  Scene(memory);
  EXPECT_EQ(FromGame(memory, kNames).size(), 2u);
}

TEST(Lsw1Nameplates, FollowsTheHeartsSlidingIn)
{
  // Intros and cutscenes keep the hearts off screen (slide 0); the names come in with them.
  FakeMemory memory;
  Scene(memory);
  Player(memory, 0, kP0, 0, -1, 0, true);
  Player(memory, 1, kP1, 0, -1, 0, true);
  memory.PutF(kHudSlide, 0);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
  memory.PutF(kHudSlide, 0.5f);
  auto plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_NEAR(plates[0].fade, 0.7071f, 1e-3f);
  memory.PutF(kHudSlide, 1);
  plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_NEAR(plates[0].fade, 1.0f, 1e-6f);
}

TEST(Lsw1Nameplates, UsesTheCharacterExtentForTheHead)
{
  FakeMemory memory;
  Scene(memory);
  Player(memory, 0, kP0, 0, 0, 0, true);
  Player(memory, 1, kP1, 0, -1, 0, true);
  constexpr u32 kData = 0x80500000;
  memory.Put32(kP0 + 0x64, kData);
  memory.Fill(kData, 0x40);
  memory.PutF(kData + 0x38, 0.25f);
  memory.PutF(kP0 + 0x1014, 1);
  memory.PutF(kP0 + 0x1018, 1);
  // Full extent (1+1)*0.25 = 0.5, so the head is at y=0.5: v = 0.25.
  const std::vector<Plate> plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_FALSE(plates[0].spot.off_screen);
  EXPECT_NEAR(plates[0].spot.v, 0.25f, 1e-4f);
}

TEST(Lsw1Nameplates, NoClipMatrixDrawsNothing)
{
  FakeMemory memory;
  Scene(memory);
  memory.Fill(kClip, 64);
  Player(memory, 0, kP0, 0, -1, 0, true);
  Player(memory, 1, kP1, 0, -1, 0, true);
  EXPECT_TRUE(FromGame(memory, kNames).empty());
}

TEST(Lsw1Nameplates, ShownNames)
{
  EXPECT_EQ(Shown("  Ada\t", 0), "Ada");
  EXPECT_EQ(Shown("", 0), "P1");
  EXPECT_EQ(Shown("   ", 1), "P2");
  EXPECT_EQ(Shown("a\nb", 0), "a b");
  // 19 ASCII bytes then a two-byte letter cut at 20: the cut letter goes.
  EXPECT_EQ(Shown(std::string(19, 'x') + "\xc3\xa9z", 0), std::string(19, 'x'));
  EXPECT_EQ(Shown(std::string(18, 'x') + "\xc3\xa9z", 0), std::string(18, 'x') + "\xc3\xa9");
}

TEST(Lsw1Nameplates, StandingNamesHoldStill)
{
  Held held;
  EXPECT_EQ(Steady(&held, 100.4f, 50.6f, 1.0f), (std::array<float, 2>{100.4f, 50.6f}));
  // Drift within a pixel either way, around the rounding edge: the name stays put.
  for (const float d : {0.3f, -0.4f, 0.9f, -0.9f, 0.2f})
    EXPECT_EQ(Steady(&held, 100.4f + d, 50.6f - d, 1.0f), (std::array<float, 2>{100.4f, 50.6f}));
  // A move pulls the name along, trailing by the deadzone, one axis at a time.
  EXPECT_EQ(Steady(&held, 102.0f, 50.8f, 1.0f), (std::array<float, 2>{101.0f, 50.6f}));
  EXPECT_EQ(Steady(&held, 102.5f, 48.0f, 1.0f), (std::array<float, 2>{101.5f, 49.0f}));
  // A steady walk moves the name the same amount every frame, with no hold-then-jump.
  for (int i = 1; i <= 5; ++i)
  {
    const auto [hx, hy] = Steady(&held, 102.5f + 0.3f * i, 48.0f, 1.0f);
    EXPECT_NEAR(hx, 101.5f + 0.3f * i, 1e-4f);
    EXPECT_EQ(hy, 49.0f);
  }
  // A fresh hold starts where the point is.
  held = {};
  EXPECT_EQ(Steady(&held, 7.0f, 8.0f, 1.0f), (std::array<float, 2>{7.0f, 8.0f}));
}

TEST(Lsw1Nameplates, FpsHudHiddenDuringCutscenesAndHudOffLevels)
{
  FakeMemory memory;
  Scene(memory);
  EXPECT_TRUE(FpsHudVisible(memory));

  memory.Put32(kCutsceneActive, 1);
  EXPECT_FALSE(FpsHudVisible(memory));
  memory.Put32(kCutsceneActive, 0);

  memory.Put32(kCutsceneHideHud, 1);
  EXPECT_FALSE(FpsHudVisible(memory));
  memory.Put32(kCutsceneHideHud, 0);

  memory.Put32(kStreamLevel, 1);
  memory.Put32(kStreamHide, 1);
  EXPECT_FALSE(FpsHudVisible(memory));
  memory.Put32(kStreamLevel, 0xFFFFFFFFu);
  memory.Put32(kStreamHide, 0);

  Menu(memory, 0, 0x18);
  EXPECT_FALSE(FpsHudVisible(memory));
  Menu(memory, 0, -1);

  memory.Put32(kLevelData + 0x198, 0x7E);
  EXPECT_FALSE(FpsHudVisible(memory));
  memory.Put32(kLevelData + 0x198, 1);

  Scene(memory, 0);
  EXPECT_FALSE(FpsHudVisible(memory));
  Scene(memory, 0x4002);
  EXPECT_FALSE(FpsHudVisible(memory));

  Scene(memory);
  const int before = memory.writes;
  EXPECT_TRUE(FpsHudVisible(memory));
  EXPECT_EQ(memory.writes, before);
}
