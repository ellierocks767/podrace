// SPDX-License-Identifier: GPL-2.0-or-later
// Leaves cutscenes and status screens out of Go To Scene, in the developers' menu.
#include "mod.h"

enum { SCENE = 0x1000, STATUS = 0x4000 }; // In a level's flags. Intros and outros are scenes.
enum { CHAPTERS = 22, LEVELS = 24 };      // One column each, 0 to 0x15, and more than any of them lists.

// The game's chapters and levels, as far as the menu reads them.
typedef struct {
    const int16_t *levels; // Ended by -1.
    uint8_t unused[0x36], count, rest[0x2d];
} Chapter;
_Static_assert(sizeof(Chapter) == 0x68, "a chapter's size");
#define CHAPTER ((Chapter *)0x7728b8)
#define FLAGS(LEVEL) MOD_VALUE(uint32_t, 0x76d0dc + (LEVEL) * 0xa8)

typedef struct {
    const int16_t *levels[CHAPTERS];
    uint8_t counts[CHAPTERS];
    int16_t shown[CHAPTERS][LEVELS];
} Lists;

MOD_ORIGINAL(void, enter, (void *menu));
MOD_ORIGINAL(void, choose, (void *menu));
MOD_ORIGINAL(void, list, (void *menu));

// The menu gets shorter lists for as long as one of its functions runs. The rest of the game, which
// finds a chapter's intro and status screen in the same ones, never sees them.
static void shorten(Lists *lists) {
    for (int i = 0; i < CHAPTERS; i++) {
        Chapter *chapter = &CHAPTER[i];
        int16_t *shown = lists->shown[i];
        lists->levels[i] = chapter->levels;
        lists->counts[i] = chapter->count;
        if (!chapter->levels || chapter->count >= LEVELS)
            continue;
        int count = 0;
        for (int j = 0; j < chapter->count && chapter->levels[j] >= 0; j++)
            if (!(FLAGS(chapter->levels[j]) & (SCENE | STATUS)))
                shown[count++] = chapter->levels[j];
        shown[count] = -1;
        chapter->levels = count ? shown : NULL;
        chapter->count = (uint8_t)count;
    }
}

static void restore(const Lists *lists) {
    for (int i = 0; i < CHAPTERS; i++) {
        CHAPTER[i].levels = lists->levels[i];
        CHAPTER[i].count = lists->counts[i];
    }
}

static void enter_short(void *menu) {
    Lists lists;
    shorten(&lists);
    enter(menu);
    restore(&lists);
}

static void choose_short(void *menu) {
    Lists lists;
    shorten(&lists);
    choose(menu);
    restore(&lists);
}

static void list_short(void *menu) {
    Lists lists;
    shorten(&lists);
    list(menu);
    restore(&lists);
}

static const ModChange changes[] = {
    MOD_WRAP(0x45c960, enter_short, &enter, 0x57, 0x8b, 0x7c, 0x24, 0x08),
    MOD_WRAP(0x45d740, choose_short, &choose, 0x8b, 0x44, 0x24, 0x04, 0x0f, 0xbf, 0x48, 0x0c),
    MOD_WRAP(0x45d800, list_short, &list, 0x83, 0xec, 0x54, 0xd9, 0x05, 0x60, 0x34, 0x77, 0x00),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
