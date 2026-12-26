// SPDX-License-Identifier: GPL-2.0-or-later
#include "game.h"

.section .start,"ax"
  bl hook
.section .finish,"ax"
hook:
  // The HUD has already saved r26..31. Only r26 is live here. Its local
  // buffer at sp+16 is unused until later in this function.
  mflr 31
  mr 3, 31
  bl tick
  li 30, 0
line:
  cmpwi 3, 0
  beq next
  // sprintf(buf, format, minutes, seconds, milliseconds)
  subi 3, 3, 1
  li 4, 60
  divwu 6, 3, 4
  mulli 7, 6, 60
  sub 7, 3, 7
  mulli 7, 7, 1000
  divwu 7, 7, 4
  divwu 5, 6, 4
  mulli 4, 5, 60
  sub 6, 6, 4
  addi 3, 1, 16
  addi 4, 31, 52
  crclr 6
  call 0x801541b4
  add 4, 31, 30
  addi 3, 1, 16
  lfs 1, 28(31)
  lfs 2, 36(4)
  lfs 3, 32(31)
  lfs 4, 44(4)
  li 5, 255
  text 12
next:
  lwz 3, 16(31)
  cmpwi 30, 0
  li 30, 4
  beq line
  lwz 0, -0x4a94(13)  // displaced load of 8040AFAC
