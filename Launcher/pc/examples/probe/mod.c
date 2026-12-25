// SPDX-License-Identifier: GPL-2.0-or-later
// An example for finding out what a mod really does: it writes the game's values to the log.
#include "mod.h"
#include <stdio.h>

static void step(const ModStep *now) {
    const char *player = MOD_VALUE(const char *, 0x78b2b4);
    if (!player) // Between rooms.
        return;
    char line[100];
    snprintf(line, sizeof(line), "probe %u buttons %x height %.3f rising %.3f", now->frame, now->pads[0].buttons,
             *(const float *)(player + 0x6c), *(const float *)(player + 0x78));
    mod_log(line);
}

const Mod mod = {.made_for = MOD_INTERFACE, .step = step};
