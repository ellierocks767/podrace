// SPDX-License-Identifier: GPL-2.0-or-later
// Hold Y and press Start to load this level again from the last door. The party is as it was at
// that door, and studs and the chapter's records are as they were when the level loaded.
#include "mod.h"

enum { NONE = -1, DINER = 123, SLOTS = 8 };
#define LEVEL MOD_VALUE(int, 0x804093ac)
#define TARGET MOD_VALUE(int, 0x804093b0)
#define RESTART MOD_VALUE(int, 0x8040913c)
#define AREA MOD_VALUE(int, 0x804093c8)

typedef struct {
    uint8_t characters[SLOTS], weapons[SLOTS], poses[SLOTS], hearts[SLOTS];
} Party;

typedef struct {
    // A door's camera shot: a named spline for the load to look up, or its two ends.
    char spline[32];
    float ends[6], time, blend, length;
    int index, shot, hold;
} Door;

typedef struct {
    // Inputs to fn_800CB8F0, before the game builds the party and consumes the spline name.
    int mode, studs[SLOTS];
    Party party;
    Door door;
} Entry;

typedef struct {
    // After a new chapter's reset, before the room starts.
    uint8_t records[18][0x1d8], scenes[0x60], story[0x100], progress[8];
    int minikits, jedi, total, lap, section, script, scene, race;
} Chapter;

typedef struct {
    unsigned buttons[2];
    int level, retrying, ready, inner;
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

static void party(Party *p, int restore) {
    keep(p->characters, 0x8040b024, SLOTS, restore);
    keep(p->weapons, 0x8040b034, SLOTS, restore);
    keep(p->poses, 0x8040b03c, SLOTS, restore);
    keep(p->hearts, 0x8040afbc, SLOTS, restore);
}

static void door(Door *d, int restore) {
    keep(d->spline, 0x801dc9a4, sizeof(d->spline), restore);
    keep(d->ends, 0x803e83fc, sizeof(d->ends), restore);
    keep(&d->time, 0x8040b080, 4, restore);
    keep(&d->blend, 0x8040b084, 4, restore);
    keep(&d->length, 0x8040b090, 4, restore);
    keep(&d->index, 0x804093dc, 4, restore);
    keep(&d->shot, 0x80409094, 4, restore);
    keep(&d->hold, 0x80409098, 4, restore);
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

// Give the game the party tables it had the first time. Leave the human players (0x8040b02c) as
// the game just saved them, so nobody who joined or left since is put back.
static void loaded(void *level) {
    state->level = LEVEL;
    state->ready = 0;
    state->inner = 0;
    if (playable()) {
        Entry *e = &state->entry;
        int restore = state->retrying;
        keep(&e->mode, 0x80409014, 4, restore);
        keep(e->studs, 0x803e04d0, sizeof(e->studs), restore);
        party(&e->party, restore);
        door(&e->door, restore);
        if (!restore) {
            // Mode 1 carries the party over, but its studs, hearts and weapons only within a chapter.
            // Mode 2 starts afresh. Mode 0 does too, but would take the pad from Player 2.
            int same = AREA == MOD_VALUE(int, 0x8040af98);
            for (int i = 0; i < SLOTS; ++i)
                if (e->mode != 1 || !same || e->party.characters[i] == 0xff)
                    e->studs[i] = 0;
            if (e->mode != 1)
                e->mode = 2;
        }
    }
    MOD_GAME(void, 0x800cb8f0, (void *))(level);
}

// A door inside the level restarts it without a load. Deaths restart it too, but not from here.
static void inner_door(int restart) {
    MOD_GAME(void, 0x800b9d2c, (int))(restart);
    state->inner = 1;
}

// Note the party as the game does at any other door. It reads its own tables during play, so put
// them back afterwards. Studs stay as noted at the load, or doors could be used to farm them.
static void note_inner_door(void) {
    Entry *e = &state->entry;
    Party live;
    uint8_t players[SLOTS];
    int studs[SLOTS], free_play;
    party(&live, 0);
    keep(players, 0x8040b02c, SLOTS, 0);
    keep(studs, 0x803e04d0, sizeof(studs), 0);
    keep(&free_play, 0x80409018, 4, 0);
    if (MOD_GAME(int, 0x800a45bc, (int))(SLOTS)) {
        party(&e->party, 0);
        e->mode = 1;
    }
    door(&e->door, 0);
    party(&live, 1);
    keep(players, 0x8040b02c, SLOTS, 1);
    keep(studs, 0x803e04d0, sizeof(studs), 1);
    keep(&free_play, 0x80409018, 4, 1);
}

static void starting(void) {
    if (RESTART == NONE) {
        if (playable()) {
            chapter(state->retrying);
            state->ready = 1;
        }
        state->retrying = 0;
    } else if (state->inner && state->ready && state->level == LEVEL) {
        note_inner_door();
    }
    state->inner = 0;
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
    MOD_CALL(0x800c992c, 0x800b9d2c, inner_door),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step};
