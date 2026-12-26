// SPDX-License-Identifier: GPL-2.0-or-later
#include "mod.h"

MOD_ORIGINAL(void, apply_gravity,
             (char *object, const float *pull, const float *ground, float height, float rate));

static void lighter(char *object, const float *pull, const float *ground, float height, float rate)
{
    float *rising = (float *)(object + 0x7c);
    float before = *rising;
    apply_gravity(object, pull, ground, height, rate);
    if (object != MOD_VALUE(char *, 0x80409004) && object != MOD_VALUE(char *, 0x80409008))
        return;
    if (*rising < before)
        *rising = before + (*rising - before) * 0.5f;
}

static const ModChange changes[] = {
    MOD_WRAP(0x800e6638, lighter, &apply_gravity, 0x9421ffd0),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
