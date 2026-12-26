// SPDX-License-Identifier: GPL-2.0-or-later
#include "mod.h"

static void draw(void)
{
    mod_text(320, 100, 0.6f, MOD_RGB(255, 255, 255), MOD_ALIGN_CENTRE, "Hello from a mod");
}

const Mod mod = {.made_for = MOD_INTERFACE, .draw = draw};
