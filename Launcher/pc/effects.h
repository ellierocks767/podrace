// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

typedef BOOL (*Redirect)(BYTE *site, DWORD target, void *hook);
BOOL effects_install(Redirect redirect);
// Solo and linked: a fix for the game's own looping sounds.
BOOL effects_fix_sounds(Redirect redirect);
void effects_begin(unsigned frame, BOOL defer);
void effects_commit(unsigned frame);
// hooks.c. Puts the floating point state the simulation runs in back after outside calls.
void pin_fpu(void);
