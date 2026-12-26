// SPDX-License-Identifier: GPL-2.0-or-later
// Hold Y and press Start to load this level again with the state it had on entry.
#include "mod.h"

enum { NONE = -1, DINER = 123, SLOTS = 8 };
#define LEVEL MOD_VALUE(int, 0x804093ac)
#define TARGET MOD_VALUE(int, 0x804093b0)
#define RESTART MOD_VALUE(int, 0x8040913c)
#define AREA MOD_VALUE(int, 0x804093c8)

typedef struct {
    // Inputs to fn_800CB8F0, before the game builds the party and consumes the entry spline.
    int mode, studs[SLOTS], door_index;
    uint8_t characters[SLOTS], players[SLOTS], weapons[SLOTS], poses[SLOTS], hearts[SLOTS];
    char spline[32];
} Entry;

typedef struct {
    // After a new chapter's reset, before the room starts.
    uint8_t records[18][0x1d8], scenes[0x60], story[0x100], progress[8];
    int minikits, jedi, total, lap, section, script, scene, race;
} Chapter;

typedef struct {
    unsigned buttons[2];
    int level, retrying, ready;
    Entry entry;
    Chapter chapter;
} State;
MOD_KEEP(State, state);

static void keep(void *saved, unsigned address, size_t size, int restore) {
    if (restore)
        memcpy((void *)address, saved, size);
    else
        memcpy(saved, (const void *)address, size);
}

static void chapter(int restore) {
    Chapter *c = &state->chapter;
    keep(c->records, 0x803eb190, sizeof(c->records), restore);
    keep(c->scenes, 0x803eacc4, sizeof(c->scenes), restore);
    keep(c->story, 0x803e02a8, sizeof(c->story), restore);
    keep(c->progress, 0x803e03a8 + AREA * 8, sizeof(c->progress), restore);
    keep(&c->minikits, 0x8040b1a4, 4, restore);
    keep(&c->jedi, 0x8040b1a8, 4, restore);
    keep(&c->total, 0x8040b1ac, 4, restore);
    keep(&c->lap, 0x8040b108, 4, restore);
    keep(&c->section, 0x8040b068, 4, restore);
    keep(&c->script, 0x8040b188, 4, restore);
    keep(&c->scene, 0x8040b18c, 4, restore);
    keep(&c->race, 0x804093d0, 4, restore);
}

static int playable(void) {
    static const uint8_t outros[] = {5, 12, 21, 30, 31, 42, 59, 60, 74, 82, 95, 96};
    const uint8_t *info = MOD_VALUE(const uint8_t *, 0x804093a8);
    return (unsigned)LEVEL < DINER && (unsigned)AREA < 21 && info &&
           !(MOD_VALUE(unsigned, info + 4) & 0x5000) && !memchr(outros, LEVEL, sizeof(outros));
}

// The game has already checked the player, menu, fade and scene and found a new Start press.
// Leave the first port's L+R+Z+Start shortcut to Nocuts Noships.
static void pause_or_retry(int player) {
    unsigned held = (unsigned)player < 2 ? state->buttons[player] : 0;
    if ((held & (MOD_TAG | MOD_JUMP | MOD_ATTACK | MOD_SPECIAL)) != MOD_TAG ||
        (MOD_VALUE(uint16_t, 0x802292c0) & 0x1070) == 0x1070 ||
        !state->ready || MOD_VALUE(int, 0x8040afac) || state->level != LEVEL || TARGET != NONE || RESTART != NONE) {
        MOD_GAME(void, 0x8009ec80, (int))(player);
        return;
    }
    state->retrying = 1;
    state->ready = 0;
    TARGET = LEVEL;
    MOD_VALUE(float, 0x80408f00) = 1;
}

// The main loop waits for the stream to finish, records the room and saves the outgoing party.
// Only now ask it to empty the level buffers. Its own unload path clears the ready flag too.
static void leaving(void) {
    MOD_GAME(void, 0x80078e40, (void))();
    if (state->retrying && LEVEL == state->level) {
        MOD_VALUE(int, 0x804090e0) = 1;
        chapter(1);
    } else {
        state->retrying = 0;
    }
}

// Use the same party tables as the first time, including the mode that selects the level's
// default characters on chapter entry. Vehicle levels can have no ordinary player objects.
static void loaded(void *level) {
    state->level = LEVEL;
    state->ready = 0;
    if (playable()) {
        Entry *e = &state->entry;
        int restore = state->retrying;
        keep(&e->mode, 0x80409014, 4, restore);
        keep(e->studs, 0x803e04d0, sizeof(e->studs), restore);
        keep(e->characters, 0x8040b024, SLOTS, restore);
        keep(e->players, 0x8040b02c, SLOTS, restore);
        keep(e->weapons, 0x8040b034, SLOTS, restore);
        keep(e->poses, 0x8040b03c, SLOTS, restore);
        keep(e->hearts, 0x8040afbc, SLOTS, restore);
        keep(e->spline, 0x801dc9a4, sizeof(e->spline), restore);
        keep(&e->door_index, 0x804093dc, 4, restore);
    }
    MOD_GAME(void, 0x800cb8f0, (void *))(level);
}

static void starting(void) {
    if (RESTART == NONE) {
        if (playable()) {
            chapter(state->retrying);
            state->ready = 1;
        }
        state->retrying = 0;
    }
    MOD_GAME(void, 0x8010b5f0, (void))();
}

static void step(const ModStep *now) {
    for (int i = 0; i < 2; ++i)
        state->buttons[i] = now->pads[i].buttons;
}

static const ModChange changes[] = {
    MOD_CALL(0x8009f9fc, 0x8009ec80, pause_or_retry),
    MOD_CALL(0x800a1aa8, 0x80078e40, leaving),
    MOD_CALL(0x800a0e30, 0x800cb8f0, loaded),
    MOD_CALL(0x800a0f48, 0x8010b5f0, starting),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step};
