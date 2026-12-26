// SPDX-License-Identifier: GPL-2.0-or-later
// Hold Tag and press Pause to start the room again, from the door you came in by. For practice: it loads the
// level again, and gives the game back what it kept about the room and the players as they came in.
// docs/practice-tools.md has the rules, which the GameCube code keeps too.
#include "mod.h"

enum { NONE = -1, CHAPTERS = 19, SLOTS = 8, STATUS_SCREEN = 0x4000, ONE_LEVEL = 8 };

// What the game keeps about each chapter as it goes, besides the rooms. It resets these as a chapter starts.
typedef struct {
    uint32_t address, size;
} Kept;
static const Kept kept[] = {
    {0x32956e0, 0x60}, // The scenes that have played.
    {0x3293b14, 4},    // Whether the players are True Jedi.
    {0x3293cd0, 4},    // The minikits found.
    {0x3299994, 4},    // The lap of the podrace,
    {0x3291268, 4},    // and the part of it.
    {0x3295a50, 4},
    {0x3299990, 4},
    {0x799394, 4},
    {0x792c00, 4},
};
enum { KEPT_SIZE = 0x60 + 8 * 4, RECORD_SIZE = 0x1d8 };

// Someone in the party.
typedef struct {
    int studs;
    uint8_t there, character, hearts, armed;
} Member;

typedef struct {
    unsigned buttons[2];
    int level;                   // The level that `record` and `kept` are of, as it loaded.
    uint8_t record[RECORD_SIZE]; // What is gone from the room, open or broken.
    uint8_t kept[KEPT_SIZE];
    uint8_t minikits;            // The chapter's, in the save.
    Member party[SLOTS];         // As the room began, but with the studs from when the level loaded.
    uint8_t fresh;               // The level has loaded and its party isn't noted yet.
    uint8_t noted;               // Whether `party` is noted since the last door.
    uint8_t settled;             // Whether the room has begun: nothing is asked for.
    uint8_t retrying;
} State;
MOD_KEEP(State, state);

#define LEVEL MOD_VALUE(int, 0x772434)
#define TARGET MOD_VALUE(int, 0x772438)      // The level to load next, or NONE.
#define RESTART MOD_VALUE(int, 0x76b028)     // The door to start this level again from, or NONE.
#define FADE MOD_VALUE(float, 0x7732d0)      // 1 is black.

static const uint8_t *level_info(void) {
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x7731fc);
    return level ? *(const uint8_t *const *)(level + 0x1a8) : NULL;
}

static int chapter_now(void) {
    const uint8_t *info = level_info();
    int chapter = info ? *(const int8_t *)(info + 0x44) : NONE;
    return chapter >= 0 && chapter < CHAPTERS ? chapter : NONE;
}

// The level is one to play in a chapter: not the diner, a bonus, a scene or a status screen.
static int in_chapter(void) {
    static const uint8_t outros[] = {5, 12, 21, 30, 31, 42, 59, 60, 74, 82, 95, 96};
    return chapter_now() != NONE && !memchr(outros, LEVEL, sizeof(outros)) &&
           !(*(const uint32_t *)(level_info() + 4) & STATUS_SCREEN);
}

// Notes what the game has kept, or gives it back.
static void keep(int give_back) {
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x7731fc);
    uint8_t *record = level ? *(uint8_t *const *)(level + 0x1b4) : NULL;
    if (record)
        memcpy(give_back ? record : state->record, give_back ? state->record : record, RECORD_SIZE);
    uint8_t *mine = state->kept;
    for (unsigned i = 0; i < sizeof(kept) / sizeof(*kept); ++i) {
        void *game = (void *)kept[i].address;
        memcpy(give_back ? game : mine, give_back ? mine : game, kept[i].size);
        mine += kept[i].size;
    }
    if (chapter_now() != NONE) {
        uint8_t *minikits = (uint8_t *)0x329c234 + 8 * chapter_now();
        *(give_back ? minikits : &state->minikits) = give_back ? state->minikits : *minikits;
    }
}

// After a door inside the level, the studs stay as the level loaded: a retry brings back every stud in it.
static void note_party(void) {
    for (int slot = 0; slot < SLOTS; ++slot) {
        const uint8_t *object = MOD_VALUE(const uint8_t *, 0x78b294 + 4 * slot);
        const uint8_t *more = object ? *(const uint8_t *const *)(object + 0xed8) : NULL;
        Member *member = &state->party[slot];
        member->there = more != NULL;
        if (state->fresh)
            member->studs = more ? *(const int *)(more + 0x140) : 0;
        if (!more)
            continue;
        member->character = object[0x1060];
        member->hearts = object[0x1071];
        member->armed = more[0x7b0];
    }
    state->fresh = 0;
    state->noted = 1;
}

// The game got a new press of Pause and would pause now.
static void pause_or_retry(int player) {
    unsigned held = player == 0 || player == 1 ? state->buttons[player] : 0;
    if ((held & (MOD_TAG | MOD_JUMP | MOD_ATTACK | MOD_SPECIAL)) != MOD_TAG || !state->settled ||
        TARGET != NONE || RESTART != NONE || state->level != LEVEL || !in_chapter()) {
        MOD_GAME(void, 0x456210, (int))(player);
        return;
    }
    // As a door does. The door you came in by stays named, so the level starts there.
    TARGET = LEVEL;
    FADE = 1;
    state->settled = 0;
    state->retrying = 1;
}

// The game leaves a level, and has just noted what is gone from it, open or broken.
static void left(void *level) {
    MOD_GAME(void, 0x4954e0, (void *))(level);
    if (state->retrying)
        keep(1);
}

// The game has noted the party, to bring it to the next level.
static void party_noted(int slots) {
    MOD_GAME(void, 0x4138c0, (int))(slots);
    if (!state->retrying)
        return;
    // Who is a player, at 0x32a03a0, stays: someone may have joined or left since.
    int count = 0;
    memset((void *)0x32a0388, 0xff, SLOTS);
    for (int slot = 0; slot < SLOTS; ++slot) {
        const Member *member = &state->party[slot];
        if (!member->there)
            continue;
        MOD_VALUE(uint8_t, 0x32a0388 + count) = member->character;
        MOD_VALUE(int, 0x32a0360 + 4 * count) = member->studs;
        MOD_VALUE(uint8_t, 0x32a0338 + count) = member->hearts;
        MOD_VALUE(uint8_t, 0x32a0380 + count) = member->armed;
        ++count;
    }
}

// The game is about to load a level. It has room for two, and it may have loaded the next one already, or still hold
// this one as it was some rooms ago. It would use either, so empty both, as it does itself for a new chapter.
static void about_to_load(void) {
    MOD_GAME(void, 0x4fb7b0, (void))();
    if (!state->retrying)
        return;
    MOD_GAME(int, 0x453cf0, (void *, int))((void *)0x3295d60, NONE);
    int chapter = MOD_VALUE(int, 0x7731a8);
    if (chapter == NONE || !(MOD_VALUE(uint8_t, 0x7728ea + 0x68 * chapter) & ONE_LEVEL))
        MOD_GAME(int, 0x453cf0, (void *, int))((void *)0x3297b78, NONE);
    MOD_VALUE(int, 0x799388) = 0;
}

// A level has loaded, and its first start comes next.
static void loaded(void) {
    keep(state->retrying);
    state->level = LEVEL;
    state->settled = 0;
    state->fresh = 1;
    state->noted = 0;
    MOD_GAME(void, 0x4124a0, (void))();
}

// A door inside the level starts it again. That can be over before `step` sees RESTART. Losing the last player can
// start it again too, but not from here, so a retry after that still brings back the party as it came in.
static void inner_door(int door) {
    MOD_GAME(void, 0x425b60, (int))(door);
    state->noted = 0;
    state->settled = 0;
}

static void step(const ModStep *now) {
    for (int player = 0; player < 2; ++player)
        state->buttons[player] = now->pads[player].buttons;
    if (TARGET != NONE || RESTART != NONE) {
        state->settled = 0;
        return;
    }
    if (!state->noted)
        note_party();
    state->settled = 1;
    state->retrying = 0;
}

static const ModChange changes[] = {
    MOD_CALL(0x456fa1, 0x456210, pause_or_retry), MOD_CALL(0x450bdd, 0x4954e0, left),
    MOD_CALL(0x458d43, 0x4138c0, party_noted),    MOD_CALL(0x458d6d, 0x4138c0, party_noted),
    MOD_CALL(0x458d8e, 0x4138c0, party_noted),    MOD_CALL(0x45842a, 0x4124a0, loaded),
    MOD_CALL(0x458f91, 0x4fb7b0, about_to_load),  MOD_CALL(0x45120c, 0x425b60, inner_door),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step};
