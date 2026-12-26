// SPDX-License-Identifier: GPL-2.0-or-later
#include "game.h"

struct Timer
{
  u32 area, taken, door, current, previous, scene, playing;
  float x, one, y[2], size[2];
  char format[16];
  u8 ends[16], offset[22];
  u16 rules[];
};

struct Timer data __attribute__((section(".inline"))) = {
    .area = -1, .x = .90f, .one = 1, .y = {-.99f, -.89f}, .size = {.52f, .40f},
    .format = "%d:%02d.%03d",
#include "rules.h"
};

u32 tick(struct Timer* t)
{
  // Once per main game step, including pauses. The loader does not draw this HUD.
  u32 area = AREA, level = LEVEL, next = REQUEST;
  u32 door = 0;
  const u8* name = (const u8*)0x801DC964;
  for (int i = 0; i < 16 && name[i]; ++i)
    door = door * 3 + name[i];
  door &= 0x3fff;
  u32 old = t->door;
  t->door = door;
  if (area != t->area)
  {
    t->area = area;
    t->taken = t->current = 0;
  }

  if (level == 124)
    t->previous = 0;
  if (RESTART != -1 && FRESH)
  {
    t->current = 0;
    t->taken &= 0x7fffffff;
    return 0;
  }
  if (area > 20 || (t->taken & 0x80000000) || (t->ends[level >> 3] & (1 << (level & 7))))
    return 0;

  u32 scene = WORD(0x8040AFB0), playing = WORD(0x8040AFAC);
  int started = (scene != t->scene) | (playing > t->playing);
  t->scene = scene;
  t->playing = playing;

  // A held request only splits once. -1 tests bit 127, always clear.
  if (t->ends[next >> 3 & 15] & (1 << (next & 7)))
    goto end;
  u32 bit = 1;
  for (int i = t->offset[area]; i != t->offset[area + 1]; ++i, bit <<= 1)
  {
    u32 rule = t->rules[i];
    if (rule == (door | 0x8000) && started && scene)
    {
      u32 header = WORD(scene + 8);
      if (header && *(short*)(header + 4) != -1)
        goto end;
    }
    if (!(t->taken & bit) &&
        (rule == level || (old != door && (rule == door || rule == (old | 0x4000)))))
    {
      t->taken |= bit;
      goto split;
    }
  }
  goto time;

end:
  t->taken |= 0x80000000;
split:
  if (t->current)
    t->previous = t->current + 1;
  t->current = 0;
  if (t->taken & 0x80000000)
    return 0;
time:
  // A nonzero value encodes frames + 1. Zero hides a line during a load.
  if (!t->current && (next & RESTART) != -1)
    return 0;
  return ++t->current;
}
