// SPDX-License-Identifier: GPL-2.0-or-later
// An example of drawing, and of memory. It only looks at the game, so each player can choose it.
#include "mod.h"
#include <stdio.h>

typedef struct {
    int seen;
    float place[3], speed, fastest;
} State;
MOD_KEEP(State, state);

static void step(const ModStep *now) {
    (void)now;
    const uint8_t *player = MOD_VALUE(const uint8_t *, 0x78b2b4);
    if (!player) { // Between rooms.
        state->seen = 0;
        state->fastest = 0;
        return;
    }
    const float *place = (const float *)(player + 0x68);
    float x = place[0] - state->place[0], z = place[2] - state->place[2];
    state->speed = state->seen ? __builtin_sqrtf(x * x + z * z) * 60 : 0;
    if (state->speed > 60) // Put somewhere else by the game, not walking.
        state->speed = state->fastest = 0;
    if (state->speed > state->fastest)
        state->fastest = state->speed;
    memcpy(state->place, place, sizeof(state->place));
    state->seen = 1;
}

static void draw(void) {
    if (!state->seen)
        return;
    char line[64];
    mod_box(16, 392, 250, 58, MOD_RGB(0, 0, 0), 0.5f);
    snprintf(line, sizeof(line), "%.2f  %.2f  %.2f", state->place[0], state->place[1], state->place[2]);
    mod_text(24, 396, 0.5f, MOD_RGB(255, 255, 255), MOD_ALIGN_LEFT, line);
    snprintf(line, sizeof(line), "%.2f  (%.2f)", state->speed, state->fastest);
    mod_text(24, 422, 0.5f, MOD_RGB(255, 210, 0), MOD_ALIGN_LEFT, line);
}

const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state), .step = step, .draw = draw};
