// SPDX-License-Identifier: GPL-2.0-or-later
// The template: it runs, and does nothing. Delete what you don't need. docs/pc-modding.md explains
// each part, and the other examples show them at work.
#include "mod.h"

// What the mod remembers from one step to the next. Any other variable has to be const.
typedef struct {
    unsigned steps;
} State;
MOD_KEEP(State, state);

// Before each step of the game, with both players' inputs. The same steps have to give the same
// result in both players' games, and when Podrace takes some back and runs them again.
static void step(const ModStep *now) {
    (void)now;
    ++state->steps;
}

const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state), .step = step};
