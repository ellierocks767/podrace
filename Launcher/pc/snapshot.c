// SPDX-License-Identifier: GPL-2.0-or-later
#include "snapshot.h"
#include "link.h"
#include <stdio.h>
#include <stdlib.h>

// JP 1.0 has one writable section (.data, including zero fill). Keep the
// simulation ranges. In particular skip the CRT at 789da0 and 33afce0,
// loader (78afc0), renderer scratch, audio lock (2c1c028), DirectSound
// manager (2e14cf0), physical DirectInput state and file handles. Rewind
// the two logical pads, including button edges, at 2f52340, and the pad
// mapper's latch at 2f52130, which it sets when the menu mode changes and
// clears once the pads are released. Without it, replaying from the frame
// after an unpause opens the pause menu again.
typedef struct {
    BYTE *base;
    unsigned size;
} Range;
#ifndef JP_DATA
#define JP_DATA(address) ((BYTE *)(address))
#endif
#define REGION(start, end) {JP_DATA(start), (end) - (start)}
static const Range image[] = {
    REGION(0x74f000, 0x775aa0),   REGION(0x775aa4, 0x77c000),   REGION(0x78aff0, 0x7a5380),
    REGION(0x2c1b588, 0x2c1c028), REGION(0x2f52130, 0x2f52134), REGION(0x2f52340, 0x2f52480),
    REGION(0x2f53ae4, 0x2f53d00), REGION(0x3289a78, 0x32ed530), REGION(0x32ed540, 0x3363bb8),
    REGION(0x3368460, 0x3385d20), REGION(0x3387000, 0x33afce0),
};

enum { PAGE = 4096, SLOTS = 2 * WINDOW + 1 };
typedef struct {
    unsigned frame, count, capacity;
    int flag;
    BYTE *globals;
    struct Undo {
        unsigned offset;
        BYTE data[PAGE];
    } *pages;
} Snapshot;
static Snapshot ring[SLOTS];
static unsigned latest, bytes, saves, loads;
static LONGLONG saving, loading, total;
static BYTE *arena, *shadow;
static void **dirty;
static unsigned length;
static BOOL watch_failed;
static Range terrain[4];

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
    if (!link_predicting())
        return original(size, file, line);
    length = size;
    arena = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
    shadow = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    dirty = malloc(sizeof(void *) * (size / PAGE));
    if (!arena || !shadow || !dirty || size % PAGE) {
        if (arena)
            VirtualFree(arena, 0, MEM_RELEASE);
        if (shadow)
            VirtualFree(shadow, 0, MEM_RELEASE);
        free(dirty);
        link_fallback();
        return original(size, file, line);
    }
    return arena;
}

void snapshot_reset(void) { latest = 0; }

static void copy_ranges(const Range *ranges, unsigned count, BYTE **buffer, BOOL restore) {
    for (unsigned i = 0; i < count; ++i) {
        Range r = ranges[i];
        if (!r.size)
            continue;
        if (restore)
            memcpy(r.base, *buffer, r.size);
        else
            memcpy(*buffer, r.base, r.size);
        *buffer += r.size;
    }
}

static void globals(Snapshot *s, BOOL restore) {
    BYTE *cursor = s->globals;
    copy_ranges(image, ARRAYSIZE(image), &cursor, restore);
    copy_ranges(terrain, ARRAYSIZE(terrain), &cursor, restore);
}

static BOOL layout(void) {
    bytes = 0;
    for (unsigned i = 0; i < ARRAYSIZE(image); ++i)
        bytes += image[i].size;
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
            bytes += p[4];
        }
    }
    for (unsigned i = 0; i < SLOTS; ++i) {
        BYTE *buffer = realloc(ring[i].globals, bytes);
        if (!buffer)
            return FALSE;
        ring[i].globals = buffer;
    }
    return TRUE;
}

// The shadow is the heap at the last save. Keep one undo list per step,
// in the same direction as Cantina's Image ring. No scan of the 80 MiB
// arena. The second window keeps the last agreed frame available while
// the confirmed hashes make the return trip.
static int changes(BOOL restore) {
    ULONG_PTR count = length / PAGE;
    DWORD granularity;
    if (watch_failed ||
        GetWriteWatch(WRITE_WATCH_FLAG_RESET, arena, length, dirty, &count, &granularity) ||
        granularity != PAGE) {
        watch_failed = TRUE;
        if (restore)
            memcpy(arena, shadow, length);
        return -1;
    }
    Snapshot *s = &ring[latest % SLOTS];
    s->count = 0;
    if (!restore && latest && count > s->capacity) {
        struct Undo *pages = realloc(s->pages, (count + 32) * sizeof(*pages));
        if (!pages) {
            // The watch was already reset. Restore from the whole shadow.
            watch_failed = TRUE;
            return -1;
        }
        s->capacity = count + 32;
        s->pages = pages;
    }
    for (unsigned i = 0; i < count; ++i) {
        BYTE *live = dirty[i], *before = shadow + (live - arena);
        if (restore) {
            memcpy(live, before, PAGE);
        } else {
            if (latest) {
                struct Undo *page = &s->pages[s->count++];
                page->offset = live - arena;
                memcpy(page->data, before, PAGE);
            }
            memcpy(before, live, PAGE);
        }
    }
    return s->count;
}

BOOL snapshot_save(unsigned frame, int flag) {
    LONGLONG start = clock_ticks();
    if (!latest && !layout())
        return FALSE;
    int pages = changes(FALSE);
    if (pages < 0)
        return FALSE;
    Snapshot *s = &ring[frame % SLOTS];
    s->frame = latest = frame;
    s->flag = flag;
    globals(s, FALSE);
    saving += clock_ticks() - start;
    total += bytes + pages * PAGE;
    ++saves;
    return TRUE;
}

BOOL snapshot_has(unsigned frame) {
    return frame && latest >= frame && latest - frame < SLOTS && ring[frame % SLOTS].frame == frame;
}

void snapshot_load(unsigned frame, int *flag) {
    LONGLONG start = clock_ticks();
    Snapshot *s = &ring[frame % SLOTS];
    if (changes(TRUE) < 0)
        link_fallback();
    while (latest > frame) {
        Snapshot *undo = &ring[--latest % SLOTS];
        for (unsigned i = 0; i < undo->count; ++i) {
            struct Undo *page = &undo->pages[i];
            memcpy(shadow + page->offset, page->data, PAGE);
            memcpy(arena + page->offset, page->data, PAGE);
        }
    }
    if (ResetWriteWatch(arena, length))
        link_fallback();
    globals(s, TRUE);
    *flag = s->flag;
    loading += clock_ticks() - start;
    ++loads;
}

void snapshot_report(unsigned replayed, LONGLONG elapsed) {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    double us = 1e6 / frequency.QuadPart;
    if (saves)
        fprintf(stderr,
                "PC snapshot bytes=%.0f saves=%u save_us=%.1f loads=%u restore_us=%.1f "
                "replayed=%u replay_us=%.1f\n",
                (double)total / saves, saves, saving * us / saves, loads,
                loads ? loading * us / loads : 0, replayed, replayed ? elapsed * us / replayed : 0);
}
