// SPDX-License-Identifier: GPL-2.0-or-later
// After room setup, before the game clears fresh. Menu_FullReset sets 93C0
// for a level load and clears it for a restart (including same-level doors).
.section .start,"ax"
  bl hook
  .long 0, 0, 0, 0
.section .finish,"ax"
hook:
  mflr 4
  lwz 5, -0x68e8(13)
  lwz 6, -0x6680(13)
  andc. 5, 5, 6          // fresh & !loading (both 0/1): restore
  lis 6, 0x801d
  addi 6, 6, 0x5334
  li 7, 2
  mtctr 7
player:
  lwzu 7, 4(6)
  cmpwi 1, 7, 0
  beq 1, 2f
  lwz 7, 0xeec(7)
  beq 1f
  lwz 8, 0(4)
  stw 8, 0x140(7)
  b 2f
1:
  lwz 8, 0x140(7)
  stw 8, 0(4)
2:
  addi 4, 4, 4
  bdnz player
  // True Jedi latch and the HUD's combined total, one adjacent pair.
  lfd 0, -0x4898(13)
  beq 3f
  lfd 0, 0(4)
  stfd 0, -0x4898(13)
3:
  stfd 0, 0(4)
  lwz 3, -0x4a2c(13)
