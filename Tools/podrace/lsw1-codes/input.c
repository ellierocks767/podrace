// SPDX-License-Identifier: GPL-2.0-or-later
#include "game.h"

// PADStatus after PADClamp, indexed through the game's seat-to-port map.
u32 buttons(u32 seat)
{
  if (seat && (!PLAYER(1) || !(WORD(PLAYER(1) + 0x20c) & 0x1000000)))
    return -1;
  int port = WORD(0x8040A3C4 + 4 * seat);
  if (port < 0)
    return 0;
  u32 pad = WORD(0x802292C0 + 12 * port);
  int x = (signed char)(pad >> 8), y = (signed char)pad;
  // Use the sign bits to fold the stick outside its dead zone into the D-pad.
  return (pad >> 16 & 15) | (pad >> 20 & 0x1f0) |
         ((u32)(15 + x) >> 31) | ((u32)(15 - x) >> 30 & 2) |
         ((u32)(15 + y) >> 29 & 4) | ((u32)(15 - y) >> 28 & 8);
}
