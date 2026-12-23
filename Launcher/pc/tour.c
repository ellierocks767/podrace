#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "pad-word.h"
#include "tour.h"

static int mode;

BOOL tour_init(void) {
    const char *text = getenv("PODRACE_PC_TOUR");
    mode = text ? atoi(text) : 0;
    return mode == 1 || mode == 2;
}

void tour_step(unsigned frame) {
    if (mode != 1 || frame != 1450)
        return;
    // Turn on autosaves and ask for one.
    *(int *)0x77be74 = 0;
    *(int *)0x2f53ba0 = 1;
    ((int (*)(void))0x4fe2d0)();
}

void tour_door(unsigned frame, int late) {
    // Ask the same outer loop as a story door to load the room, with no save-file edits, intro
    // movie or unlock requirement.
    if (mode != 1 && mode != 2)
        return;
    unsigned chapter1 = (mode == 2 ? 4800 : 1650) + late, chapter2 = mode == 2 ? 12900 : 3750;
    if (frame != chapter1 && frame != chapter2)
        return;
    *(int *)0x772438 = frame == chapter1 ? 2 : 8;
    *(float *)0x7732d0 = 1;
}

BOOL tour_script(unsigned frame, WORD *mask) {
    static FILE *file;
    static unsigned next, value, current;
    if (frame == 1 && getenv("PODRACE_PC_SCRIPT")) {
        file = fopen(getenv("PODRACE_PC_SCRIPT"), "r");
        if (!file)
            return FALSE;
    }
    if (!file)
        return TRUE;
    while (next <= frame) {
        current = value;
        int fields = fscanf(file, "%u %x", &next, &value);
        if (fields == EOF) {
            next = UINT32_MAX;
            break;
        }
        if (fields != 2 || value > 0xffff || !pad_valid((uint16_t)value))
            return FALSE;
    }
    *mask = (WORD)current;
    return TRUE;
}
