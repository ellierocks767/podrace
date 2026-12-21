// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

// Co-op nameplates (Games/Lsw1/Nameplates.h). The projection is the decomp's clip multiply
// (NuVecMtxTransformH), each joined port gets a name while the HUD is up and no menu
// is, a player off camera gets none, a player the game marks with its bubble gets their name over
// it, and names follow the bubble's size.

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

TEST(Lsw1Nameplates, NameFollowsTheRingsDrawData)
{
  FakeMemory memory;
  Scene(memory);
  Player(memory, 0, kP0, 0, -1, 0, true);
  Player(memory, 1, kP1, 0, -1, 0, true);

  constexpr u32 ring = 0x803FD4E0 + 3 * 0x9C;
  memory.Fill(ring, 0x9C);
  memory.PutF(0x8040B094, 0.4f);  // Panel half-height.
  constexpr u32 display = 0x80602000;
  memory.Put32(kLevelData + 0x76C + 0x10 * 0xC8 + 8, display);
  memory.PutF(display + 0x94, 0.375f);  // Top of the ring mesh in model space.
  memory.Write16(ring + 0x7C, 0x87);
  memory.Write16(ring + 0x86, 0xC8);  // P2 ring.
  memory.Write8(ring + 0x8B, 1);
  memory.PutF(ring + 0x48, 0.5f);
  memory.PutF(ring + 0x4C, 0.4f);
  memory.PutF(ring + 0x60, 0.08f);

  auto plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_EQ(plates[0].bubble, 0.0f);
  EXPECT_FLOAT_EQ(plates[1].spot.u, 0.75f);
  EXPECT_FLOAT_EQ(plates[1].spot.v, 0.3f);
  EXPECT_FLOAT_EQ(plates[1].bubble, 0.0375f);
  const float small_scale = plates[1].scale;

  // A bigger ring raises the anchor and grows the text, with an independent font cap.
  memory.PutF(ring + 0x60, 0.1f);
  plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_FLOAT_EQ(plates[1].bubble, 0.046875f);
  EXPECT_GT(plates[1].scale, small_scale);
  memory.PutF(ring + 0x60, 0.16f);
  plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_FLOAT_EQ(plates[1].bubble, 0.075f);
  EXPECT_FLOAT_EQ(plates[1].scale, 1.25f);

  memory.Write8(ring + 0x8E, 1);  // Culled by the game's HUD projection.
  plates = FromGame(memory, kNames);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_EQ(plates[1].bubble, 0.0f);
  EXPECT_FLOAT_EQ(plates[1].spot.v, 0.5f);

  memory.Write8(ring + 0x8E, 0);
  memory.Write8(ring + 0x8B, 0);  // Inactive slot can still contain an old ring.
  EXPECT_EQ(FromGame(memory, kNames)[1].bubble, 0.0f);
  // The swap timer blinks the ring off, but its anchor still follows the player.
  constexpr u32 player_state = 0x80500100;
  memory.Put32(kP1 + 0xEEC, player_state);
  memory.PutF(player_state + 0x6F8, 1.3f);
  memory.PutF(kP1 + 0x90, 0.5f);
  memory.PutF(kP1 + 0x198, 0.3f);
  memory.PutF(kP1 + 0x98, 0);
  Mtx text_clip = Identity();
  text_clip[12] = 0.10f;  // Camera used by Text3D differs from the camera at the flip.
  plates = FromGame(memory, kNames, text_clip);
  ASSERT_EQ(plates.size(), 2u);
  EXPECT_FLOAT_EQ(plates[1].spot.u, 0.8f);
  EXPECT_FLOAT_EQ(plates[1].spot.v, 0.3f);
  EXPECT_GT(plates[1].bubble, 0.0f);
  EXPECT_LE(plates[1].scale, 1.25f);
  memory.PutF(kP1 + 0x90, 0.4f);
  EXPECT_FLOAT_EQ(FromGame(memory, kNames, text_clip)[1].spot.u, 0.75f);
  memory.PutF(player_state + 0x6F8, 0);
  EXPECT_EQ(FromGame(memory, kNames, text_clip)[1].bubble, 0.0f);
}

TEST(Lsw1Nameplates, NamesFollowTheBubblesSize)
{
  // An identity camera with perspective w = z: twice as far, half the span.
  Mtx clip{};
  clip[0] = clip[5] = clip[10] = 1;
  clip[11] = 1;  // w = z
  const float near = BubbleScale({0, 0, 2}, clip);
  const float far = BubbleScale({0, 0, 4}, clip);
  ASSERT_GT(near, 0.0f);
  EXPECT_NEAR(near / far, 2.0f, 1e-3f);
  // Behind the camera: no size.
  EXPECT_EQ(BubbleScale({0, 0, -2}, clip), 0.0f);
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

TEST(Lsw1Nameplates, ApproachEasesWithoutOvershoot)
{
  EXPECT_EQ(Approach(5.0f, 9.0f, 0.016f, 0.0f), 9.0f);
  EXPECT_EQ(Approach(5.0f, 9.0f, 0.0f, 0.1f), 5.0f);
  float value = 0.0f;
  float last = value;
  for (int i = 0; i < 60; ++i)
  {
    value = Approach(value, 1.0f, 1.0f / 60, 0.07f);
    EXPECT_GT(value, last);
    EXPECT_LE(value, 1.0f);
    last = value;
  }
  // A second's ease lands on the target for any practical purpose.
  EXPECT_NEAR(value, 1.0f, 1e-4f);
  // The rate is the same at any frame rate: two half steps make one whole.
  const float whole = Approach(0.0f, 1.0f, 0.02f, 0.07f);
  const float half = Approach(Approach(0.0f, 1.0f, 0.01f, 0.07f), 1.0f, 0.01f, 0.07f);
  EXPECT_NEAR(whole, half, 1e-5f);
}

TEST(Lsw1Nameplates, EdgeFadeOnlyAtThePictureEdges)
{
  EXPECT_EQ(EdgeFade(0.5f, 0.5f), 1.0f);
  EXPECT_EQ(EdgeFade(0.1f, 0.2f), 1.0f);
  EXPECT_EQ(EdgeFade(0.0f, 0.5f), 0.0f);
  EXPECT_EQ(EdgeFade(1.0f, 0.5f), 0.0f);
  EXPECT_EQ(EdgeFade(0.5f, 0.0f), 0.0f);
  EXPECT_EQ(EdgeFade(0.5f, 1.0f), 0.0f);
  EXPECT_EQ(EdgeFade(-0.2f, 0.5f), 0.0f);
  const float in = EdgeFade(0.03f, 0.5f);
  EXPECT_GT(in, 0.0f);
  EXPECT_LT(in, 1.0f);
  EXPECT_LT(EdgeFade(0.01f, 0.5f), in);
}

TEST(Lsw1Nameplates, HudCoverMeasuresTheCorners)
{
  // Mid-picture covers nothing.
  EXPECT_EQ(HudCover(Box{0.4f, 0.4f, 0.6f, 0.45f}, true), 0.0f);
  // Inside P1's portrait and hearts.
  EXPECT_NEAR(HudCover(Box{0.05f, 0.05f, 0.2f, 0.1f}, false), 1.0f, 1e-5f);
  // Inside P2's.
  EXPECT_NEAR(HudCover(Box{0.8f, 0.05f, 0.95f, 0.1f}, false), 1.0f, 1e-5f);
  // Over the stud count, top centre.
  EXPECT_NEAR(HudCover(Box{0.45f, 0.08f, 0.55f, 0.14f}, false), 1.0f, 1e-5f);
  // Just under it, where a name over a player near the top of the picture sits.
  EXPECT_EQ(HudCover(Box{0.42f, 0.19f, 0.58f, 0.24f}, false), 0.0f);
  // Half over the corner.
  EXPECT_NEAR(HudCover(Box{0.26f, 0.1f, 0.36f, 0.2f}, false), 0.5f, 1e-4f);
  // The room timer counts only while it shows.
  const Box timer{0.85f, 0.9f, 0.95f, 0.95f};
  EXPECT_NEAR(HudCover(timer, true), 1.0f, 1e-5f);
  EXPECT_EQ(HudCover(timer, false), 0.0f);
}

TEST(Lsw1Nameplates, StackOrderHoldsThroughACrossing)
{
  const Box apart_a{0.1f, 0.4f, 0.3f, 0.45f};
  const Box apart_b{0.6f, 0.4f, 0.8f, 0.45f};
  EXPECT_EQ(StackOrder(-1, apart_a, apart_b, false, false, 0.01f), -1);

  // Overlapping, the higher name goes on top.
  const Box high{0.3f, 0.40f, 0.5f, 0.45f};
  const Box low{0.35f, 0.42f, 0.55f, 0.47f};
  EXPECT_EQ(StackOrder(-1, high, low, false, false, 0.01f), 0);
  EXPECT_EQ(StackOrder(-1, low, high, false, false, 0.01f), 1);
  // Once chosen, the order stays while they overlap, though the heights swap.
  EXPECT_EQ(StackOrder(1, high, low, false, false, 0.01f), 1);
  EXPECT_EQ(StackOrder(0, low, high, false, false, 0.01f), 0);
  // A name over the bubble goes under the other.
  EXPECT_EQ(StackOrder(0, high, low, true, false, 0.01f), 1);
  EXPECT_EQ(StackOrder(1, high, low, false, true, 0.01f), 0);

  // Just apart, a held order stays within the slack and drops past it.
  const Box near_b{0.505f, 0.40f, 0.7f, 0.45f};
  EXPECT_EQ(StackOrder(-1, high, near_b, false, false, 0.01f), -1);
  EXPECT_EQ(StackOrder(0, high, near_b, false, false, 0.01f), 0);
  const Box far_b{0.52f, 0.40f, 0.7f, 0.45f};
  EXPECT_EQ(StackOrder(0, high, far_b, false, false, 0.01f), -1);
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
