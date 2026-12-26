// SPDX-License-Identifier: GPL-2.0-or-later
#include "mod.h"
#include <stdio.h>

typedef struct {
    unsigned presses[2];
} State;
MOD_KEEP(State, state);

static void step(const ModStep *now)
{
    for (int i = 0; i < 2; ++i)
        if (now->pads[i].pressed & MOD_JUMP)
            ++state->presses[i];
}

static void draw(void)
{
    char line[48];
    snprintf(line, sizeof(line), "A presses   P1 %u   P2 %u", state->presses[0], state->presses[1]);
    float width = mod_text_width(0.5f, line) + 32;
    mod_box(320 - width / 2, 92, width, 38, MOD_RGB(0, 0, 0), 0.65f);
    mod_text(320, 98, 0.5f, MOD_RGB(255, 224, 96), MOD_ALIGN_CENTRE, line);
}

const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state), .step = step, .draw = draw};
