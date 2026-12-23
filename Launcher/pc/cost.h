// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

// Where a rollback's time goes, from its restore to the last step it runs again. Costs one
// clock read per part, so it is always on.
enum {
    COST_LOAD,
    COST_WATCH,    // asking the OS which arena pages were written
    COST_WRITTEN,  // keeping those pages
    COST_COMPARED, // finding and keeping the changed globals
    COST_STEP,     // the game's Update
    COST_DRAW,     // the rest of the game's loop, with nothing sent to the GPU
    COST_CHECK,    // the state and audit hashes
    COST_OTHER,
    COST_PARTS
};

void cost_begin(void);
// The time since the last mark went to this part. Does nothing outside a rollback.
void cost_mark(int part);
// Ends the rollback and returns its time in ms. A live one counts towards the report.
double cost_end(unsigned frame, unsigned steps, BOOL live);
void cost_stop(void);
// The parts of the rollback that just ended, for the trace.
int cost_last(char *text, size_t size);
// The mean and slowest live rollback, for the stats line. Any thread may ask.
int cost_report(char *text, size_t size);
