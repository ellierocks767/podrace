# Nocuts Noships 3.8: coolestto's Nocuts Noships rebuilt around the game's own cutscene skip.
#
# Four parts, all in the one Gecko code:
#
# 1. A C2 hook in the cutscene update (`.Lskip`). Retail LEGO Star Wars carries a working
#    "skip cutscene" path in fn_8011D78C (cut.c) that is never reachable: its gate
#    (fn_8011EAA8) always answers no. The hook runs that path for every blocking cutscene
#    on its first frame: NuAnimDataFixPtrs (0x8003B118) seeks the scene to its end, applies
#    the final character and camera poses and stops its audio, then lbl_8040B238 eats the
#    press the way a real skip would. The update then sees the scene finished and runs the
#    same end-of-scene path as one watched to the end, so the level carries on from where
#    the scene leaves it: no room reload, no saved positions, no scene playing for a few
#    frames first. This replaces 2.2's per-room reload tricks (8040913C door restarts and
#    the position save/restore), which played each scene briefly and could leave rooms in
#    a different state from the one the scene ends in.
#
#    The end-of-scene path also applies the scene's own end actions and goto_level, and
#    sets the instance's finished bit (+0x88 & 0x80000) that the level scripts'
#    CutSceneFinished checks. So a level's end scene leads to its status or next level by
#    itself, and a mid-level scene such as Kashyyyk_A's Order 66 lets the Story script go
#    on (PlacePlayers, then PostOrder66) as if it had been watched. 3.2 drops the 2.2
#    rules that did this by hand: the n0c/n32/a46/a67/n6e/n7a level redirects and the
#    Kashyyyk_A fake Free Play flag (a64b/a64c with its camera-position guard).
#
#    Dooku_C (area 0x51) is left out on purpose: 2.2 skips its entry scene with a room
#    reload, which leaves Dooku without his fight phases (he dies after ten hits), and runs
#    want that over the RNG-dependent fight. Rules a51 and f8 below keep that reload.
#
# 2. A C0 routine every frame for everything that is not a cut-system cutscene: the
#    opening crawl and intro levels (Table 1), outro levels to status (Table 2), the
#    vehicle levels (auto-complete with their studs), level redirects, Dooku_C's reload,
#    the Jedi_B seed, and the debug "Loading" text in the streaming rooms.
#
# 3. A second C2 hook in the level switch (`.Lstatus`, built with HOOK2): in Story, a level
#    end that would load a status screen (every one but Bonus_Status), or the outro level
#    before one, gets the screen's progress and rewards there and then, and goes on to the
#    next chapter's first room, or the Diner after an episode's last chapter (Maul, Dooku,
#    Vader). A vehicle chapter is completed the moment it would load. See the hook for how.
#    Saving moves to the Diner: its shop asks on the way out when progress is unsaved.
#
# 4. Plain writes (04) to the status screen code, for less time between levels. Since 3.5
#    they matter for the screens Story still shows: Bonus_Status and every Free Play one,
#    and a Story screen the hook passes on (fewer than two players).
#
#    An episode's last chapter (Maul, Dooku, Vader) goes straight to the Diner, from its
#    status screen or from the hook, instead of loading the ending levels (Episode1Ending_A,
#    Ep2_Ending1/2, Ep3_Ending_*) only for their scenes to lead there.
#    Those levels have no scripts or level code, and their scenes only end with
#    goto_level "map", so nothing is lost. This replaces 2.2's Episode1Ending_A redirect
#    (a33) and Table 2's two ending entries, which loaded an ending level first.
#    040DF180 3800007B, 040DF184 900D9970: in the status exit (fn_800DF0D0), the branch
#       for an ending chapter sets lbl_80408F2C (the ending fade) after storing the
#       chapter's first level as the target; it now stores 0x7B (the Diner) over it.
#       The exit runs every frame once its timer ends, so a C0 rule changing the target
#       afterwards could lose to it; patching the exit cannot.
#    040DF120 4BFFFFF4: Bonus_Status's first completion branches to the exit's own
#       Diner path (0x800DF114) instead of loading the credits. The credits level has
#       no progress in it: its setup (fn_8010C8C8) only resets level state.
#       This replaces 2.2's credits -> Diner redirect (a7d).
#
#    Every status screen is sped up with the game's own A skip:
#    040DA618 48000050: `b 0x800DA668` in the status update (fn_800DA478), so each
#       frame takes the path a held A takes. Each skippable step (studs, bars, unlocks,
#       true Jedi and minikit counts) then ends on its first frame with its full reward,
#       as a skip by A would. The branch also passes the one check that turns the A skip
#       off: Negotiations' first Story status screen. The Continue Story / Diner menu, the
#       save menu and the Diner fade are not skippable steps and stay as they are,
#       including the menu's half-second guard before it takes a press.
#    040DBBD8 60000000: drops the `stfs` that gives the step after the menu (type 0xB)
#       its 1 s wait, so it ends on the next frame and the save menu opens right away.
#
# Build each part (add -Wa,-defsym,HOOK=1 or -Wa,-defsym,HOOK2=1 to the clang line for the
# hooks):
#   clang --target=powerpc-none-eabi -c nocuts.s -o nocuts.o
#   ld.lld -m elf32ppc --oformat=binary --image-base=0 -Ttext=0 nocuts.o -o nocuts.bin
# The C0 part is `C0000000 <N>` and N big-endian 8-byte records (padded with 0x00000000).
# Each hook is `C2xxxxxx <N>` (C211DE34, then C20A170C) and its words, padded to N records
# with a final 00000000.
#
# Live codehandler.bin registers that MUST be preserved by the C0 part:
#   r1 (SP), r2 (SDA2), r4 (C0 byte length), r6 (ba), r7 (cheatdata),
#   r8 (exec status), r13 (SDA), r15 (codelist ptr), r16 (po),
#   r20 (0xCC000000 / Wii 0xCD000000), r28 (saved MP3 reg).
#
# Scratch registers used (all saved/restored by codehandler.bin):
#   r31 = saved LR
#   r30 = 0x8040A000 (base g: covers 0x80408FDF..0x8040B260)
#   r29 = 0x807D0F94 (base s: state bytes s[0..9])
#   r27 = 0x803E0000 (base e: save/level progress)
#   r26 = 0x80230000 (base pad: 802292C0 at -0x6D40, 802292C6 at -0x6D3A)
#   r25 = 0, r24 = 1
#   r19 = &.Ldata (PIC pointer to inline tables & rule bytecode)
#   r0, r3, r5, r9, r10, r11, r12, r14, r21 = temporaries

# Rule-interpreter slot IDs:
#   0..5:   u32 in r30 offset table
#   6..8:   u8  in r30 offset table
#   9..18:  u8  at r29 + (slot - 9)    (s[0..9])
.set V_AREA,  0   # u32 [0x804093AC] current level
.set V_TGT,   1   # u32 [0x804093B0] level to load next (-1: none)
.set V_PREV,  2   # u32 [0x804093B4] previous level
.set V_NEXT,  3   # u32 [0x804093B8] level the current one leads to
.set V_91F8,  4   # u32 [0x804091F8] 0 in Story, 1 in Free Play
.set V_913C,  5   # u32 [0x8040913C] door to enter by (0: restart the room)
.set V_912F,  6   # u8  [0x8040912F]
.set V_91FB,  7   # u8  [0x804091FB] (no rule uses it since 3.2)
.set V_FLAG,  8   # u8  [0x80408FDF] gDebugStreamingDisplayEnabled ("Loading <level>" text)
.set V_S0,    9   # u8  [0x807D0F94] Dooku_C reload state (5 idle, 4 armed)
.set V_S2,   11   # u8  [0x807D0F96] Jedi_B seed done
.set V_S7,   16   # u8  [0x807D0F9B] Kamino_F reload state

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
.macro SET_M1 slot
  .byte (0xA0 | \slot)
.endm
.macro EXEC id
  .byte (0xC0 | \id)
.endm

.text
.globl _start
_start:
.ifdef HOOK
# ---------------------------------------------------------------------------------------
# C2 at 0x8011DE34, which replaces `lwz r3,4(r30)` just before the cut update asks
# instNuGCutSceneDestroy whether the blocking scene in slot r30 has finished.
.Lskip:
  lwz 3, 4(30)               # replaced: slot->instance
  lwz 0, 0x88(3)
  rlwinm. 0, 0, 0, 12, 12    # 0x80000: already at its end
  bne 1f
  lis 12, 0x8041
  lwz 0, -0x6C54(12)         # u32[0x804093AC] current level
  cmpwi 0, 0x51              # Dooku_C keeps 2.2's reload (see above)
  beq 1f
  lis 12, 0x8003
  ori 12, 12, 0xB118         # NuAnimDataFixPtrs: jump the scene to its end
  mtctr 12
  bctrl
  li 0, 1
  stw 0, -0x4808(13)         # lbl_8040B238: the skip press, kept from gameplay
  li 0, 0
  stw 0, -0x4A8C(13)         # lbl_8040AFB4: a scene with its own music sets this while it
  stw 0, -0x52D0(13)         # waits for the music (lbl_8040A770 too) and only clears it once
                             # the music is ready; ended before then, it would stay set and
                             # block the pause menu until the next level (main.c's pause check)
  lwz 3, 4(30)
1:
.else
.ifdef HOOK2
# ---------------------------------------------------------------------------------------
# C2 at 0x800A170C in the level switch (Menu_FullReset), which replaces
# `lwz r10,lbl_804093B0` (the target) right after fn_800CCAFC; volatile registers are free
# here. In Story, when the target is any status screen but Bonus_Status, or an outro level
# that only leads to one (FailedNeg_Outro, Gungan_Outro2, Rescue_Outro, PodRace_Outro1/2,
# Retake_Outro, Kamino_Outro1/2, Jedi_Outro, Dooku_Outro, Cruiser_Outro1/2), run the screen
# here instead of loading it. The outros, like the ending levels, have no level code (their
# level table entries hold only a scene list), and their scenes are skipped anyway, so
# going past them saves a level load at the end of each of those chapters:
#   fn_800D9BB8 (the status init, which the switch itself calls at 0x800A17AC for a status
#   target) writes the chapter's progress: completion, true Jedi, minikits, the next
#   chapter made available, the episode and superkit checks and the character unlock list.
#   Then the rewards the status update hands out with its steps: type 3 banks the players'
#   level studs, type 4 the 50,000-stud minikit bonus (x53), type 5 unlocks each
#   character in lbl_8040A6CC with fn_800AAE44. The other steps only animate or wait.
#   Then fn_800DF0D0(0), Continue Story: it keeps the party and sets the target to the next
#   chapter's first level (Table 1 then skips its intro), or the Diner if there is none.
#   After an episode's last chapter (Maul, Dooku, Vader) the exit's ending branch is patched
#   to the Diner (040DF180 below), so those bosses go straight to the Diner with their
#   rewards. No status screen means no save prompt: the Diner's shop asks to save on the way
#   out whenever progress differs from the last save (0x800B2A50), as it always has.
# Last, two values are set the way the status screen and ending would have left them:
#   NEXT (u32[0x804093B8]) to -1. It still names the skipped status screen, and a first room
#   that does not set its own (Rescue_A) would have Table 2 load that screen again, so the
#   hook would complete the new chapter as well (3.5 went Invasion -> Retake Theed Palace).
#   For the Diner only, the chapter (u32[0x804093C8]) to -1. The switch keeps it as the
#   previous chapter (lbl_8040AF98), and the Diner (0x800C8FF8) starts you at the door of
#   that chapter's level. The game came from an ending level, whose chapter (6, 12 or 19)
#   has no door there, so it used its default spawn in front of the episode doors; -1, as
#   after loading a save, does the same. Other chapters keep theirs, as after a status screen.
# A vehicle chapter (Podrace, Gunship Cavalry, Battle over Coruscant), which the C0
# completes with its studs when its status screen is the target, is done here too when its
# first level is the target: the hook writes the same completion and studs, then runs that
# chapter's status as above. Before, Story loaded a level of it (PodRace_Outro2, Gunship_B,
# Dogfight_A) only to leave it at once. After Continue Story the hook looks at the new target
# again, so a chapter that leads to a vehicle chapter (Rescue, Jedi) goes straight past it,
# and the Diner's Episode III door goes straight to Cruiser_A.
# The switch then loads that level, and since it is no status level the init does not run
# again. If the init finds fewer than two players it writes nothing and clears x0, and the
# hook leaves the target alone, so the outro or status screen loads as before.
.Lstatus:
  lwz 0, -0x6848(13)         # u32[0x804091F8]: 0 in Story
  cmpwi 0, 0
  bne .Ltarget
  stwu 1, -0x20(1)
  stmw 28, 0x10(1)
.Lagain:
  lwz 3, -0x6690(13)         # u32[0x804093B0] target
  lwz 28, -0x6678(13)        # lbl_804093C8: the chapter (still the old one)
  bl 1f
  # Vehicle chapters' first levels and their chapters: PodRace_Arrival1, Gunship_A, Dogfight_A
  .byte 0x17,3, 0x4C,10, 0x56,13
  # Status screens, then the outros that lead to them
  .byte 0x06,0x0D,0x16,0x20,0x2B,0x32,0x3D,0x47,0x4B,0x4E,0x53,0x57,0x61,0x63,0x68,0x6E,0x73
  .byte 0x05,0x0C,0x15,0x1E,0x1F,0x2A,0x3B,0x3C,0x4A,0x52,0x5F,0x60
  .balign 4
1:
  mflr 12
  addi 9, 12, -2
  li 11, 3
  mtctr 11
2:
  lbzu 11, 2(9)
  cmpw 3, 11
  beq .Lvehicle
  bdnz 2b
  addi 9, 12, 5
  li 11, 29
  mtctr 11
2:
  lbzu 11, 1(9)
  cmpw 3, 11
  beq .Linit
  bdnz 2b
  b .Lstatus_end
.Lvehicle:
  # The C0's vehicle completion (see "vehicle levels complete with studs"), done here: the
  # chapter's record at 0x803E03A8 + 8 * chapter, 70,000 studs (75,000 for Podrace) and
  # the completed-chapter count.
  lbz 28, 1(9)
  lis 9, 0x803E
  slwi 10, 28, 3
  add 10, 10, 9
  lis 11, 0x0101
  ori 11, 11, 0x0101
  lwz 0, 0x3A8(10)
  cmpw 0, 11
  beq .Linit                 # already complete: no studs again
  stw 11, 0x3A8(10)
  li 0, 0x0A
  stb 0, 0x3AC(10)
  li 0, 1
  stb 0, 0x3B0(10)
  lwz 5, 0x049C(9)           # gTotalStudsBalance (r5: addi/addis read r0 as 0)
  addis 5, 5, 1
  addi 5, 5, 0x1170
  cmpwi 3, 0x17
  bne 2f
  addi 5, 5, 0x1388
2:
  stw 5, 0x049C(9)
  li 5, 0
  addi 10, 9, 0x03A2
  li 11, 19
  mtctr 11
2:
  lbzu 11, 8(10)
  cmpwi 11, 1
  bne 3f
  addi 5, 5, 1
3:
  bdnz 2b
  stb 5, 0x029A(9)
.Linit:
  mr 3, 28
  li 4, 0
  lis 12, 0x800D
  ori 12, 12, 0x9BB8         # fn_800D9BB8: status init
  mtctr 12
  bctrl
  lis 31, 0x801E
  addi 31, 31, -0x30A4       # r31 = lbl_801DCF5C, the status state
  lbz 0, 0(31)
  cmpwi 0, 2
  bne .Lstatus_end
  addi 30, 31, 0x2F          # step list at +0x30
.Lstep:
  lbzu 0, 1(30)
  extsb 0, 0
  cmpwi 0, 0x0A              # the menu and after: stop
  beq .Lcontinue
  cmpwi 0, -1
  beq .Lcontinue
  lwz 9, 0x28(31)            # &gTotalStudsBalance
  cmpwi 0, 3
  bne 4f
  lwz 3, 0(9)                # type 3: bank the level studs
  lwz 4, 0x18(31)
  add 3, 3, 4
  lwz 4, 0x1C(31)
  add 3, 3, 4
  stw 3, 0(9)
  li 0, 0
  stw 0, 0x18(31)
  stw 0, 0x1C(31)
  b .Lstep
4:
  cmpwi 0, 4
  bne 5f
  lbz 0, 0x53(31)            # type 4: minikit bonus when all were found
  cmpwi 0, 0
  beq .Lstep
  lwz 3, 0(9)
  addis 3, 3, 1
  subi 3, 3, 0x3CB0          # += 50000
  stw 3, 0(9)
  b .Lstep
5:
  cmpwi 0, 5
  bne .Lstep
  li 29, 0                   # type 5: unlock the characters in lbl_8040A6CC
6:
  addi 9, 13, -0x5374        # 0x8040A6CC
  lbzx 3, 9, 29
  cmpwi 3, 0xFF
  beq .Lstep
  cmpwi 29, 8
  bge .Lstep
  lis 12, 0x800A
  ori 12, 12, 0xAE44         # fn_800AAE44
  mtctr 12
  bctrl
  addi 29, 29, 1
  b 6b
.Lcontinue:
  li 3, 0
  lis 12, 0x800D
  ori 12, 12, 0xF0D0         # fn_800DF0D0(0): Continue Story
  mtctr 12
  bctrl
  li 0, -1
  stw 0, -0x6688(13)         # u32[0x804093B8] NEXT = -1
  lwz 3, -0x6690(13)
  cmpwi 3, 0x7B              # going to the Diner?
  bne .Lagain                # no: a vehicle chapter next is completed in turn
  stw 0, -0x6678(13)         # u32[0x804093C8] chapter = -1, as after loading a save
.Lstatus_end:
  lmw 28, 0x10(1)
  addi 1, 1, 0x20
.Ltarget:
  lwz 10, -0x6690(13)        # replaced: the target
.else
# ---------------------------------------------------------------------------------------
  mflr 31

  lis 30, 0x8041
  addi 30, 30, -0x6000       # r30 = 0x8040A000
  lis 29, 0x807D
  ori 29, 29, 0x0F94         # r29 = 0x807D0F94
  lis 27, 0x803E             # r27 = 0x803E0000
  lis 26, 0x8023             # r26 = 0x80230000
  li 25, 0
  li 24, 1

  stb 25, -0x0EE5(30)        # u8[0x8040911B] = 0

  bl .Lcode
.Ldata:
  # +0: Table 1 (14 pairs of dst, src): levels whose load is redirected, skipping the
  # opening crawl and the intro levels (00 FailedNeg_Intro1 -> 02 Negotiations_A, ...).
  # 07 Gungan_Intro2 -> 08 Gungan_A and 0E Rescue_Intro1 -> 11 Rescue_A are the same
  # levels the game's own Free Play start picks: it sets the target to fn_800CC830 of the
  # chapter's first level (0x800E03E0), which returns the chapter's first level without
  # the cutscene flag (0x1000). 3.3 and earlier loaded Gungan_Intro2 and Rescue_Intro4
  # first and redirected from there (rules a07a/a07b/a10), a left-over from 2.2's
  # Gungan_A position fix; each cost a level load.
  .byte 0x02,0x00, 0x08,0x07, 0x11,0x0E, 0x24,0x21
  .byte 0x2D,0x2C, 0x36,0x34, 0x41,0x3E, 0x49,0x48
  .byte 0x50,0x4F, 0x6B,0x69, 0x70,0x6F, 0x78,0x77
  .byte 0x1F,0x17, 0x4D,0x4C
  # +28: Table 2 (11 levels): in Story, a level that leads to one of these loads it at once.
.Lt2_data:
  .byte 0x06,0x0D,0x16,0x2B,0x4B,0x61,0x20,0x4E,0x60,0x3C,0x3D
  # +40: Signed offsets from r30 for slots 0..8 (9 halfwords)
  .balign 2
.Lslots:
  .short -0x0C54, -0x0C50, -0x0C4C, -0x0C48, -0x0E08, -0x0EC4
  .short -0x0ED1, -0x0E05, -0x1021

  # +58: Rule bytecode
.Lrules:
  # Debug "Loading <level>" text in the rooms that stream the next one.
  RULE f0;   SET V_FLAG, 0; ENDR f0
  RULE f1;   IF_EQ V_AREA, 0x04; SET V_FLAG, 1; ENDR f1
  RULE f2;   IF_EQ V_AREA, 0x0A; SET V_FLAG, 1; ENDR f2
  RULE f3;   IF_EQ V_AREA, 0x2F; SET V_FLAG, 1; ENDR f3
  RULE f4;   IF_EQ V_AREA, 0x59; IF_NE V_NEXT, 0x5C; SET V_FLAG, 1; ENDR f4
  RULE f5;   IF_EQ V_PREV, 0x59; IF_NE V_NEXT, 0x58; SET V_FLAG, 1; ENDR f5
  RULE f6;   IF_EQ V_AREA, 0x5C; SET V_FLAG, 1; ENDR f6
  RULE f7;   IF_EQ V_AREA, 0x6C; SET V_FLAG, 1; ENDR f7

  # Kamino_F, entered from Kamino_E in Story: load it once more.
  RULE t3a;  IF_EQ V_TGT, 0x3A; IF_EQ V_91F8, 0; IF_EQ V_S7, 0; SET V_S7, 1; ENDR t3a
  RULE s7b;  IF_EQ V_S7, 1; IF_EQ_M1 V_TGT; SET V_NEXT, 0x3A; SET V_912F, 1; SET V_TGT, 0x3A; SET V_S7, 2; ENDR s7b

  # Jedi_B: fixed RNG seed once per visit to the Diner.
  RULE a49a; IF_EQ V_AREA, 0x49; IF_EQ V_S2, 0; EXEC 1; SET V_S2, 1; ENDR a49a

  # Dooku_C: restart the room once on entry (Story), which skips its entry scene and
  # leaves Dooku without fight phases.
  RULE a51a; IF_EQ V_AREA, 0x51; IF_EQ V_S0, 4; SET V_912F, 1; SET V_NEXT, 0x53; SET V_913C, 0; SET V_S0, 5; ENDR a51a
  RULE a51b; IF_EQ V_AREA, 0x51; IF_NE V_PREV, 0xFF; IF_EQ V_S0, 5; IF_EQ V_NEXT, 0x52; SET V_S0, 4; SET V_PREV, 0xFF; ENDR a51b

  # Dooku_C in Free Play: the same restart, armed when the level is picked.
  RULE f8a;  IF_EQ V_91F8, 1; IF_EQ V_S0, 2; SET V_913C, 0; SET V_S0, 5; ENDR f8a
  RULE f8b;  IF_EQ V_91F8, 1; IF_EQ V_S0, 3; SET V_S0, 2; ENDR f8b
  RULE f8c;  IF_EQ V_91F8, 1; IF_EQ V_S0, 4; IF_EQ_M1 V_TGT; SET V_S0, 3; ENDR f8c
  RULE f8d;  IF_EQ V_91F8, 1; IF_EQ V_TGT, 0x51; SET V_S0, 4; ENDR f8d

  # Dooku_Outro -> Dooku_Status
  RULE a52;  IF_EQ V_AREA, 0x52; SET V_TGT, 0x53; ENDR a52

  # The Diner: reset the state bytes.
  RULE a7b;  IF_EQ V_AREA, 0x7B; EXEC 2; ENDR a7b

  .byte 0                    # end of rules
  .balign 4

.Lcode:
  mflr 19                    # r19 = &.Ldata

  # --- Table 1 remap on u8[0x804093AF] (low byte of the current level) ---
  lbz 3, -0x0C51(30)
  addi 9, 19, -1
  li 5, 14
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

  # --- Table 2 when u32[0x804091F8] == 0 (Story) ---
  lwz 3, -0x0E08(30)
  cmpwi 3, 0
  bne .Lt2_end
  lbz 3, -0x0C45(30)         # low byte of the next level
  addi 9, 19, .Lt2_data - .Ldata - 1
  li 5, 11
  mtctr 5
.Lt2:
  lbzu 10, 1(9)
  cmpw 3, 10
  bne 1f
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

  # --- Start+B+A+X (0x1070) -> Map; vehicle levels complete with studs; level recount ---
  lhz 3, -0x6D40(26)
  andi. 3, 3, 0x1070
  cmpwi 3, 0x1070
  bne 1f
  li 3, 0x7C
  stw 3, -0x0C50(30)
1:
  lwz 3, -0x0C50(30)         # target
  lwz 10, -0x0C54(30)        # area
  cmpwi 3, 0x20              # PodRace_Status
  addi 9, 27, 0x03C0
  beq 4f
  cmpwi 3, 0x4E              # Gunship_Status
  addi 9, 27, 0x03F8
  beq 4f
  cmpwi 10, 0x56             # Dogfight_A -> Dogfight_Status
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
  lwz 5, 0x049C(27)          # gTotalStudsBalance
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

  # --- Rule interpreter ---
  addi 21, 19, .Lrules - .Ldata - 1
.Lvm_rule:
  lbzu 14, 1(21)
  cmpwi 14, 0
  beq .Lexit
  add 14, 21, 14
.Lvm_op:
  cmplw 21, 14
  bge .Lvm_rule
  lbzu 12, 1(21)
  rlwinm 11, 12, 27, 29, 31  # kind = op >> 5
  andi. 12, 12, 0x1F         # slot/id
  cmpwi 11, 6
  beq .Lvm_exec
  cmpwi 11, 3
  blt 1f
  li 10, -1
  subi 11, 11, 3
  b 2f
1:
  lbzu 10, 1(21)
2:
  # Resolve slot r12 -> addr r9; r5 = 1 for u32, 0 for u8
  li 5, 0
  subi 9, 12, 9
  cmpwi 12, 9
  bge 3f
  slwi 9, 12, 1
  addi 9, 9, .Lslots - .Ldata
  lhax 9, 19, 9
  add 9, 30, 9
  cmpwi 12, 5
  bgt .Lslot_ok              # 6..8: u8
  li 5, 1                    # 0..5: u32
  b .Lslot_ok
3:
  add 9, 29, 9
.Lslot_ok:
  cmpwi 11, 2
  beq .Lvm_set
  cmpwi 5, 0
  beq 1f
  lwz 3, 0(9)
  b 4f
1:
  lbz 3, 0(9)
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

.Lvm_set:
  cmpwi 5, 0
  beq 1f
  stw 10, 0(9)
  b .Lvm_op
1:
  stb 10, 0(9)
  b .Lvm_op

.Lvm_exec:
  cmpwi 12, 1
  beq .Lx_a49
  # EXEC 2: the Diner: s[0] = 5, s[1..11] = 0
  lis 3, 0x0500
  stw 3, 0(29)
  stw 25, 4(29)
  stw 25, 8(29)
  b .Lvm_op

# EXEC 1: Jedi_B: write 0x0BD22DC6 to 0x80407B48
.Lx_a49:
  lis 3, 0x0BD2
  ori 3, 3, 0x2DC6
  stw 3, -0x24B8(30)
  b .Lvm_op

.Lexit:
  mtlr 31
  blr
.endif
.endif
