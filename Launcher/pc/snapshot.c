// SPDX-License-Identifier: GPL-2.0-or-later
#include "replay.h"
#include "snapshot.h"
#include "audit.h"
#include "cost.h"
#include "link.h"
#include "mods.h"
#include "repair.h"
#include <emmintrin.h>
#include <stdio.h>
#include <stdlib.h>

// JP 1.0 has one writable section (.data, including zero fill). Keep the
// simulation ranges. In particular skip the CRT at 789da0 and 33afce0
// except the seed of rand() (789db0), which one kind of particle uses,
// loader (78afc0), renderer scratch, audio lock (2c1c028), DirectSound
// manager (2e14cf0), physical DirectInput state and file handles. Rewind
// the two logical pads, including button edges, at 2f52340, and the pad
// mapper's latch at 2f52130, which it sets when the menu mode changes and
// clears once the pads are released. Without it, replaying from the frame
// after an unpause opens the pause menu again.
// Also skip what only the renderer uses: its queues of glows (32e6300) and
// of materials and sprites (3311420), which are empty between frames, and
// the sine table (338fc20), which never changes once the game has started.
// The clocks of the game's two systems of timed animations (2ee1a64 and 2f53e08) decide when their
// events fire, and 2f53df4 counts the entries of the table at 33237c0. How the rest of .data was
// sorted into saved and skipped is in docs/pc-determinism.md.
typedef struct {
    BYTE *base;
    unsigned size;
} Range;
#ifndef JP_DATA
#define JP_DATA(address) ((BYTE *)(address))
#endif
#define REGION(start, end) {JP_DATA(start), (end) - (start)}
static const Range image[] = {
    REGION(0x74f000, 0x775aa0),   REGION(0x775aa4, 0x77c000),   REGION(0x789db0, 0x789db4),
    REGION(0x78aff0, 0x7a5380),   REGION(0x2c1b588, 0x2c1c028), REGION(0x2ee1a64, 0x2ee1a68),
    REGION(0x2f52130, 0x2f52134), REGION(0x2f52340, 0x2f52480), REGION(0x2f53ae4, 0x2f53d00),
    REGION(0x2f53df4, 0x2f53df8), REGION(0x2f53e08, 0x2f53e0c), REGION(0x3289a78, 0x32e6300),
    REGION(0x32ed540, 0x3311420), REGION(0x33236a0, 0x3363bb8), REGION(0x3368460, 0x3385d20),
    REGION(0x3387000, 0x338fc20), REGION(0x33afc20, 0x33afce0),
};

enum { PAGE = 4096, SLOTS = 2 * WINDOW + 1 };
typedef struct {
    unsigned frame, count, capacity;
    int flag;
    struct Undo {
        unsigned page;
        BYTE *data;
    } *pages;
} Snapshot;
static Snapshot ring[SLOTS];
static unsigned latest, saves, loads, watch_steps;
static LONGLONG saving, loading, total;
static BYTE *arena, **shadow;
static void **dirty;
static unsigned length;
static BOOL watch_failed, loaded, solo;
static Range terrain[4];

// Undo pages are numbered through the arena first, then through the globals, which are cut into
// blocks of up to a page. Nothing tracks writes to the globals, so a save compares them.
static Range *blocks;
static BYTE *block_before;
static unsigned block_count, block_shadows;
static unsigned *seen, stamp;

static LONGLONG clock_ticks(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// Replace only pclego.c's process-lifetime NuMemAlloc. All of the game's
// suballocators still run normally. The OS tracks writes to this arena only.
void *snapshot_arena(unsigned size, const char *file, int line) {
    typedef void *(*Allocate)(unsigned, const char *, int);
    Allocate original = (Allocate)0x528920;
    if (!link_predicting() && !replay_playing() && !replay_recording_alone()) {
        void *block = original(size, file, line);
        audit_arena(block, size);
        return block;
    }
    // What the mods keep goes at the end, so that all this file does covers it.
    unsigned whole = size + mods_shared_size();
    length = whole;
    // The same address in both games keeps even their pointers equal. Nothing else is up here.
    const DWORD type = MEM_COMMIT | MEM_RESERVE | MEM_WRITE_WATCH;
    arena = VirtualAlloc((void *)0x20000000, whole, type, PAGE_READWRITE);
    if (!arena)
        arena = VirtualAlloc(NULL, whole, type, PAGE_READWRITE);
    BYTE *initial = VirtualAlloc(NULL, whole, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    shadow = malloc(sizeof(*shadow) * (whole / PAGE));
    dirty = malloc(sizeof(void *) * (whole / PAGE));
    if (!arena || !initial || !shadow || !dirty || whole % PAGE) {
        if (arena)
            VirtualFree(arena, 0, MEM_RELEASE);
        if (initial)
            VirtualFree(initial, 0, MEM_RELEASE);
        free(shadow);
        free(dirty);
        if (link_predicting())
            link_fallback();
        void *block = original(size, file, line);
        audit_arena(block, size);
        return block;
    }
    for (unsigned i = 0; i < whole / PAGE; ++i)
        shadow[i] = initial + i * PAGE;
    if (whole > size)
        mods_place(arena + size);
    audit_arena(arena, size);
    return arena;
}

void snapshot_reset(void) { latest = 0; }

static BOOL same(const BYTE *a, const BYTE *b, unsigned size) {
    unsigned i = 0;
    for (; i + 64 <= size; i += 64) {
        __m128i d = _mm_setzero_si128();
        for (unsigned j = 0; j < 64; j += 16)
            d = _mm_or_si128(d, _mm_xor_si128(_mm_loadu_si128((const __m128i *)(a + i + j)),
                                              _mm_loadu_si128((const __m128i *)(b + i + j))));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(d, _mm_setzero_si128())) != 0xffff)
            return FALSE;
    }
    return i == size || !memcmp(a + i, b + i, size - i);
}

static unsigned cut(const Range *ranges, unsigned count, unsigned n) {
    for (unsigned i = 0; i < count; ++i) {
        for (unsigned at = 0; at < ranges[i].size; at += PAGE, ++n) {
            unsigned left = ranges[i].size - at;
            if (blocks)
                blocks[n] = (Range){ranges[i].base + at, left < PAGE ? left : PAGE};
        }
    }
    return n;
}

static BOOL layout(void) {
    // NuMemAlloc links its out-of-arena blocks at 3015028. Only the
    // collision workspaces belong to gameplay. Their lifetime is one room.
    memset(terrain, 0, sizeof(terrain));
    unsigned n = 0;
    for (DWORD *p = *(DWORD **)JP_DATA(0x3015028); p; p = (DWORD *)p[0]) {
        BYTE *data = (BYTE *)(p + 8);
        if (!strcmp((char *)data + p[4] + 12, ".\\gamelib\\terrain.c")) {
            if (n == ARRAYSIZE(terrain))
                return FALSE;
            terrain[n++] = (Range){data, p[4]};
        }
    }
    free(blocks);
    blocks = NULL;
    block_count = cut(terrain, n, cut(image, ARRAYSIZE(image), 0));
    free(block_before);
    free(seen);
    blocks = malloc(block_count * sizeof(*blocks));
    block_before = malloc(block_count * PAGE);
    seen = calloc(length / PAGE + block_count, sizeof(*seen));
    stamp = 0;
    if (!blocks || !block_before || !seen)
        return FALSE;
    cut(terrain, n, cut(image, ARRAYSIZE(image), 0));
    // Never freed, as the undo lists trade buffers with the shadow.
    if (block_shadows < block_count) {
        BYTE **pages = realloc(shadow, (length / PAGE + block_count) * sizeof(*pages));
        if (!pages)
            return FALSE;
        shadow = pages;
        BYTE *data = VirtualAlloc(NULL, (block_count - block_shadows) * PAGE,
                                  MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!data)
            return FALSE;
        for (; block_shadows < block_count; ++block_shadows, data += PAGE)
            shadow[length / PAGE + block_shadows] = data;
    }
    for (unsigned i = 0; i < block_count; ++i)
        memcpy(shadow[length / PAGE + i], blocks[i].base, blocks[i].size);
    return TRUE;
}

// Query every step, but reset only once per rollback window or after restoring. The
// cumulative list includes every page written this step, so each undo still has its
// own before-images. Copying some unchanged pages saves repeated protection faults
// on pages written every step.
static BOOL written(ULONG_PTR *count, BOOL reset) {
    DWORD granularity;
    *count = length / PAGE;
    if (watch_failed ||
        GetWriteWatch(reset ? WRITE_WATCH_FLAG_RESET : 0, arena, length, dirty, count, &granularity) ||
        granularity != PAGE)
        watch_failed = TRUE;
    return !watch_failed;
}

// The arena and ring live for the process. Only the index moves when a slot grows.
// Its buffers can be in use by the shadow or any other slot after a rewind.
static BOOL reserve(Snapshot *s, unsigned capacity) {
    struct Undo *pages = realloc(s->pages, capacity * sizeof(*pages));
    if (!pages)
        return FALSE;
    s->pages = pages;
    BYTE *data = VirtualAlloc(NULL, (capacity - s->capacity) * PAGE,
                              MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!data)
        return FALSE;
    for (unsigned i = s->capacity; i < capacity; ++i)
        pages[i].data = data + (i - s->capacity) * PAGE;
    s->capacity = capacity;
    return TRUE;
}

// Exchange ownership of a complete page or block. On save the old shadow becomes
// the undo image. On restore the discarded future supplies the spare buffer.
static void swap_page(struct Undo *undo, unsigned page) {
    BYTE *spare = undo->data;
    undo->page = page;
    undo->data = shadow[page];
    shadow[page] = spare;
}

// The shadow is the arena and the globals at the last save. Keep one undo list per step, in the
// same direction as Cantina's Image ring. No scan of the 80 MiB arena. The second window keeps
// the last agreed frame available while the confirmed hashes make the return trip.
BOOL snapshot_save(unsigned frame, int flag) {
    // A replay starts from the frame it just loaded, which is still saved.
    BOOL saved = loaded && frame == latest && !watch_failed;
    loaded = FALSE;
    if (saved)
        return TRUE;
    LONGLONG start = clock_ticks();
    cost_mark(COST_OTHER);
    if (!latest) {
        if (!layout())
            return FALSE;
        solo = replay_recording_alone();
        repair_history(frame);
    }
    ULONG_PTR count;
    BOOL reset = !latest || ++watch_steps >= WINDOW;
    if (reset)
        watch_steps = 0;
    if (!written(&count, reset))
        return FALSE;
    cost_mark(COST_WATCH);
    Snapshot *s = &ring[latest % SLOTS];
    s->count = 0;
    // Solo can leave the room during Update. Keep the last pre-step shadow for
    // STATE_LEAVING and the room baseline for repair_touch, but no undo chain.
    BOOL undo = latest && !solo;
    if (undo && count + block_count > s->capacity) {
        // Room for every global block, so nothing can fail once the shadow starts changing.
        if (!reserve(s, count + 32 + block_count)) {
            // The watch may already have been reset. Restore from the whole shadow.
            watch_failed = TRUE;
            return FALSE;
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        BYTE *live = dirty[i];
        unsigned page = (live - arena) / PAGE;
        if (latest)
            repair_touch(page, shadow[page]);
        if (undo)
            swap_page(&s->pages[s->count++], page);
        memcpy(shadow[page], live, PAGE);
    }
    cost_mark(COST_WRITTEN);
    for (unsigned i = 0; latest && i < block_count; ++i) {
        unsigned page = length / PAGE + i;
        if (same(blocks[i].base, shadow[page], blocks[i].size))
            continue;
        if (undo)
            swap_page(&s->pages[s->count++], page);
        memcpy(shadow[page], blocks[i].base, blocks[i].size);
    }
    cost_mark(COST_COMPARED);
    total += (LONGLONG)s->count * PAGE;
    s = &ring[frame % SLOTS];
    s->frame = latest = frame;
    s->flag = flag;
    if (!solo)
        mods_save(frame);
    saving += clock_ticks() - start;
    ++saves;
    return TRUE;
}

BOOL snapshot_undoable(const int *flag) {
    return flag && *(int *)0x3295bd0 == -1 && *(int *)0x769704 == -1 &&
           !*(DWORD *)0x79cb8c && *(float *)0x7732d0 < 1.0f;
}

BOOL snapshot_allowed(const int *flag) { return arena && snapshot_undoable(flag); }

BOOL snapshot_has(unsigned frame) {
    if (solo)
        return frame && frame == latest;
    return frame && latest >= frame && latest - frame < SLOTS && ring[frame % SLOTS].frame == frame;
}

void snapshot_load(unsigned frame, int *flag) {
    LONGLONG start = clock_ticks();
    ULONG_PTR count;
    BOOL watched = written(&count, FALSE);
    unsigned arena_pages = length / PAGE;
    // The oldest undo of a page is the one that holds it as it was at `frame`.
    ++stamp;
    for (unsigned f = frame; f < latest; ++f) {
        Snapshot *undo = &ring[f % SLOTS];
        for (unsigned i = 0; i < undo->count; ++i) {
            struct Undo *u = &undo->pages[i];
            if (seen[u->page] == stamp)
                continue;
            seen[u->page] = stamp;
            swap_page(u, u->page);
            Range to = u->page < arena_pages ? (Range){arena + u->page * PAGE, PAGE}
                                             : blocks[u->page - arena_pages];
            memcpy(to.base, shadow[u->page], to.size);
        }
    }
    latest = frame;
    // What changed only since the last save is still in the shadow.
    if (watched) {
        for (unsigned i = 0; i < count; ++i) {
            BYTE *live = dirty[i];
            if (seen[(live - arena) / PAGE] != stamp)
                memcpy(live, shadow[(live - arena) / PAGE], PAGE);
        }
    } else {
        for (unsigned i = 0; i < arena_pages; ++i)
            memcpy(arena + i * PAGE, shadow[i], PAGE);
    }
    for (unsigned i = 0; i < block_count; ++i)
        if (seen[arena_pages + i] != stamp &&
            !same(blocks[i].base, shadow[arena_pages + i], blocks[i].size))
            memcpy(blocks[i].base, shadow[arena_pages + i], blocks[i].size);
    // Exclude restore writes so overlapping replays cannot keep old pages dirty forever.
    watch_steps = 0;
    if (!watched || ResetWriteWatch(arena, length))
        link_fallback();
    *flag = ring[frame % SLOTS].flag;
    mods_load(frame);
    loaded = TRUE;
    loading += clock_ticks() - start;
    ++loads;
}

// Resetting the Direct3D device releases the bloom surfaces and render textures and makes new
// ones, and the globals hold their pointers. Put the new pointers in every kept frame too, or a
// rollback would bring back freed ones. The arena holds none that a reset replaces.
void snapshot_device_reset(BOOL done) {
    if (!latest)
        return;
    if (!done) {
        for (unsigned b = 0; b < block_count; ++b)
            memcpy(block_before + b * PAGE, blocks[b].base, blocks[b].size);
        return;
    }
    for (unsigned b = 0; b < block_count; ++b) {
        DWORD *before = (DWORD *)(block_before + b * PAGE), *live = (DWORD *)blocks[b].base;
        if (same(blocks[b].base, block_before + b * PAGE, blocks[b].size))
            continue;
        for (unsigned word = 0; word < blocks[b].size / 4; ++word) {
            if (live[word] == before[word])
                continue;
            repair_device_word(length / PAGE + b, word, before[word], live[word]);
            DWORD *kept = (DWORD *)shadow[length / PAGE + b] + word;
            if (*kept == before[word])
                *kept = live[word];
            if (solo)
                continue;
            for (unsigned f = latest >= SLOTS ? latest - SLOTS + 1 : 1; f < latest; ++f) {
                Snapshot *s = &ring[f % SLOTS];
                for (unsigned i = 0; s->frame == f && i < s->count; ++i) {
                    kept = (DWORD *)s->pages[i].data + word;
                    if (s->pages[i].page == length / PAGE + b && *kept == before[word])
                        *kept = live[word];
                }
            }
        }
    }
}

unsigned snapshot_arena_pages(void) { return length / PAGE; }

unsigned snapshot_pages(void) { return length / PAGE + block_count; }

BYTE *snapshot_place(unsigned page, unsigned *size) {
    unsigned arena_pages = length / PAGE;
    *size = page < arena_pages ? PAGE : blocks[page - arena_pages].size;
    return page < arena_pages ? arena + page * PAGE : blocks[page - arena_pages].base;
}

int snapshot_view(unsigned frame, const BYTE **pages) {
    unsigned arena_pages = length / PAGE;
    for (unsigned i = 0; i < arena_pages; ++i)
        pages[i] = shadow[i];
    for (unsigned i = 0; i < block_count; ++i)
        pages[arena_pages + i] = shadow[arena_pages + i];
    // Newest first, so that the oldest undo of a page wins, as in snapshot_load().
    for (unsigned f = latest; f-- > frame;) {
        const Snapshot *undo = &ring[f % SLOTS];
        for (unsigned i = 0; i < undo->count; ++i)
            pages[undo->pages[i].page] = undo->pages[i].data;
    }
    return ring[frame % SLOTS].flag;
}

BOOL snapshot_rebase(const BYTE *(*base)(unsigned page)) {
    ULONG_PTR count;
    if (!latest || !written(&count, FALSE))
        return FALSE;
    for (unsigned i = 0; i < count; ++i) {
        BYTE *live = dirty[i];
        unsigned page = (live - arena) / PAGE;
        if (!base(page))
            memcpy(live, shadow[page], PAGE);
    }
    for (unsigned page = 0; page < snapshot_pages(); ++page) {
        unsigned size;
        BYTE *live = snapshot_place(page, &size);
        if (base(page))
            memcpy(live, base(page), size);
    }
    latest = 0;
    loaded = FALSE;
    return TRUE;
}

void snapshot_report(unsigned replayed, double replay_ms) {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    double us = 1e6 / frequency.QuadPart;
    if (saves)
        fprintf(stderr,
                "PC snapshot bytes=%.0f saves=%u save_us=%.1f loads=%u restore_us=%.1f "
                "replayed=%u replay_us=%.1f\n",
                (double)total / saves, saves, saving * us / saves, loads,
                loads ? loading * us / loads : 0, replayed, replayed ? replay_ms * 1000 / replayed : 0);
}
