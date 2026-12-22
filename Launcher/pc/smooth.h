// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "effects.h"

// The longest moves and turn, in game units and radians.
typedef struct {
    float moved, turned, camera;
} Smoothed;

BOOL smooth_install(Redirect redirect);
void smooth_before(void);
Smoothed smooth_after(void);
void smooth_step(BOOL test);
