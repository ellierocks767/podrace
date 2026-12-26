// SPDX-License-Identifier: GPL-2.0-or-later
#include "game.h"

// The Start path in Menu_ResetAndReturn. Start was pressed on a joined player and the
// game already checked the fade, menu, scene and active player.
.section .finish,"ax"
hook:
  mulli 4, 3, 0x5c
  addis 4, 4, 0x803e
  lwz 4, -0x65a4(4)       // held actions at 803D9A58[seat]+4
  andi. 4, 4, 0xf0
  cmpwi 4, 0x10           // Tag alone of Tag/Jump/Attack/Special
  bne pause
  // Nocuts owns port 1 Start+L+R+Z, even when Y is down too.
  lis 4, 0x8023
  lhz 4, -0x6d40(4)
  andi. 4, 4, 0x1070
  cmpwi 4, 0x1070
  beq pause
  lwz 4, -0x6694(13)
  cmplwi 4, 123
  bge pause
  lwz 4, -0x4a90(13)      // scene even with Cutscene Pausing
  cmpwi 4, 0
  bne pause
  lwz 4, -0x6630(13)
  lwz 5, 0x1a8(4)
  lwz 5, 4(5)
  andi. 5, 5, 0x5000      // status or no-pause (includes outros)
  bne pause

  // Menu_Unknown3_HandleSelection without clearing the door.
  mr 3, 4
  call 0x800c8e38
  lwz 3, -0x4a4c(13)
  call 0x800b9d2c
  li 3, 1
  stw 3, -0x68e8(13)
  lwz 3, -0x68e4(13)
  ori 3, 3, 1
  stw 3, -0x68e4(13)
  b done
pause:
  call 0x8009ec80
done:
