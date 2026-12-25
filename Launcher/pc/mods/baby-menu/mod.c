// SPDX-License-Identifier: GPL-2.0-or-later
#include "mod.h"

// Every cutscene can be paused.
static int can_pause(void *cutscene) {
    (void)cutscene;
    return 1;
}

// "ベビー メニュー" the way the game's own strings hold it: 8, then the character's two bytes.
static const char label[] = "\x08\xd9\x30\x08\xd3\x30\x08\xfc\x30 "
                            "\x08\xe1\x30\x08\xcb\x30\x08\xe5\x30\x08\xfc\x30";

static const ModChange changes[] = {
    MOD_WRAP(0x41cd00, can_pause, NULL, 0x81, 0x3d, 0xd0, 0x32, 0x77, 0x00, 0xcd, 0xcc, 0xcc, 0xbd),
    MOD_BYTES(0x45ecc4, (0x74, 0x16), (0x90, 0x90)), // Choosing the entry works.
    MOD_BYTES(0x45eda9, (0x74, 0x20), (0x90, 0x90)), // The entry is listed.
    MOD_POINTER(0x45edbe, 0x650254, label),          // What it says, instead of "LEGO Options".
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
