// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "effects.h"

BOOL smooth_install(Redirect redirect);
void smooth_before(void);
float smooth_after(void);
void smooth_step(BOOL test);
