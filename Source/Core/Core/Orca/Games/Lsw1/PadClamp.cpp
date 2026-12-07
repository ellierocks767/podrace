// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/Games/Lsw1/PadClamp.h"

#include "Core/Orca/Session/PadCodec.h"

namespace Orca::Lsw1
{
void ClampStick(s8* px, s8* py, s8 max, s8 xy, s8 min)
{
  int x = *px;
  int y = *py;
  const int sign_x = x >= 0 ? 1 : -1;
  const int sign_y = y >= 0 ? 1 : -1;
  x = x >= 0 ? x : -x;
  y = y >= 0 ? y : -y;
  x = x <= min ? 0 : x - min;
  y = y <= min ? 0 : y - min;
  if (x == 0 && y == 0)
  {
    *px = *py = 0;
    return;
  }
  const int d = xy * y <= xy * x ? xy * x + (max - xy) * y : xy * y + (max - xy) * x;
  if (xy * max < d)
  {
    x = static_cast<s8>(xy * max * x / d);
    y = static_cast<s8>(xy * max * y / d);
  }
  *px = static_cast<s8>(sign_x * x);
  *py = static_cast<s8>(sign_y * y);
}

u8 ClampTrigger(u8 trigger)
{
  if (trigger <= TRIGGER_MIN)
    return 0;
  return static_cast<u8>((trigger > TRIGGER_MAX ? TRIGGER_MAX : trigger) - TRIGGER_MIN);
}

namespace
{
// The clamped value back out past the dead zone, so clamping it again gives the same value.
u8 Unclamp(s8 clamped, s8 min)
{
  if (clamped == 0)
    return 0;
  return static_cast<u8>(static_cast<s8>(clamped > 0 ? clamped + min : clamped - min));
}

void CanonicalStick(u8* wire_x, u8* wire_y, s8 max, s8 xy, s8 min)
{
  s8 x = static_cast<s8>(*wire_x);
  s8 y = static_cast<s8>(*wire_y);
  ClampStick(&x, &y, max, xy, min);
  *wire_x = Unclamp(x, min);
  *wire_y = Unclamp(y, min);
}

u8 CanonicalTrigger(u8 trigger)
{
  const u8 clamped = ClampTrigger(trigger);
  return clamped == 0 ? 0 : static_cast<u8>(clamped + TRIGGER_MIN);
}
}  // namespace

Orca::Net::Pad CanonicalPad(const Orca::Net::Pad& pad)
{
  if (Orca::Net::IsUnplugged(pad))
    return pad;
  // Wire bytes 2-5 are the sticks less their centre (PadCodec.h), as s8: what the SDK's PADRead
  // gives PADClamp with the default origin. 6-7 are the triggers.
  Orca::Net::Pad out = pad;
  CanonicalStick(&out[2], &out[3], STICK_MAX, STICK_XY, STICK_MIN);
  CanonicalStick(&out[4], &out[5], SUBSTICK_MAX, SUBSTICK_XY, SUBSTICK_MIN);
  out[6] = CanonicalTrigger(out[6]);
  out[7] = CanonicalTrigger(out[7]);
  return out;
}
}  // namespace Orca::Lsw1
