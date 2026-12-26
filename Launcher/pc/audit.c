// SPDX-License-Identifier: GPL-2.0-or-later
// Hashes of the level's own object tables, which the main state hash doesn't cover. The partner's
// are compared only to log which part of the game drifted first.
#include "audit.h"
#ifndef JP_DATA
#define JP_DATA(address) ((BYTE *)(address))
#endif

enum { SCENERY, FORCE, AI, CHARACTERS, LIGHTS, TRIGGERS, PICKUPS, COUNTERS };
static const char *const names[AUDIT_GROUPS] = {
    "scenery", "force", "ai", "characters", "lights", "triggers", "pickups", "counters",
};

// JP 1.0's level loader (453f00) carves these from the arena one after another and keeps their
// addresses in the world. Each table runs to the start of the next, the last to the cursor.
enum { WORLD_CURSOR = 0x184 };
static const struct {
    WORD offset;
    BYTE group;
} tables[] = {
    {0x1c4, SCENERY},
    {0x58c, FORCE}, {0x594, FORCE}, {0x598, FORCE}, {0x59c, FORCE}, {0x5cc, FORCE}, {0x5d0, FORCE}, {0x580, FORCE},
    {0x2e8, AI}, {0x570, AI}, {0x574, AI}, {0x578, AI}, // The last are turrets.
    {0x2e0, CHARACTERS},
    {0x760, LIGHTS},
    {0x5d4, TRIGGERS}, {0x230, TRIGGERS}, {0x248, TRIGGERS}, {0x228, TRIGGERS}, {0x758, TRIGGERS},
    {0x714, PICKUPS},
};
// Not the 64 score pop-ups below 0x3293b00: drawing the HUD sets where they fly to (47ee82, 47e1cd),
// which differs between 4:3 and widescreen.
static const struct {
    DWORD start, end;
} counters[] = {
    {0x78b32c, 0x78eda8},   {0x3293b00, 0x3293b08}, {0x329bd38, 0x329be68},
    {0x32b7220, 0x32b7430}, {0x335f15c, 0x3363bb0},
};

static DWORD arena, length;

void audit_arena(void *base, unsigned size) {
    arena = (DWORD)base;
    length = size;
}

BOOL audit_counter(DWORD address) {
    for (unsigned i = 0; i < ARRAYSIZE(counters); ++i)
        if (address >= counters[i].start && address < counters[i].end)
            return TRUE;
    return FALSE;
}

BOOL audit_counter_overlaps(DWORD start, DWORD end) {
    for (unsigned i = 0; i < ARRAYSIZE(counters); ++i)
        if (end > counters[i].start && start < counters[i].end)
            return TRUE;
    return FALSE;
}

const char *audit_name(unsigned frame) { return names[frame % AUDIT_GROUPS]; }

static uint32_t mix(uint32_t hash, DWORD value) {
    hash = (hash ^ value) * 16777619u;
    return hash ^ hash >> 15;
}

// The two arenas can sit at different addresses.
static DWORD relative(DWORD value) { return value - arena < length ? value - arena : value; }

// Every replayed frame hashes again, so keep four hashes going at once: each multiplication
// waits for the one before it.
static uint32_t add(uint32_t hash, const DWORD *data, unsigned size) {
    uint32_t lanes[4] = {hash, ~hash, hash + 1, ~hash + 1};
    unsigned i = 0;
    for (; i + 4 <= size / 4; i += 4)
        for (unsigned lane = 0; lane < 4; ++lane)
            lanes[lane] = mix(lanes[lane], relative(data[i + lane]));
    for (; i < size / 4; ++i)
        lanes[0] = mix(lanes[0], relative(data[i]));
    for (unsigned lane = 1; lane < 4; ++lane)
        lanes[0] = mix(lanes[0], lanes[lane]);
    return lanes[0];
}

// The end of the table at start, or 0 if it isn't one.
static DWORD table_end(const BYTE *world, DWORD start) {
    DWORD end = *(DWORD *)(world + WORLD_CURSOR);
    if (!start || start % 4 || start - arena >= length || end - arena > length || start >= end)
        return 0;
    for (unsigned i = 0; i < ARRAYSIZE(tables); ++i) {
        DWORD next = *(DWORD *)(world + tables[i].offset);
        if (next > start && next < end)
            end = next;
    }
    return end;
}

// 0 outside a level.
uint16_t audit_hash(unsigned frame) {
    unsigned group = frame % AUDIT_GROUPS;
    const BYTE *world = *(BYTE **)JP_DATA(0x7731fc);
    if (!world || !length)
        return 0;
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; group == COUNTERS && i < ARRAYSIZE(counters); ++i)
        hash = add(hash, (DWORD *)JP_DATA(counters[i].start), counters[i].end - counters[i].start);
    for (unsigned i = 0; i < ARRAYSIZE(tables); ++i) {
        DWORD start = *(DWORD *)(world + tables[i].offset);
        DWORD end = tables[i].group == group ? table_end(world, start) : 0;
        if (end)
            hash = add(hash, (DWORD *)start, end - start);
    }
    return hash ^ hash >> 16;
}

// Testing only: changes one bit of the group this frame hashes.
void audit_test_drift(unsigned frame) {
    const BYTE *world = *(BYTE **)JP_DATA(0x7731fc);
    if (frame % AUDIT_GROUPS == COUNTERS)
        ((DWORD *)JP_DATA(counters[0].end))[-1] ^= 1;
    for (unsigned i = 0; world && i < ARRAYSIZE(tables); ++i) {
        DWORD end = tables[i].group == frame % AUDIT_GROUPS
                        ? table_end(world, *(DWORD *)(world + tables[i].offset)) : 0;
        if (end) {
            ((DWORD *)(end & ~3u))[-1] ^= 1;
            return;
        }
    }
}
