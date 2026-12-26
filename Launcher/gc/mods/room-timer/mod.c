// SPDX-License-Identifier: GPL-2.0-or-later
// Times the room being played, and shows the time of the one before. docs/practice-tools.md has the rules,
// which the PC mod keeps too.
#include "mod.h"
#include "rooms.h"
#include <stdio.h>

typedef struct {
    int level;            // As the step before found it.
    uint32_t scene, playing;
    char door[64];        // As long as the game's.
    int chapter;          // The first level of the chapter being timed, or OUTSIDE.
    uint64_t begun;       // The rooms of this chapter that have begun, a bit for each of `rooms`.
    int laps;
    uint8_t seen;         // Whether the above holds a step.
    uint8_t waiting;      // The room's time starts once nothing is asked for.
    uint8_t ended;        // The chapter is over: there is no room to time.
    uint8_t has_previous; // There is a room before this one to show.
    unsigned time, previous; // In steps.
} State;
MOD_KEEP(State, state);

enum { OUTSIDE = -1, NONE = -1, TITLE = 0x7c };

#define LEVEL MOD_VALUE(int, 0x804093ac)
#define TARGET MOD_VALUE(int, 0x804093b0)     // The level to load next, or NONE.
#define RESTART MOD_VALUE(int, 0x8040913c)    // The door to start this level again from, or NONE.
#define WHOLE MOD_VALUE(int, 0x80409158)      // 1 when a restart resets the whole room.
#define RESET_BITS MOD_VALUE(uint32_t, 0x8040915c) // What a restart resets: a lost vehicle or escort sets bits in 0x70.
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

static void copy_door(void) {
    size_t limit = sizeof(state->door) - 1;
    strncpy(state->door, DOOR, limit);
    state->door[limit] = '\0';
}

static int door_changed(void) { return strncmp(DOOR, state->door, sizeof(state->door) - 1) != 0; }

// The pause menu's Restart sets WHOLE without the bits a lost vehicle or escort sets.
static int pause_restart(void) { return RESTART != NONE && WHOLE && !(RESET_BITS & 0x70); }

// Whether a room of this chapter begins on this step. One that begins twice over at once counts once.
static int room_begins(int level, int moved) {
    int found = 0;
    int chapter = chapter_of(level);
    for (unsigned i = 0; i < ROOM_COUNT; ++i) {
        const Room *room = &rooms[i];
        int reached = room->how == LOADED ? level == room->level && state->level != level
                                          : moved && !strcmp(room->how == LEFT ? state->door : DOOR, room->door);
        if (!reached || chapter != room->chapter)
            continue;
        if (!(state->begun >> i & 1))
            found = 1;
        state->begun |= 1ull << i;
    }
    if (moved && chapter == LAP_CHAPTER && !strcmp(DOOR, LAP_DOOR) && state->laps < LAPS_TIMED) {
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
        state->ended = chapter == OUTSIDE || after_chapter(level) ||
                       (chapter_of(target) == chapter && after_chapter(target));
        return;
    }
    if (chapter == OUTSIDE)
        return;
    if (pause_restart()) {
        state->time = 0;
        state->waiting = 1;
        state->ended = 0;
        return;
    }
    if (state->ended)
        return;
    int moved = door_changed();
    int over = after_chapter(level) || (chapter_of(target) == chapter && after_chapter(target));
    if (over || end_scene_starts(level)) {
        split();
        state->ended = 1;
    } else if ((target == NONE || chapter_of(target) == chapter) && room_begins(level, moved)) {
        split();
    }
}

static void step(const ModStep *now) {
    (void)now;
    int level = LEVEL, target = TARGET;
    if (!state->ended && state->seen && !state->waiting)
        ++state->time;
    follow(level, target);
    if (target == NONE && RESTART == NONE)
        state->waiting = 0;
    state->level = level;
    state->scene = SCENE;
    state->playing = PLAYING;
    copy_door();
    state->seen = 1;
}

// The main loop is about to load TARGET or restart at RESTART, before Nocuts Noships rewrites TARGET and
// before the next level clears DOOR, TARGET, RESTART and WHOLE. Same-chapter doors and instant transitions
// reach here without another step() in the room being left.
static void leaving(void) {
    int level = LEVEL, target = TARGET, restart = RESTART;
    int chapter = chapter_of(level);
    if (state->seen && chapter != OUTSIDE && level != TITLE) {
        if (pause_restart() || (restart == NONE && target == level && !after_chapter(level))) {
            state->time = 0;
            state->waiting = 1;
            state->ended = 0;
        } else if (!state->ended) {
            int moved = door_changed();
            int over = (chapter_of(target) == chapter && after_chapter(target)) || end_scene_starts(level);
            if (over) {
                if (!state->waiting)
                    ++state->time;
                split();
                state->ended = 1;
            } else if ((target == NONE || chapter_of(target) == chapter) && room_begins(level, moved)) {
                if (!state->waiting)
                    ++state->time;
                split();
            }
        }
        state->level = level;
        state->scene = SCENE;
        state->playing = PLAYING;
        copy_door();
    }
    MOD_GAME(void, 0x8009e620, (void))();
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
    // Under Player 2's portrait and hearts, and as wide as they are.
    if (state->seen && !state->ended)
        show(state->time, 95, 0.6f, MOD_RGB(255, 210, 0));
    if (state->has_previous)
        show(state->previous, 124, 0.4f, MOD_FADE(MOD_RGB(255, 255, 255), 0.7f));
}

// The hint at the bottom of the screen isn't drawn, but it keeps its state, time and sounds, as the game sees to
// those elsewhere. The other caller writes a line on the save screen, which stays. input-display skips the call
// itself, and two mods can't change the same place, so this one is in the function.
MOD_ORIGINAL(void, draw_hint, (void));
static void no_hint(void) {
    if ((uint32_t)__builtin_return_address(0) != 0x800d85c8)
        draw_hint();
}

static const ModChange changes[] = {
    MOD_CALL(0x800a1618, 0x8009e620, leaving),
    MOD_WRAP(0x800d8b70, no_hint, &draw_hint, 0x9421fb50),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step, .draw = draw};
