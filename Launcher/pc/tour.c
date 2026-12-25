#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "pad-word.h"
#include "tour.h"

// As in pair.py. The opening text comes before the first room, and the last is the diner.
enum { FIRST_ROOM = 3250, LAST_ROOM = 123 };
static int mode, rooms[128], room_count, room_frames = 1500;

BOOL tour_init(void) {
    const char *text = getenv("PODRACE_PC_TOUR");
    mode = text ? atoi(text) : 0;
    if (mode == 3) {
        // The rooms to play one after another, as numbers in the game's own list of them.
        const char *list = getenv("PODRACE_PC_ROOMS");
        for (char *end; list && *list && room_count < 128; list = *end ? end + 1 : end) {
            rooms[room_count] = strtol(list, &end, 10);
            if (end == list || rooms[room_count] < 0 || rooms[room_count] > LAST_ROOM)
                break;
            room_count++;
        }
        const char *frames = getenv("PODRACE_PC_ROOM_FRAMES");
        if (frames && atoi(frames) > 0)
            room_frames = atoi(frames);
    }
    return mode >= 1 && mode <= 3;
}

static void open_door(int room) {
    *(int *)0x772438 = room;
    *(float *)0x7732d0 = 1;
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
    if (mode == 3) {
        unsigned since = frame - FIRST_ROOM, next = since / room_frames;
        if (frame == 1650 && room_count)
            open_door(rooms[0]);
        else if (frame > FIRST_ROOM && since % room_frames == 0 && next < (unsigned)room_count)
            open_door(rooms[next]);
    }
    if (mode != 1 && mode != 2)
        return;
    unsigned chapter1 = (mode == 2 ? 4800 : 1650) + late, chapter2 = mode == 2 ? 12900 : 3750;
    if (frame != chapter1 && frame != chapter2)
        return;
    open_door(frame == chapter1 ? 2 : 8);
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
