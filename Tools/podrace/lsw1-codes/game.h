// SPDX-License-Identifier: GPL-2.0-or-later
// GL5E4F. The hook wrappers run just after (or instead of) a call, with LR
// and volatile registers free. r13 is the game's small data base, 0x8040FA40.
#ifdef __ASSEMBLER__
.macro call address
  lis 12, (\address)@h
  ori 12, 12, (\address)@l
  mtctr 12
  bctrl
.endm

// Text(buf, x, y, 1, size, size, size, flags, grey, grey, grey, 255).
.macro text flags
  fmr 5, 4
  fmr 6, 4
  li 4, \flags
  mr 6, 5
  mr 7, 5
  li 8, 255
  call 0x8007ac80
.endm
#else
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
#define WORD(a) (*(u32*)(a))
#define LEVEL WORD(0x804093AC)
#define REQUEST WORD(0x804093B0)
#define AREA WORD(0x804093C8)
#define RESTART WORD(0x8040913C)
#define FRESH WORD(0x80409158)
#define PLAYER(i) WORD(0x801D5338 + 4 * (i))
#endif
