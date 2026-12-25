// SPDX-License-Identifier: GPL-2.0-or-later
#include "mod.h"
#include <stdio.h>

typedef struct {
    uint32_t steps, seed, pressed[2];
    uint32_t filler[2000]; // More than a page.
} State;
MOD_KEEP(State, state);

// One of the game's random numbers also depends on all the mod has seen, and so does the game then.
MOD_ORIGINAL(int, stock_random, (void));
static int random_number(void) {
    state->seed = state->seed * 69069 + 1;
    return stock_random() ^ (int)(state->seed >> 28);
}

static void start(void) { state->seed = 12345; }

static void step(const ModStep *now) {
    ++state->steps;
    for (int p = 0; p < 2; ++p)
        if (now->pads[p].pressed)
            state->pressed[p] += now->pads[p].pressed;
    state->filler[state->steps % 2000] += now->pads[0].x + 3 * now->pads[1].y;
    state->seed ^= state->pressed[0] * 31 + state->pressed[1] + state->filler[state->steps % 2000];
    if (state->steps % 600 == 0) {
        char line[80];
        snprintf(line, sizeof(line), "test memory: step %u seed %08x", state->steps, state->seed);
        mod_log(line);
    }
}

static const ModChange changes[] = {
    MOD_WRAP(0x4c3a90, random_number, &stock_random, 0xa1, 0x88, 0xb5, 0xc1, 0x02),
};

const Mod mod = {
    .made_for = MOD_INTERFACE,
    MOD_CHANGES(changes),
    MOD_MEMORY(state),
    .start = start,
    .step = step,
};
