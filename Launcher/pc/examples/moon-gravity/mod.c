// SPDX-License-Identifier: GPL-2.0-or-later
// An example of wrapping one of the game's functions.
#include "mod.h"

MOD_ORIGINAL(void, apply_gravity,
             (char *object, const float *pull, float height, float rate, const float *ground));

static void lighter(char *object, const float *pull, float height, float rate, const float *ground) {
    float *rising = (float *)(object + 0x78), before = *rising;
    apply_gravity(object, pull, height, rate, ground);
    if (object != MOD_VALUE(char *, 0x78b2b4) && object != MOD_VALUE(char *, 0x78b2b8)) return;
    if (*rising < before) *rising = before + (*rising - before) * 0.5f;
}

static const ModChange changes[] = {
    MOD_WRAP(0x471f90, lighter, &apply_gravity, 0x83, 0xec, 0x08, 0x53, 0x56),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
