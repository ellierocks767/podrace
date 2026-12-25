// SPDX-License-Identifier: GPL-2.0-or-later
// An example of changing one instruction.
#include "mod.h"

static const ModChange changes[] = {
    // The jump over the game's own invincibility, for when its flag is off.
    MOD_BYTES(0x430226, (0x74, 0x42), (0x90, 0x90)),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
