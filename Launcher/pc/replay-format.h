// SPDX-License-Identifier: GPL-2.0-or-later
// The PC replay file, described in docs/pc-replay-format.md. Nothing here needs Windows or the game.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// The version only rises when the framing changes. New information gets a new tag instead, which an
// older Podrace skips, and a tag never changes its meaning.
enum {
    PODP_VERSION = 4,
    PODP_CHECKED = 4, // From this version on, each chunk ends with a checksum.
    PODP_HEADER_SIZE = 8,
    PODP_CHUNK_HEAD = 5,
    PODP_CHUNK_TAIL = 4,
    PODP_META = 0x01,
    PODP_SAVES = 0x02,
    PODP_FRAMES = 0x03,
    PODP_FOOTER = 0x04,
    PODP_DESYNC = 0x05,
    PODP_STATE = 0x06,
    PODP_ROOM = 0x07,
    PODP_SUMMARY = 0x08,
    PODP_EVENT = 0x09,
    PODP_MODS = 0x0a,      // The launcher writes this one, and only it reads it.
    PODP_ROOMS = 0x0b,     // Per-room splits, New Game start, Continue and Run End.
    PODP_END_SAVES = 0x0c, // SHA-256 of ending save files (JSON), for multi-segment continuity.
    PODP_SWITCHES = 0x0d,  // Free Play's switch left and right, in the FRAMES chunk before it.
    PODP_MAX_CHUNK = 64 << 20,
};

enum {
    ROOM_KIND_SPLIT = 1,
    ROOM_KIND_CHAPTER_END = 2,
    ROOM_KIND_NEW_GAME = 3,
    ROOM_KIND_RUN_END = 4,
    ROOM_KIND_CONTINUE = 5,
    ROOM_FLAG_ANY_PERCENT = 1,
    ROOM_FLAG_MAUL_END = 2,
};

// The words of the game's state that are hashed. A SUMMARY entry holds them after its frame and time.
enum { STATE_WORDS = 18, SUMMARY_BYTES = (2 + STATE_WORDS) * 4 };
enum { WORD_LEVEL, WORD_CUTSCENE, WORD_MENU, WORD_PAUSED, WORD_FIRST_SEED, WORD_NU_SEED, WORD_PLAYERS };
// Of each player. The position is three floats.
enum { PLAYER_FLAGS, PLAYER_ACTION, PLAYER_HEALTH, PLAYER_POSITION, PLAYER_WORDS = 6 };

// A STATE chunk's head, runs and fixes, all u32. Its places are addresses that don't depend on where
// a process put its memory: the executable's own below PLACE_ARENA, then the room's memory from
// there, then collision block N from PLACE_BLOCKS + N * PLACE_BLOCK.
#define PLACE_ARENA 0x20000000u
#define PLACE_BLOCKS 0x80000000u
#define PLACE_BLOCK 0x01000000u
typedef struct {
    uint32_t frame, base;  // The state at the start of `frame`, as changes since the start of `base`.
    uint32_t reason;       // STATE_*
    uint32_t level, hash;  // At `frame`.
    uint32_t flag;         // Update's argument.
    uint32_t arena, arena_size, layout; // Where the room's memory was, and the shape of all of it.
    uint32_t runs, fixes;  // Words of runs {place, count, words...}, then fixes {place, kind, from}.
} StateHead;
enum { STATE_PLAY = 1, STATE_LEAVING, STATE_REPAIR };
enum { STATE_HEAD_WORDS = sizeof(StateHead) / 4, STATE_FIX_WORDS = 3 };

enum { ROOM_RESEEDED = 1, ROOM_SEEDS = 6, ROOM_WORDS = 3 + ROOM_SEEDS };
enum { EVENT_LOAD = 1, EVENT_LOADED, EVENT_WAIT, EVENT_WAITED, EVENT_ROOM_BUILT, EVENT_WORDS = 3 };

static inline void put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline void put_u32(uint8_t *p, uint32_t v) {
    put_u16(p, (uint16_t)v);
    put_u16(p + 2, (uint16_t)(v >> 16));
}

static inline uint16_t get_u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static inline uint32_t get_u32(const uint8_t *p) { return get_u16(p) | (uint32_t)get_u16(p + 2) << 16; }

// CRC-32 as in zip and PNG. `crc` is that of the bytes before, or 0. Chunks continue the checksum of
// the one before, so the last one covers the whole file.
static inline uint32_t podp_crc(uint32_t crc, const void *data, size_t size) {
    static uint32_t table[8][256];
    if (!table[0][1]) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit)
                c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
            if (i != 1)
                table[0][i] = c;
        }
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i == 1 ? 0x77073096u : table[0][i];
            for (unsigned t = 1; t < 8; ++t) {
                uint32_t lo = c & 255u;
                c = c >> 8 ^ (lo == 1 ? 0x77073096u : table[0][lo]);
                table[t][i] = c;
            }
        }
        *(volatile uint32_t *)&table[0][1] = 0x77073096u; // Last, as another thread may be looking.
    }
    const uint8_t *p = data;
    crc = ~crc;
    while (size && ((uintptr_t)p & 7u)) {
        crc = crc >> 8 ^ table[0][(crc ^ *p++) & 255u];
        --size;
    }
    while (size >= 8) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        uint32_t lo = get_u32(p), hi = get_u32(p + 4);
#else
        uint32_t lo, hi;
        memcpy(&lo, p, 4);
        memcpy(&hi, p + 4, 4);
#endif
        uint32_t hi_crc = (table[3][hi & 255u] ^ table[2][(hi >> 8) & 255u]) ^
                          (table[1][(hi >> 16) & 255u] ^ table[0][hi >> 24]);
        crc ^= lo;
        uint32_t lo_crc = (table[7][crc & 255u] ^ table[6][(crc >> 8) & 255u]) ^
                          (table[5][(crc >> 16) & 255u] ^ table[4][crc >> 24]);
        crc = lo_crc ^ hi_crc;
        p += 8;
        size -= 8;
    }
    while (size--)
        crc = crc >> 8 ^ table[0][(crc ^ *p++) & 255u];
    return ~crc;
}

typedef struct {
    const uint8_t *data;
    size_t size, at;
    uint32_t crc;
    unsigned version;
    int cut;     // The file ends in the middle of a chunk, or a chunk is damaged.
    int damaged; // The chunk is all there, but its checksum is wrong.
} PodpReader;

typedef struct {
    uint8_t tag;
    uint32_t size;
    const uint8_t *data;
} PodpChunk;

// 0 for a file that isn't a PC replay this version can read.
static inline int podp_open(PodpReader *r, const uint8_t *data, size_t size) {
    memset(r, 0, sizeof(*r));
    if (size < PODP_HEADER_SIZE || memcmp(data, "PODP", 4))
        return 0;
    r->data = data;
    r->size = size;
    r->at = PODP_HEADER_SIZE;
    r->version = get_u16(data + 4);
    r->crc = podp_crc(0, data, PODP_HEADER_SIZE);
    return r->version && r->version <= PODP_VERSION;
}

// 0 at the end, or where the file stops making sense. What came before is good.
static inline int podp_next(PodpReader *r, PodpChunk *chunk) {
    size_t left = r->size - r->at, tail = r->version >= PODP_CHECKED ? PODP_CHUNK_TAIL : 0;
    if (!left || r->cut)
        return 0;
    const uint8_t *head = r->data + r->at;
    r->cut = 1;
    if (left < PODP_CHUNK_HEAD + tail)
        return 0;
    uint32_t size = get_u32(head + 1);
    if (size > PODP_MAX_CHUNK || size > left - PODP_CHUNK_HEAD - tail)
        return 0;
    if (tail) {
        uint32_t crc = podp_crc(r->crc, head, PODP_CHUNK_HEAD + size);
        if (crc != get_u32(head + PODP_CHUNK_HEAD + size)) {
            r->damaged = 1;
            return 0;
        }
        r->crc = crc;
    }
    r->cut = 0;
    r->at += PODP_CHUNK_HEAD + size + tail;
    *chunk = (PodpChunk){.tag = head[0], .size = size, .data = head + PODP_CHUNK_HEAD};
    return 1;
}

// Whether a STATE chunk's lengths add up. Its places still have to be found in the game.
static inline int podp_state(const PodpChunk *chunk, StateHead *head) {
    if (chunk->tag != PODP_STATE || chunk->size < sizeof(*head) || chunk->size % 4)
        return 0;
    memcpy(head, chunk->data, sizeof(*head));
    uint32_t words = chunk->size / 4 - STATE_HEAD_WORDS;
    if (head->runs > words || head->fixes > words || words - head->runs != head->fixes * STATE_FIX_WORDS ||
        head->base >= head->frame)
        return 0;
    const uint8_t *runs = chunk->data + sizeof(*head);
    for (uint32_t i = 0; i < head->runs;) {
        if (head->runs - i < 3)
            return 0;
        uint32_t count = get_u32(runs + i * 4 + 4);
        i += 2;
        if (!count || count > head->runs - i)
            return 0;
        i += count;
    }
    return 1;
}
