// SPDX-License-Identifier: GPL-2.0-or-later
// Times the room being played, and shows the time of the one before. docs/practice-tools.md has the rules,
// which the PC mod keeps too.
#include "mod.h"
#include "rooms.h"
#include <stdio.h>

typedef struct {
    int level, target;    // As the step before found them.
    uint32_t scene, playing;
    char door[20];
    int chapter;          // The first level of the chapter being timed, or OUTSIDE.
    uint64_t begun;       // The rooms of this chapter that have begun, a bit for each of `rooms`.
    int laps;
    uint8_t seen;         // Whether the above holds a step.
    uint8_t waiting;      // The room's time starts once nothing is asked for.
    uint8_t again;        // The room was loaded again.
    uint8_t ended;        // The chapter is over: there is no room to time.
    uint8_t has_previous; // There is a room before this one to show.
    unsigned time, previous; // In steps.
} State;
MOD_KEEP(State, state);

enum { OUTSIDE = -1, NONE = -1, TITLE = 0x7c };

#define LEVEL MOD_VALUE(int, 0x804093ac)
#define TARGET MOD_VALUE(int, 0x804093b0)     // The level to load next, or NONE.
#define RESTART MOD_VALUE(int, 0x8040913c)    // The door to start this level again from, or NONE.
#define DOOR ((const char *)0x801dc964)       // The name of the door passed last.
#define PLAYING MOD_VALUE(uint32_t, 0x8040afac) // Whether a scene holds up the game.
#define SCENE MOD_VALUE(uint32_t, 0x8040afb0)   // That scene, or null.
// Whether the game keeps this picture as the still behind the pause menu. Anything the mod drew in it would
// show through what it draws over it.
#define KEPT_AS_STILL MOD_VALUE(int, 0x80407f5c)

typedef struct {
    int first, last;
} Chapter;
static const Chapter chapters[] = {
#define CHAPTER(FIRST, LAST) {FIRST, LAST},
    CHAPTERS(CHAPTER)
#undef CHAPTER
};

static const uint8_t outros[] = {
#define OUTRO(LEVEL) LEVEL,
    OUTROS(OUTRO)
#undef OUTRO
};

typedef struct {
    enum { ENTERED, LEFT, LOADED } how;
    int chapter, level;
    char door[20];
} Room;
static const Room rooms[] = {
#define ENTER(CHAPTER, DOOR_NAME) {ENTERED, CHAPTER, 0, DOOR_NAME},
#define LEAVE(CHAPTER, DOOR_NAME) {LEFT, CHAPTER, 0, DOOR_NAME},
#define LEVEL_LOADED(CHAPTER, NUMBER) {LOADED, CHAPTER, NUMBER, ""},
    ROOMS(ENTER, LEAVE, LEVEL_LOADED)
#undef ENTER
#undef LEAVE
#undef LEVEL_LOADED
};
enum { ROOM_COUNT = sizeof(rooms) / sizeof(*rooms) };
_Static_assert(ROOM_COUNT <= 64, "State.begun has a bit for each room");

typedef struct {
    int chapter;
    char door[20];
} EndScene;
static const EndScene end_scenes[] = {
#define SCENE_AT(CHAPTER, DOOR_NAME) {CHAPTER, DOOR_NAME},
    END_SCENES(SCENE_AT)
#undef SCENE_AT
};

static const Chapter *find_chapter(int level) {
    for (unsigned i = 0; i < sizeof(chapters) / sizeof(*chapters); ++i)
        if (level >= chapters[i].first && level <= chapters[i].last)
            return &chapters[i];
    return NULL;
}

static int chapter_of(int level) {
    const Chapter *chapter = find_chapter(level);
    return chapter ? chapter->first : OUTSIDE;
}

// Whether this is a chapter's outro or status screen.
static int after_chapter(int level) {
    const Chapter *chapter = find_chapter(level);
    if (chapter && level == chapter->last)
        return 1;
    for (unsigned i = 0; i < sizeof(outros); ++i)
        if (outros[i] == level)
            return 1;
    return 0;
}

static void split(void) {
    state->previous = state->time;
    state->has_previous = 1;
    state->time = 0;
    state->waiting = 1;
}

// Whether a room of this chapter begins on this step. One that begins twice over at once counts once.
static int room_begins(int level, int target, int moved) {
    int found = 0;
    for (unsigned i = 0; i < ROOM_COUNT; ++i) {
        const Room *room = &rooms[i];
        int reached = room->how == LOADED ? level == room->level && state->level != level
                                          : moved && !strcmp(room->how == LEFT ? state->door : DOOR, room->door);
        // The door is named before the next level loads, and it can be in the chapter only by then.
        if (!reached || (chapter_of(level) != room->chapter && chapter_of(target) != room->chapter))
            continue;
        if (!(state->begun >> i & 1))
            found = 1;
        state->begun |= 1ull << i;
    }
    if (moved && chapter_of(level) == LAP_CHAPTER && !strcmp(DOOR, LAP_DOOR) && state->laps < LAPS_TIMED) {
        ++state->laps;
        found = 1;
    }
    return found;
}

// The last hit of a chapter starts a scene with music of its own.
static int end_scene_starts(int level) {
    uint32_t scene = SCENE, playing = PLAYING;
    if (!((scene != state->scene && scene) || (playing && !state->playing)) || !scene)
        return 0;
    const uint8_t *header = MOD_VALUE(const uint8_t *, scene + 8);
    if (!header || MOD_VALUE(int16_t, header + 4) == -1)
        return 0;
    for (unsigned i = 0; i < sizeof(end_scenes) / sizeof(*end_scenes); ++i)
        if (chapter_of(level) == end_scenes[i].chapter && !strcmp(DOOR, end_scenes[i].door))
            return 1;
    return 0;
}

static void follow(int level, int target) {
    int chapter = chapter_of(level);
    if (level == TITLE) {
        memset(state, 0, sizeof(*state));
        state->chapter = OUTSIDE;
        state->ended = 1;
        return;
    }
    if (!state->seen || chapter != state->chapter) { // Into a chapter, or out of one.
        state->chapter = chapter;
        state->begun = 0;
        state->laps = 0;
        state->time = 0;
        state->waiting = 1;
        state->ended = chapter == OUTSIDE || after_chapter(level);
        return;
    }
    if (chapter == OUTSIDE)
        return;
    if (state->again) { // The room again, from its start.
        state->time = 0;
        state->waiting = 1;
        state->ended = 0;
        return;
    }
    if (state->ended)
        return;
    int moved = strcmp(DOOR, state->door) != 0;
    int over = target != state->target && chapter_of(target) == chapter && after_chapter(target);
    if (over || end_scene_starts(level)) {
        split();
        state->ended = 1;
    } else if (room_begins(level, target, moved)) {
        split();
    }
}

static void step(const ModStep *now) {
    (void)now;
    int level = LEVEL, target = TARGET;
    if (!state->ended && state->seen && !state->waiting)
        ++state->time;
    follow(level, target);
    state->again = 0;
    if (target == NONE && RESTART == NONE)
        state->waiting = 0;
    state->level = level;
    state->target = target;
    state->scene = SCENE;
    state->playing = PLAYING;
    strncpy(state->door, DOOR, sizeof(state->door) - 1);
    state->seen = 1;
}

// Menu_FullReset skips this call for doors within a level. A full load of the same level is a retry.
static void loaded(void) {
    if (state->seen && state->level == LEVEL)
        state->again = 1;
    MOD_GAME(void, 0x800a2370, (void))();
}

// In cells as wide as the widest digit, so the digits stay put as they count.
static void show(unsigned steps, float y, float size, uint32_t colour) {
    char text[24];
    unsigned ms = steps % 60 * 1000 / 60;
    snprintf(text, sizeof(text), "%u:%02u.%03u", steps / 3600, steps / 60 % 60, ms);
    float cell = 0, x = 592;
    for (char digit[2] = "0"; digit[0] <= '9'; ++digit[0]) {
        float width = mod_text_width(size, digit);
        cell = width > cell ? width : cell;
    }
    for (int i = (int)strlen(text) - 1; i >= 0; --i) {
        char letter[2] = {text[i]};
        float width = letter[0] >= '0' && letter[0] <= '9' ? cell : mod_text_width(size, letter);
        x -= width;
        mod_text(x + width / 2, y, size, colour, MOD_ALIGN_CENTRE, letter);
    }
}

static void draw(void) {
    if (KEPT_AS_STILL)
        return;
    if (state->has_previous)
        show(state->previous, 295, 0.4f, MOD_FADE(MOD_RGB(255, 255, 255), 0.7f));
    if (state->seen && !state->ended)
        show(state->time, 315, 0.6f, MOD_RGB(255, 210, 0));
}

static const ModChange changes[] = {MOD_CALL(0x800a0f04, 0x800a2370, loaded)};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step, .draw = draw};
