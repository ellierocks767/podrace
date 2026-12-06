# Position-independent PowerPC C0 implementation of coolestto's Nocuts Noships 2.2.
#
# Build:
#   clang --target=powerpc-none-eabi -c nocuts.s -o nocuts.o
#   ld.lld -m elf32ppc --oformat=binary --image-base=0 -Ttext=0 nocuts.o -o nocuts.bin
# Then format nocuts.bin (padded to an 8-byte multiple with 0x00000000) as
#   C0000000 <N>
# followed by N big-endian 64-bit Gecko records.
#
# Live codehandler.bin registers that MUST be preserved:
#   r1 (SP), r2 (SDA2), r4 (C0 byte length), r6 (ba), r7 (cheatdata),
#   r8 (exec status), r13 (SDA), r15 (codelist ptr), r16 (po),
#   r20 (0xCC000000 / Wii 0xCD000000), r28 (saved MP3 reg).
#
# Scratch registers used (all saved/restored by codehandler.bin):
#   r31 = saved LR
#   r30 = 0x8040A000 (base g: covers 0x80408FDF..0x8040B260)
#   r29 = 0x807D0F94 (base s: s[0..9] at +0..+9, state16 at +8, bufs at -0x74/-0x14)
#   r27 = 0x803E0000 (base e: save/level progress & coords)
#   r26 = 0x80230000 (base pad: 802292C0 at -0x6D40, 802292C6 at -0x6D3A)
#   r25 = 0
#   r24 = 1
#   r23 = load (u32[0x8040B260], cached before the rule loop)
#   r22 = -1
#   r19 = &.Ldata (PIC pointer to inline tables & rule bytecode)
#   r0, r3, r5, r9, r10, r11, r12, r14, r17, r18, r21 = temporaries

# Rule-interpreter slot IDs:
#   0..6:   u32 in r30 offset table
#   7:      u16 in r30 offset table
#   8..10:  u8  in r30 offset table
#   11..20: u8  at r29 + (slot - 11)   (s[0..9]; s[8..9] are state16 hi/lo bytes)
#   21:     u16 at r29 + 8             (state16)
.set V_AREA,  0   # u32 [0x804093AC]
.set V_TGT,   1   # u32 [0x804093B0]
.set V_PREV,  2   # u32 [0x804093B4]
.set V_NEXT,  3   # u32 [0x804093B8]
.set V_LOAD,  4   # u32 [0x8040B260]
.set V_91F8,  5   # u32 [0x804091F8]
.set V_913C,  6   # u32 [0x8040913C]
.set V_91FA,  7   # u16 [0x804091FA]
.set V_912F,  8   # u8  [0x8040912F]
.set V_91FB,  9   # u8  [0x804091FB]
.set V_FLAG, 10   # u8  [0x80408FDF]
.set V_S0,   11   # u8  [0x807D0F94]
.set V_S1,   12   # u8  [0x807D0F95]
.set V_S2,   13   # u8  [0x807D0F96]
.set V_S3,   14   # u8  [0x807D0F97]
.set V_S4,   15   # u8  [0x807D0F98]
.set V_S5,   16   # u8  [0x807D0F99]
.set V_S6,   17   # u8  [0x807D0F9A]
.set V_S7,   18   # u8  [0x807D0F9B]
.set V_S8,   19   # u8  [0x807D0F9C]
.set V_S9,   20   # u8  [0x807D0F9D]
.set V_ST16, 21   # u16 [0x807D0F9C]

.macro RULE name
  .byte (.Lre_\name - .Lrs_\name)
.Lrs_\name:
.endm
.macro ENDR name
.Lre_\name:
.endm
.macro IF_EQ slot, val
  .byte (0x00 | \slot), \val
.endm
.macro IF_NE slot, val
  .byte (0x20 | \slot), \val
.endm
.macro SET slot, val
  .byte (0x40 | \slot), \val
.endm
.macro IF_EQ_M1 slot
  .byte (0x60 | \slot)
.endm
.macro IF_NE_M1 slot
  .byte (0x80 | \slot)
.endm
.macro SET_M1 slot
  .byte (0xA0 | \slot)
.endm
.macro EXEC id
  .byte (0xC0 | \id)
.endm
.macro IF_LOAD1
  .byte 0xE0
.endm
.macro IF_LOAD0
  .byte 0xE1
.endm

.text
.globl _start
_start:
  mflr 31

  lis 30, 0x8041
  addi 30, 30, -0x6000       # r30 = 0x8040A000
  lis 29, 0x807D
  ori 29, 29, 0x0F94         # r29 = 0x807D0F94
  lis 27, 0x803E             # r27 = 0x803E0000
  lis 26, 0x8023             # r26 = 0x80230000
  li 25, 0
  li 24, 1
  li 22, -1

  # Original line 11: u8[0x8040911B] = 0
  stb 25, -0x0EE5(30)

  bl .Lcode
.Ldata:
  # +0: Table 1 (26 bytes: 13 pairs of dst, src) for remapping u8[0x804093AF]
  .byte 0x02,0x00, 0x10,0x0E, 0x24,0x21, 0x2D,0x2C
  .byte 0x36,0x34, 0x41,0x3E, 0x49,0x48, 0x50,0x4F
  .byte 0x6B,0x69, 0x70,0x6F, 0x78,0x77, 0x1F,0x17
  .byte 0x4D,0x4C
  # +26: Table 2 (13 bytes; last two map to 0x7B)
  .byte 0x06,0x0D,0x16,0x2B,0x4B,0x61,0x20,0x4E,0x60,0x3C,0x3D,0x55,0x75
  # +39: pad to halfword boundary (+40)
  .byte 0
  # +40: Signed offsets from r30 for slots 0..10 (11 halfwords = 22 bytes)
  .short -0x0C54, -0x0C50, -0x0C4C, -0x0C48, 0x1260, -0x0E08, -0x0EC4
  .short -0x0E06
  .short -0x0ED1, -0x0E05, -0x1021
  # +62: pad to word boundary (+64)
  .short 0
  # +64: Area 0x08 12-byte coords (original lines 110-112)
  .long 0xBFA218EB, 0x3F9C0EDC, 0xC0EC7690

  # +76: Rule bytecode stream (exact original order)
.Lrules:
  # Lines 44-62: Cutscene flag u8[0x80408FDF]
  # (Independent of lines 63-95, which run just before this loop.)
  RULE f0;   SET V_FLAG, 0; ENDR f0
  RULE f1;   IF_EQ V_AREA, 0x04; SET V_FLAG, 1; ENDR f1
  RULE f2;   IF_EQ V_AREA, 0x0A; SET V_FLAG, 1; ENDR f2
  RULE f3;   IF_EQ V_AREA, 0x2F; SET V_FLAG, 1; ENDR f3
  RULE f4;   IF_EQ V_AREA, 0x59; IF_NE V_NEXT, 0x5C; SET V_FLAG, 1; ENDR f4
  RULE f5;   IF_EQ V_PREV, 0x59; IF_NE V_NEXT, 0x58; SET V_FLAG, 1; ENDR f5
  RULE f6;   IF_EQ V_AREA, 0x5C; SET V_FLAG, 1; ENDR f6
  RULE f7;   IF_EQ V_AREA, 0x6C; SET V_FLAG, 1; ENDR f7

  # Lines 96-99: area == 0x02
  RULE a02;  IF_EQ V_AREA, 0x02; IF_LOAD1; SET V_ST16, 1; ENDR a02

  # Lines 100-105: area == 0x07
  RULE a07a; IF_EQ V_AREA, 0x07; IF_EQ_M1 V_NEXT; SET V_NEXT, 0x08; ENDR a07a
  RULE a07b; IF_EQ V_AREA, 0x07; IF_EQ_M1 V_TGT;  SET V_TGT,  0x08; ENDR a07b

  # Lines 106-113: area == 0x08
  RULE a08a; IF_EQ V_AREA, 0x08; IF_LOAD1; SET V_ST16, 1; ENDR a08a
  RULE a08b; IF_EQ V_AREA, 0x08; IF_EQ V_ST16, 1; EXEC 0; ENDR a08b

  # Lines 114-117: next == 0x0C
  RULE n0c;  IF_EQ V_NEXT, 0x0C; IF_LOAD1; SET V_TGT, 0x0C; ENDR n0c

  # Lines 118-119: area == 0x10
  RULE a10;  IF_EQ V_AREA, 0x10; SET V_TGT, 0x11; ENDR a10

  # Lines 120-123: next == 0x32
  RULE n32;  IF_EQ V_NEXT, 0x32; IF_LOAD1; SET V_TGT, 0x32; ENDR n32

  # Lines 124-131: area == 0x33
  RULE a33a; IF_EQ V_AREA, 0x33; IF_EQ_M1 V_TGT; SET V_TGT, 0x7B; ENDR a33a
  RULE a33b; IF_EQ V_AREA, 0x33; EXEC 1; SET_M1 V_TGT; ENDR a33b

  # Lines 132-143: area == 0x36
  RULE a36a; IF_EQ V_AREA, 0x36; IF_EQ V_S6, 0; IF_EQ V_91FA, 0; IF_EQ V_NEXT, 0x38; SET V_NEXT, 0x36; SET V_S6, 1; ENDR a36a
  RULE a36b; IF_EQ V_AREA, 0x36; IF_EQ V_S6, 1; IF_LOAD1; SET V_TGT, 0x36; SET V_S6, 2; ENDR a36b

  # Lines 144-147: area == 0x38
  RULE a38;  IF_EQ V_AREA, 0x38; IF_LOAD1; SET V_ST16, 0xCC; ENDR a38

  # Lines 148-151: area == 0x37
  RULE a37;  IF_EQ V_AREA, 0x37; IF_LOAD1; SET V_ST16, 1; ENDR a37

  # Lines 152-163: target == 0x3A / s[7] == 1
  RULE t3a;  IF_EQ V_TGT, 0x3A; IF_EQ V_91F8, 0; IF_EQ V_S7, 0; SET V_S7, 1; ENDR t3a
  RULE s7b;  IF_EQ V_S7, 1; IF_EQ_M1 V_TGT; SET V_NEXT, 0x3A; SET V_912F, 1; SET V_TGT, 0x3A; SET V_S7, 2; ENDR s7b

  # Lines 164-167: area == 0x39
  RULE a39;  IF_EQ V_AREA, 0x39; IF_LOAD1; SET V_ST16, 1; ENDR a39

  # Lines 168-171: area == 0x46
  RULE a46;  IF_EQ V_AREA, 0x46; IF_LOAD1; SET V_TGT, 0x47; ENDR a46

  # Lines 172-180: area == 0x49
  RULE a49a; IF_EQ V_AREA, 0x49; IF_EQ V_S2, 0; EXEC 2; SET V_S2, 1; ENDR a49a
  RULE a49b; IF_EQ V_AREA, 0x49; IF_NE V_PREV, 0xFF; IF_LOAD1; SET V_913C, 0; SET V_PREV, 0xFF; ENDR a49b

  # Lines 181-193: area == 0x51
  RULE a51a; IF_EQ V_AREA, 0x51; IF_EQ V_S0, 4; SET V_912F, 1; SET V_NEXT, 0x53; SET V_913C, 0; SET V_S0, 5; ENDR a51a
  RULE a51b; IF_EQ V_AREA, 0x51; IF_NE V_PREV, 0xFF; IF_EQ V_S0, 5; IF_EQ V_NEXT, 0x52; SET V_S0, 4; SET V_PREV, 0xFF; ENDR a51b

  # Lines 194-206: u32[0x804091F8] == 1
  RULE f8a;  IF_EQ V_91F8, 1; IF_EQ V_S0, 2; SET V_913C, 0; SET V_S0, 5; ENDR f8a
  RULE f8b;  IF_EQ V_91F8, 1; IF_EQ V_S0, 3; SET V_S0, 2; ENDR f8b
  RULE f8c;  IF_EQ V_91F8, 1; IF_EQ V_S0, 4; IF_EQ_M1 V_TGT; SET V_S0, 3; ENDR f8c
  RULE f8d;  IF_EQ V_91F8, 1; IF_EQ V_TGT, 0x51; SET V_S0, 4; ENDR f8d

  # Lines 207-208: area == 0x52
  RULE a52;  IF_EQ V_AREA, 0x52; SET V_TGT, 0x53; ENDR a52

  # Lines 209-215: area == 0x58
  RULE a58a; IF_EQ V_AREA, 0x58; IF_EQ V_NEXT, 0x58; SET V_TGT, 0x58; ENDR a58a
  RULE a58b; IF_EQ V_AREA, 0x58; IF_NE V_PREV, 0x58; IF_LOAD1; SET V_NEXT, 0x58; ENDR a58b

  # Lines 216-227: prev == 0x59
  RULE p59a; IF_EQ V_PREV, 0x59; IF_LOAD1; IF_EQ V_S3, 2; SET V_ST16, 0xCC; ENDR p59a
  RULE p59b; IF_EQ V_PREV, 0x59; IF_LOAD1; IF_EQ V_S3, 0; SET V_ST16, 1; SET V_S3, 1; ENDR p59b
  RULE p59c; IF_EQ V_PREV, 0x59; IF_LOAD0; IF_EQ V_S3, 1; SET V_S3, 2; ENDR p59c

  # Lines 228-238: prev == 0x5C
  RULE p5ca; IF_EQ V_PREV, 0x5C; IF_EQ V_S0, 5; IF_EQ V_NEXT, 0x5D; IF_NE_M1 V_TGT; SET V_S0, 4; ENDR p5ca
  RULE p5cb; IF_EQ V_PREV, 0x5C; IF_EQ V_S0, 4; IF_EQ_M1 V_TGT; SET V_913C, 0; SET V_S0, 5; ENDR p5cb

  # Lines 239-250: area == 0x62
  RULE a62a; IF_EQ V_AREA, 0x62; IF_LOAD0; SET V_S0, 5; ENDR a62a
  RULE a62b; IF_EQ V_AREA, 0x62; IF_LOAD1; IF_EQ V_S0, 5; IF_EQ V_PREV, 0xFF; SET V_TGT, 0x63; ENDR a62b
  RULE a62c; IF_EQ V_AREA, 0x62; IF_LOAD1; IF_EQ V_S0, 5; IF_NE V_PREV, 0xFF; SET V_913C, 0; SET V_PREV, 0xFF; SET V_S0, 4; ENDR a62c

  # Lines 251-264: area == 0x64
  RULE a64a; IF_EQ V_AREA, 0x64; IF_NE V_PREV, 0xFF; SET V_S8, 0x68; SET V_S9, 0x65; ENDR a64a
  RULE a64b; IF_EQ V_AREA, 0x64; IF_EQ V_S1, 1; SET V_91FB, 0; SET V_S1, 0; ENDR a64b
  RULE a64c; IF_EQ V_AREA, 0x64; IF_EQ V_91F8, 0; EXEC 3; SET V_91FB, 1; SET V_S1, 1; ENDR a64c

  # Lines 265-270: area == 0x67
  RULE a67;  IF_EQ V_AREA, 0x67; IF_EQ V_NEXT, 0x68; IF_LOAD1; SET V_TGT, 0x68; SET V_PREV, 0x67; ENDR a67

  # Lines 271-274: next == 0x6E
  RULE n6e;  IF_EQ V_NEXT, 0x6E; IF_LOAD1; SET V_TGT, 0x6E; ENDR n6e

  # Lines 275-288: area == 0x71
  RULE a71a; IF_EQ V_AREA, 0x71; IF_LOAD1; IF_EQ V_S4, 0; SET V_NEXT, 0x73; SET V_913C, 0; SET V_S4, 1; ENDR a71a
  RULE a71b; IF_EQ V_AREA, 0x71; IF_LOAD1; IF_EQ V_S4, 2; SET V_TGT, 0x72; ENDR a71b
  RULE a71c; IF_EQ V_AREA, 0x71; IF_LOAD0; IF_EQ V_S4, 1; SET V_NEXT, 0x72; SET V_S4, 2; ENDR a71c

  # Lines 289-296: area == 0x72
  RULE a72a; IF_EQ V_AREA, 0x72; IF_LOAD0; SET V_S5, 1; ENDR a72a
  RULE a72b; IF_EQ V_AREA, 0x72; IF_EQ V_S5, 1; IF_LOAD1; SET V_TGT, 0x73; SET V_PREV, 0x72; ENDR a72b

  # Lines 297-300: next == 0x7A
  RULE n7a;  IF_EQ V_NEXT, 0x7A; IF_LOAD1; SET V_TGT, 0x7A; ENDR n7a

  # Lines 301-304: area == 0x7D
  RULE a7d;  IF_EQ V_AREA, 0x7D; IF_EQ V_PREV, 0x7A; SET V_TGT, 0x7B; ENDR a7d

  # Lines 305-308: area == 0x7B
  RULE a7b;  IF_EQ V_AREA, 0x7B; EXEC 4; ENDR a7b

  .byte 0                    # end of rules
  .balign 4

.Lcode:
  mflr 19                    # r19 = &.Ldata

  # --- Lines 12-25: Table 1 remap on u8[0x804093AF] ---
  lbz 3, -0x0C51(30)
  addi 9, 19, -1
  li 5, 13
  mtctr 5
.Lt1:
  lbzu 10, 1(9)
  lbzu 11, 1(9)
  cmpw 3, 11
  bne 1f
  stb 10, -0x0C51(30)
  b .Lt1_end
1:
  bdnz .Lt1
.Lt1_end:

  # --- Lines 26-43: Table 2 when u32[0x804091F8] == 0 ---
  lwz 3, -0x0E08(30)
  cmpwi 3, 0
  bne .Lt2_end
  lbz 3, -0x0C45(30)
  addi 9, 19, 25
  li 5, 13
  mtctr 5
.Lt2:
  lbzu 10, 1(9)
  cmpw 3, 10
  bne 1f
  mfctr 11
  cmpwi 11, 2
  bgt 2f
  li 3, 0x7B
2:
  stw 3, -0x0C50(30)
  lwz 11, 0x11AC(30)
  cmpwi 11, 0
  bne .Lt2_end
  lis 12, 0x801E
  stb 25, -0x303C(12)        # u8[0x801DCFC4] = 0
  b .Lt2_end
1:
  bdnz .Lt2
.Lt2_end:

  # --- Lines 63-95: Button combo + ship level unlock + level recount ---
  lhz 3, -0x6D40(26)
  andi. 3, 3, 0x1070
  cmpwi 3, 0x1070
  bne 1f
  li 3, 0x7C
  stw 3, -0x0C50(30)
1:
  lwz 3, -0x0C50(30)         # target
  lwz 10, -0x0C54(30)        # area
  cmpwi 3, 0x20
  addi 9, 27, 0x03C0
  beq 4f
  cmpwi 3, 0x4E
  addi 9, 27, 0x03F8
  beq 4f
  cmpwi 10, 0x56
  bne 3f
  li 3, 0x57
  stw 3, -0x0C50(30)
3:
  cmpwi 3, 0x57
  bne 6f
  addi 9, 27, 0x0410
4:
  lwz 5, 0(9)
  lis 11, 0x0101
  ori 11, 11, 0x0101
  cmpw 5, 11
  beq 6f
  stw 11, 0(9)
  li 5, 0x0A
  stb 5, 4(9)
  stb 24, 8(9)
  lwz 5, 0x049C(27)
  addis 5, 5, 1
  addi 5, 5, 0x1170
  cmpwi 3, 0x20
  bne 5f
  addi 5, 5, 0x1388
5:
  stw 5, 0x049C(27)
  b 7f
6:
  cmpwi 10, 0x7B
  bne .Lship_done
7:
  li 3, 0
  addi 9, 27, 0x03A2
  li 5, 19
  mtctr 5
8:
  lbzu 11, 8(9)
  cmpwi 11, 1
  bne 9f
  addi 3, 3, 1
9:
  bdnz 8b
  stb 3, 0x029A(27)
.Lship_done:

  # Cache load in r23 for IF_LOAD1/IF_LOAD0 and epilogue
  lwz 23, 0x1260(30)

  # --- Rule interpreter (lines 44-62 & 96-308) ---
  addi 21, 19, 75            # r21 = &.Lrules - 1
.Lvm_rule:
  lbzu 14, 1(21)
  cmpwi 14, 0
  beq .Lvm_done
  add 14, 21, 14
.Lvm_op:
  cmplw 21, 14
  bge .Lvm_rule
  lbzu 12, 1(21)
  rlwinm 11, 12, 27, 29, 31  # kind = op >> 5 (0..7)
  andi. 12, 12, 0x1F         # slot/id
  cmpwi 11, 6
  beq .Lvm_exec
  bgt .Lvm_load              # kind 7: 0xE0 = load==1, 0xE1 = load==0
  cmpwi 11, 3
  blt 1f
  mr 10, 22                  # -1
  subi 11, 11, 3
  b 2f
1:
  lbzu 10, 1(21)
2:
  # Resolve slot r12 -> addr r9, width r5 (0=u8, 1=u16, 2=u32)
  li 5, 0
  cmpwi 12, 11
  blt .Lslot_g
  subi 9, 12, 11
  cmpwi 12, 21               # V_ST16?
  bne 3f
  li 9, 8
  li 5, 1
3:
  add 9, 29, 9
  b .Lslot_ok
.Lslot_g:
  slwi 9, 12, 1
  addi 9, 9, 40
  lhax 9, 19, 9
  add 9, 30, 9
  cmpwi 12, 7
  bgt .Lslot_ok              # 8..10: u8 (r5 already 0)
  li 5, 1
  beq .Lslot_ok              # 7: u16
  li 5, 2                    # 0..6: u32
.Lslot_ok:
  cmpwi 11, 2
  beq .Lvm_set
  cmpwi 5, 1
  blt 1f
  beq 2f
  lwz 3, 0(9)
  b 4f
1:
  lbz 3, 0(9)
  b 4f
2:
  lhz 3, 0(9)
4:
  cmpw 3, 10
  cmpwi 1, 11, 0
  bne 1, 5f
  beq .Lvm_op
  b .Lvm_skip
5:
  bne .Lvm_op
.Lvm_skip:
  mr 21, 14
  b .Lvm_rule

.Lvm_load:
  xori 3, 12, 1              # id 0 => want load==1; id 1 => want load==0
  cmpw 23, 3
  beq .Lvm_op
  b .Lvm_skip

.Lvm_set:
  cmpwi 5, 1
  blt 1f
  beq 2f
  stw 10, 0(9)
  b .Lvm_op
1:
  stb 10, 0(9)
  b .Lvm_op
2:
  sth 10, 0(9)
  b .Lvm_op

.Lvm_exec:
  cmpwi 12, 0
  beq .Lx_a08
  cmpwi 12, 1
  beq .Lx_a33
  cmpwi 12, 2
  beq .Lx_a49
  cmpwi 12, 3
  beq .Lx_a64_pos
  # id == 4: area == 0x7B clear s[0..11] = {5, 0...}
  lis 3, 0x0500
  stw 3, 0(29)
  stw 25, 4(29)
  stw 25, 8(29)
  b .Lvm_op

# EXEC 0: Area 0x08 12-byte coords
.Lx_a08:
  addi 9, 27, 0x01F4
  addi 10, 19, 64
  li 11, 12
  li 17, 0
  bl .Lcopy
  b .Lvm_op

# EXEC 1: Area 0x33 unlock guard (passes -> rule executes SET_M1 V_TGT)
.Lx_a33:
  lhz 3, 0x0400(27)
  cmpwi 3, 0x0101
  bne .Lvm_skip
  lhz 3, 0x0438(27)
  cmpwi 3, 0x0101
  bne .Lvm_skip
  lhz 3, -0x6D40(26)
  andi. 3, 3, 0x1000
  bne .Lvm_skip
  b .Lvm_op

# EXEC 2: Area 0x49 write 0x0BD22DC6 to 0x80407B48
.Lx_a49:
  lis 3, 0x0BD2
  ori 3, 3, 0x2DC6
  stw 3, -0x24B8(30)
  b .Lvm_op

# EXEC 3: Area 0x64 float/pad guard (passes -> rule sets 804091FB=1, s[1]=1)
.Lx_a64_pos:
  lwz 3, 0x01FC(27)
  lis 5, 0xC040
  cmplw 3, 5
  ble .Lvm_skip
  lis 5, 0xC060
  cmplw 3, 5
  bge .Lvm_skip
  lwz 3, 0x01F8(27)
  lis 5, 0x4080
  cmplw 3, 5
  bge .Lvm_skip
  lhz 3, -0x6D3A(26)
  cmpwi 3, 0
  bne .Lvm_skip
  b .Lvm_op

# --- Lines 309-364: state16 != 0 unified save (dir=0) / restore (dir=1) ---
.Lvm_done:
  lhz 14, 8(29)
  cmpwi 14, 0
  beq .Lexit
  subfic 17, 23, 1           # dir = 1 - load (0=save when load=1, 1=restore when load=0)
  cmplwi 17, 1
  bgt .Lexit
  lbz 3, 0(29)               # s[0]
  subfic 5, 17, 5            # want s[0] == 5 - dir (5 for save, 4 for restore)
  cmpw 3, 5
  bne .Lexit
  addi 5, 17, 4              # new s[0] = 4 + dir (4 for save, 5 for restore)
  stb 5, 0(29)
  cmpwi 17, 0
  bne 1f
  stw 25, -0x0EC4(30)        # save: 8040913C = 0
1:
  cmplwi 14, 0x0100
  ble 2f
  addi 3, 17, 8
  lbzx 3, 29, 3              # s[8 + dir]
  stb 3, -0x0C45(30)         # u8[0x804093BB]
  cmpwi 17, 0
  beq 2f
  li 3, 0xFF
  stw 3, -0x0C4C(30)         # restore: prev = 0xFF
2:
  cmpwi 14, 0x00CC
  bne 3f
  bl .Lxfer
3:
  cmpwi 17, 0
  beq .Lexit
  sth 25, 8(29)              # restore: state16 = 0

.Lexit:
  mtlr 31
  blr

# Helper: save (r17==0) or restore (r17==1) 4 char slots + 0x803E01F4/274
.Lxfer:
  mflr 18
  lis 12, 0x801D
  ori 12, 12, 0x5334
  addi 14, 29, -0x74
  li 5, 4
  lis 3, 0x8000
.Lxfer_loop:
  lwzu 21, 4(12)             # po
  sub 11, 21, 3
  srwi. 11, 11, 25           # 0 iff 0x80000000 <= po < 0x82000000
  bne .Lxfer_cam
  mr 9, 14
  addi 10, 21, 0x6C
  li 11, 12
  bl .Lcopy
  addi 9, 14, 12
  addi 10, 21, 0x1066
  li 11, 4
  bl .Lcopy
  addi 14, 14, 16
  subic. 5, 5, 1
  bne .Lxfer_loop
.Lxfer_cam:
  addi 9, 29, -0x14
  addi 10, 27, 0x01F4
  li 11, 12
  bl .Lcopy
  addi 9, 29, -0x08
  addi 10, 27, 0x0274
  li 11, 8
  bl .Lcopy
  mtlr 18
  blr

# Helper: copy r11 bytes between r9 and r10 (r17==0: r9<-r10; r17==1: r10<-r9).
.Lcopy:
  cmpwi 17, 0
  beq 1f
  mr 0, 9
  mr 9, 10
  mr 10, 0
1:
  mtctr 11
  addi 9, 9, -1
  addi 10, 10, -1
2:
  lbzu 0, 1(10)
  stbu 0, 1(9)
  bdnz 2b
  blr
