// SPDX-License-Identifier: GPL-2.0-or-later
#include "game.h"

.section .start,"ax"
  bl hook
  .float -0.90, -0.99, 0.060, 0.095, 1.0, 0.445
  .asciz "L","R","D","U","A","B","X","Y","S"
  .balign 4
.section .finish,"ax"
hook:
  // The HUD epilogue immediately restores r26..31 and f29..31.
  mflr 31
  lfs 31, 4(31)
  li 30, 0
row:
  mr 3, 30
  bl buttons
  cmpwi 3, -1
  beq restore
  mr 29, 3
  lfs 30, 0(31)
  addi 28, 31, 24
  addi 27, 31, 42
key:
  andi. 5, 29, 1
  mulli 5, 5, 160
  addi 5, 5, 95
  mr 3, 28
  fmr 1, 30
  fmr 2, 31
  lfs 3, 16(31)
  lfs 4, 20(31)
  text 4
  lfs 0, 8(31)
  fadds 30, 30, 0
  srwi 29, 29, 1
  addi 28, 28, 2
  cmpw 28, 27
  bne key
  lfs 0, 12(31)
  fadds 31, 31, 0
  cmpwi 30, 0
  li 30, 1
  beq row
restore:
  lwz 0, 0xcc(1)
