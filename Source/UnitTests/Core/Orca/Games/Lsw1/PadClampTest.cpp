// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>

#include "Core/Orca/Games/Lsw1/PadClamp.h"
#include "Core/Orca/Session/PadCodec.h"

namespace
{
using Orca::Lsw1::CanonicalPad;
using Orca::Lsw1::ClampStick;
using Orca::Lsw1::ClampTrigger;

std::pair<s8, s8> Clamped(u8 x, u8 y, s8 max, s8 xy, s8 min)
{
  s8 cx = static_cast<s8>(x);
  s8 cy = static_cast<s8>(y);
  ClampStick(&cx, &cy, max, xy, min);
  return {cx, cy};
}

Orca::Net::Pad PlainPad()
{
  GCPadStatus status{};
  status.stickX = status.stickY = status.substickX = status.substickY = 0x80;
  status.isConnected = true;
  return Orca::Net::EncodePad(status);
}
}  // namespace

// The SDK's clamp on known points: the dead zone, the rim and the octagon's corner.
TEST(Lsw1PadClamp, ClampMatchesTheSdk)
{
  EXPECT_EQ(Clamped(15, 0, 72, 40, 15), std::make_pair(s8{0}, s8{0}));
  EXPECT_EQ(Clamped(16, 0, 72, 40, 15), std::make_pair(s8{1}, s8{0}));
  EXPECT_EQ(Clamped(static_cast<u8>(-16), 0, 72, 40, 15), std::make_pair(s8{-1}, s8{0}));
  EXPECT_EQ(Clamped(127, 0, 72, 40, 15), std::make_pair(s8{72}, s8{0}));
  EXPECT_EQ(Clamped(127, 127, 72, 40, 15), std::make_pair(s8{40}, s8{40}));
  EXPECT_EQ(ClampTrigger(30), 0);
  EXPECT_EQ(ClampTrigger(31), 1);
  EXPECT_EQ(ClampTrigger(255), 150);
}

// Every stick pair and trigger the wire can carry: the game reads the sent pad exactly as it would
// have read the raw one, and rounding is stable.
TEST(Lsw1PadClamp, CanonicalPadClampsTheSame)
{
  for (int x = 0; x < 256; ++x)
  {
    for (int y = 0; y < 256; ++y)
    {
      Orca::Net::Pad raw = PlainPad();
      raw[2] = raw[4] = static_cast<u8>(x);
      raw[3] = raw[5] = static_cast<u8>(y);
      const Orca::Net::Pad sent = CanonicalPad(raw);
      ASSERT_EQ(Clamped(sent[2], sent[3], 72, 40, 15), Clamped(raw[2], raw[3], 72, 40, 15))
          << x << "," << y;
      ASSERT_EQ(Clamped(sent[4], sent[5], 59, 31, 15), Clamped(raw[4], raw[5], 59, 31, 15))
          << x << "," << y;
      ASSERT_EQ(CanonicalPad(sent), sent) << x << "," << y;
    }
  }
  for (int t = 0; t < 256; ++t)
  {
    Orca::Net::Pad raw = PlainPad();
    raw[6] = static_cast<u8>(t);
    raw[7] = static_cast<u8>(255 - t);
    const Orca::Net::Pad sent = CanonicalPad(raw);
    ASSERT_EQ(ClampTrigger(sent[6]), ClampTrigger(raw[6])) << t;
    ASSERT_EQ(ClampTrigger(sent[7]), ClampTrigger(raw[7])) << t;
    ASSERT_EQ(CanonicalPad(sent), sent) << t;
  }
}

// Values the clamp tells apart stay apart, and values it can't, merge: a resting stick's wobble
// and a brushed trigger send nothing new.
TEST(Lsw1PadClamp, IgnoredMovementSendsTheSamePad)
{
  Orca::Net::Pad a = PlainPad();
  Orca::Net::Pad b = PlainPad();
  a[2] = 3;
  b[2] = static_cast<u8>(-9);
  a[6] = 12;
  b[6] = 30;
  EXPECT_EQ(CanonicalPad(a), CanonicalPad(b));
  b[2] = 16;
  EXPECT_NE(CanonicalPad(a), CanonicalPad(b));
}

TEST(Lsw1PadClamp, ButtonsAndUnpluggedUnchanged)
{
  Orca::Net::Pad pad = PlainPad();
  pad[0] = 0x5F;  // every button in the high byte, and the synced reset
  pad[1] = 0x7F;
  pad[2] = 5;
  const Orca::Net::Pad sent = CanonicalPad(pad);
  EXPECT_EQ(sent[0], 0x5F);
  EXPECT_EQ(sent[1], 0x7F);
  EXPECT_EQ(sent[2], 0);
  EXPECT_EQ(CanonicalPad(Orca::Net::UNPLUGGED_PAD), Orca::Net::UNPLUGGED_PAD);
}
