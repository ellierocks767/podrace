// SPDX-License-Identifier: GPL-2.0-or-later
// Times the level and the room being played, and shows the time of the room before. A level here is a whole
// chapter to a player, and one of its maps to the game. docs/practice-tools.md has the rules, which the PC mod
// keeps too.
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
    unsigned level_time;     // Of the whole chapter, in steps.
    uint8_t level_waiting;   // As `waiting`, but only as the chapter starts.
    uint8_t level_ended;     // It has stopped, or there is no chapter to time.
    uint8_t level_shown;     // There is a time to show, running or stopped.
    uint8_t first_room;      // No door of the chapter has been passed, and no room has begun since its first.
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

static void next_room(void) {
    split();
    state->first_room = 0;
}

// Only before the chapter's first door does this take the level's time back too.
static void room_again(int level) {
    state->time = 0;
    state->waiting = 1;
    state->ended = 0;
    if (after_chapter(level))
        return;
    state->level_ended = 0;
    if (state->first_room) {
        state->level_time = 0;
        state->level_waiting = 1;
    }
}

static void copy_door(void) {
    size_t limit = sizeof(state->door) - 1;
    strncpy(state->door, DOOR, limit);
    state->door[limit] = '\0';
}

static int door_changed(void) { return strncmp(DOOR, state->door, sizeof(state->door) - 1) != 0; }

// Any door counts, whether or not a room begins there. A load without a door leaves the name empty.
static void note_door(void) {
    if (*DOOR && door_changed())
        state->first_room = 0;
}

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
        state->level_ended = 1;
        return;
    }
    int over = after_chapter(level) || (chapter_of(target) == chapter && after_chapter(target));
    if (!state->seen || chapter != state->chapter) { // Into a chapter, or out of one.
        state->chapter = chapter;
        state->begun = 0;
        state->laps = 0;
        state->time = 0;
        state->waiting = 1;
        state->ended = chapter == OUTSIDE || over;
        if (chapter != OUTSIDE) {
            state->level_time = 0;
            state->level_waiting = 1;
            state->level_shown = !over;
            state->first_room = 1;
        } else if (!state->level_ended) { // Left unfinished.
            state->level_shown = 0;
        }
        state->level_ended = state->ended;
        return;
    }
    if (chapter == OUTSIDE)
        return;
    note_door();
    if (pause_restart()) {
        room_again(level);
        return;
    }
    if (over)
        state->level_ended = 1;
    if (state->ended)
        return;
    int moved = door_changed();
    if (over || end_scene_starts(level)) {
        split();
        state->ended = 1;
    } else if ((target == NONE || chapter_of(target) == chapter) && room_begins(level, moved)) {
        next_room();
    }
}

static void step(const ModStep *now) {
    (void)now;
    int level = LEVEL, target = TARGET;
    if (!state->ended && state->seen && !state->waiting)
        ++state->time;
    if (!state->level_ended && state->seen && !state->level_waiting)
        ++state->level_time;
    follow(level, target);
    if (target == NONE && RESTART == NONE)
        state->waiting = state->level_waiting = 0;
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
        int over = chapter_of(target) == chapter && after_chapter(target);
        note_door();
        if (pause_restart() || (restart == NONE && target == level && !after_chapter(level))) {
            room_again(level);
        } else {
            // The step just played is only counted here where a time stops. Otherwise the next step() does it.
            if (over && !state->level_ended) {
                if (!state->level_waiting)
                    ++state->level_time;
                state->level_ended = 1;
            }
            int moved = door_changed();
            if (state->ended) {
                // No room to time.
            } else if (over || end_scene_starts(level)) {
                if (!state->waiting)
                    ++state->time;
                split();
                state->ended = 1;
            } else if ((target == NONE || chapter_of(target) == chapter) && room_begins(level, moved)) {
                if (!state->waiting)
                    ++state->time;
                next_room();
            }
        }
        state->level = level;
        state->scene = SCENE;
        state->playing = PLAYING;
        copy_door();
    }
    MOD_GAME(void, 0x8009e620, (void))();
}

// The outer edges of the players' portraits and hearts.
enum { LEFT_EDGE = 48, RIGHT_EDGE = 592 };

// In cells as wide as the widest digit, so the digits stay put as they count.
static void show(unsigned steps, int right, float y, float size, uint32_t colour) {
    char text[24];
    unsigned ms = steps % 60 * 1000 / 60;
    snprintf(text, sizeof(text), "%u:%02u.%03u", steps / 3600, steps / 60 % 60, ms);
    float cell = 0, x = right ? RIGHT_EDGE : LEFT_EDGE, widths[sizeof(text)], width = 0;
    for (char digit[2] = "0"; digit[0] <= '9'; ++digit[0]) {
        float wide = mod_text_width(size, digit);
        cell = wide > cell ? wide : cell;
    }
    int length = (int)strlen(text);
    for (int i = 0; i < length; ++i) {
        char letter[2] = {text[i]};
        widths[i] = letter[0] >= '0' && letter[0] <= '9' ? cell : mod_text_width(size, letter);
        width += widths[i];
    }
    if (right)
        x -= width;
    for (int i = 0; i < length; ++i) {
        char letter[2] = {text[i]};
        mod_text(x + widths[i] / 2, y, size, colour, MOD_ALIGN_CENTRE, letter);
        x += widths[i];
    }
}

static void draw(void) {
    if (KEPT_AS_STILL)
        return;
    // The level under Player 1's portrait and hearts, and the rooms under Player 2's.
    uint32_t gold = MOD_RGB(255, 210, 0);
    if (state->level_shown)
        show(state->level_time, 0, 93, 0.5f, gold);
    if (state->seen && !state->ended)
        show(state->time, 1, 93, 0.5f, gold);
    if (state->has_previous)
        show(state->previous, 1, 117, 0.35f, MOD_FADE(MOD_RGB(255, 255, 255), 0.7f));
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
