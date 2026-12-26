#pragma once
#include <windows.h>
#include "pad-word.h"

// Test only: what the automated tests do to the game, the same in co-op, a solo recording and its
// playback. PODRACE_PC_TOUR picks the short tour (1), the long soak (2) or
// every room in PODRACE_PC_ROOMS (3).

BOOL tour_init(void);
// As a step begins, before its pads.
void tour_step(unsigned frame);
// Whether a story door opens as this step ends: `late` steps later than usual for the first one.
void tour_door(unsigned frame, int late);
// The pad PODRACE_PC_SCRIPT holds on this step, or `mask` without a script. FALSE if it can't be read.
BOOL tour_script(unsigned frame, PadWord *mask);
