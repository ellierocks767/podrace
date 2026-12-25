// SPDX-License-Identifier: GPL-2.0-or-later
#include "mod.h"
#include <stdio.h>

typedef struct {
    unsigned steps, presses;
} State;
MOD_KEEP(State, state);

static void step(const ModStep *now) {
    ++state->steps;
    state->presses += now->pads[0].pressed != 0;
}

static void draw(void) {
    char line[64];
    snprintf(line, sizeof(line), "Steps %u, presses %u", state->steps, state->presses);
    mod_box(20, 20, 280, 60, MOD_RGB(0, 0, 160), 0.6f);
    mod_text(20, 20, 0.5f, MOD_RGB(255, 255, 255), MOD_ALIGN_LEFT, line);
    mod_text(20, 50, 0.5f, MOD_RGB(255, 160, 0), MOD_ALIGN_LEFT, "~3Caf\u00e9 \u30e2\u30c3\u30c9");
    mod_box(320, 100, 1, 200, MOD_RGB(255, 0, 0), 1);
    mod_text(320, 100, 1, MOD_RGB(0, 255, 0), MOD_ALIGN_CENTRE, "Centre");
    mod_text(620, 100, 1, MOD_RGB(0, 255, 255), MOD_ALIGN_RIGHT, "Right");
    mod_box(620, 100, 20, 20, MOD_RGB(255, 255, 0), 1);
    for (unsigned i = 0; i < 5; ++i)
        mod_box(i * 128, 400, 128, 80, MOD_RGB(255, 255, 255), i / 4.0f);
}

const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state), .step = step, .draw = draw};
