// SPDX-License-Identifier: GPL-2.0-or-later
// One player's input for one frame, as games exchange and record it: 16 bits.
//
// Bits 4 to 8 are the buttons (input.h's actions). A direction from keys or a D-pad is bits 0 to 3
// with 9 to 15 clear, the only form before sticks were analog. Otherwise those eleven bits hold
// 16 + a cell of a 45 by 45 grid, the stick's position in steps from the middle.
#ifndef PODRACE_PAD_WORD_H
#define PODRACE_PAD_WORD_H
#include <stdint.h>

enum { STICK_STEPS = 22, STICK_SPAN = 2 * STICK_STEPS + 1, PAD_BUTTONS = 0x1f0 };

static inline int pad_cell(uint16_t word) {
    return (word >> 9 << 4 | (word & 15)) - 16;
}

static inline int pad_valid(uint16_t word) {
    return !(word >> 9) || pad_cell(word) < STICK_SPAN * STICK_SPAN;
}

// The direction bits for a position, right and down positive.
static inline uint16_t pad_direction(int x, int y) {
    // All the way along an axis or a diagonal is what keys give.
    if (x % STICK_STEPS == 0 && y % STICK_STEPS == 0)
        return (uint16_t)((x < 0) | (x > 0) << 1 | (y < 0) << 2 | (y > 0) << 3);
    int cell = 16 + (x + STICK_STEPS) * STICK_SPAN + y + STICK_STEPS;
    return (uint16_t)(cell >> 4 << 9 | (cell & 15));
}

// Whether the direction is a stick position, and which.
static inline int pad_stick(uint16_t word, int *x, int *y) {
    if (!(word >> 9))
        return 0;
    *x = pad_cell(word) / STICK_SPAN - STICK_STEPS;
    *y = pad_cell(word) % STICK_SPAN - STICK_STEPS;
    return 1;
}
#endif
