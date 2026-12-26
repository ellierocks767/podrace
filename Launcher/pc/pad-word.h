// SPDX-License-Identifier: GPL-2.0-or-later
// One player's input for one frame, as games exchange it: 18 bits.
//
// Bits 4 to 8 are the buttons (input.h's actions), and 16 and 17 are Free Play's switch left and
// right, which replays keep apart from the other 16 (PODP_SWITCHES). A direction from keys or a D-pad is bits 0 to 3
// with 9 to 15 clear, the only form before sticks were analog. Otherwise those eleven bits hold
// 16 + a cell of a 45 by 45 grid, the stick's position in steps from the middle.
#ifndef PODRACE_PAD_WORD_H
#define PODRACE_PAD_WORD_H
#include <stdint.h>

enum { STICK_STEPS = 22, STICK_SPAN = 2 * STICK_STEPS + 1, PAD_LEFT = 0x10000, PAD_RIGHT = 0x20000,
       PAD_SWITCHES = PAD_LEFT | PAD_RIGHT, PAD_BUTTONS = 0x1f0 | PAD_SWITCHES };
typedef uint32_t PadWord;

static inline unsigned pad_high(PadWord word) { return word >> 9 & 0x7f; }

static inline int pad_cell(PadWord word) {
    return (int)(pad_high(word) << 4 | (word & 15)) - 16;
}

static inline int pad_valid(PadWord word) {
    return !(word >> 18) && (!pad_high(word) || pad_cell(word) < STICK_SPAN * STICK_SPAN);
}

// The direction bits for a position, right and down positive.
static inline PadWord pad_direction(int x, int y) {
    // All the way along an axis or a diagonal is what keys give.
    if (x % STICK_STEPS == 0 && y % STICK_STEPS == 0)
        return (PadWord)((x < 0) | (x > 0) << 1 | (y < 0) << 2 | (y > 0) << 3);
    int cell = 16 + (x + STICK_STEPS) * STICK_SPAN + y + STICK_STEPS;
    return (PadWord)(cell >> 4 << 9 | (cell & 15));
}

// Whether the direction is a stick position, and which.
static inline int pad_stick(PadWord word, int *x, int *y) {
    if (!pad_high(word))
        return 0;
    *x = pad_cell(word) / STICK_SPAN - STICK_STEPS;
    *y = pad_cell(word) % STICK_SPAN - STICK_STEPS;
    return 1;
}
#endif
