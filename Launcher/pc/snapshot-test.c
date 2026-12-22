// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
static unsigned char data[0x33b2000 - 0x740000];
#define JP_DATA(address) (data + ((address) - 0x740000))
#include "snapshot.c"

BOOL link_predicting(void) { return TRUE; }
static BOOL fallback;
void link_fallback(void) { fallback = TRUE; }

int main(void) {
    // Stand in for JP's .data. Exercise the actual inclusion list, including
    // the gaps for the audio thread, loader and device state.
    BYTE *heap = snapshot_arena(4 * PAGE, NULL, 0);
    assert(heap);
    DWORD *rng = (DWORD *)JP_DATA(0x76b024), *pad = (DWORD *)JP_DATA(0x2f52340);
    DWORD *audio = (DWORD *)JP_DATA(0x2c1c028), *worker = (DWORD *)JP_DATA(0x78afcc);
    DWORD *device = (DWORD *)JP_DATA(0x2f52484);
    for (unsigned f = 1; f <= 40; ++f) {
        *rng = *pad = *audio = *worker = *device = f;
        heap[0] = f;
        heap[(1 + f % 3) * PAGE] = f;
        assert(snapshot_save(f, f));
    }
    assert(!snapshot_has(1) && snapshot_has(32));
    int flag;
    heap[PAGE] = 0;
    snapshot_load(32, &flag);
    assert(flag == 32 && *rng == 32 && *pad == 32 && heap[0] == 32);
    assert(heap[PAGE] == 30 && heap[2 * PAGE] == 31 && heap[3 * PAGE] == 32);
    assert(*audio == 40 && *worker == 40 && *device == 40 && !snapshot_has(33));
    // Rebuild a different future, rewind through it into the previous history.
    for (unsigned f = 32; f <= 38; ++f) {
        assert(snapshot_save(f, f));
        heap[0] = f + 100;
        heap[3 * PAGE] = 255;
    }
    snapshot_load(35, &flag);
    assert(flag == 35 && heap[0] == 134 && heap[3 * PAGE] == 255);
    snapshot_load(30, &flag);
    assert(flag == 30 && heap[0] == 30 && heap[3 * PAGE] == 29);
    snapshot_reset();
    assert(!snapshot_has(30));
    heap[0] = 7;
    assert(snapshot_save(60, 0));
    heap[0] = 9;
    snapshot_load(60, &flag);
    assert(!flag && heap[0] == 7);
    // A page written only at the start of a window must survive the tracking reset.
    for (unsigned f = 61; f <= 60 + WINDOW + 1; ++f) {
        heap[PAGE] = f;
        assert(snapshot_save(f, f));
        if (f == 61)
            heap[0] = 42;
    }
    snapshot_load(60 + WINDOW, &flag);
    assert(heap[0] == 42 && heap[PAGE] == 60 + WINDOW);
    snapshot_load(61, &flag);
    assert(heap[0] == 7 && heap[PAGE] == 61);
    // A device reset replaces a surface. Every kept frame that held the old one gets the new
    // one, and a frame from before the surface existed keeps its own value.
    DWORD *surface = (DWORD *)JP_DATA(0x2c1b5e8);
    snapshot_reset();
    for (unsigned f = 70; f <= 76; ++f) {
        *rng = f;
        *surface = f < 73 ? 0 : 0x1000;
        surface[1] = f; // so the block is kept every frame
        assert(snapshot_save(f, 0));
    }
    snapshot_device_reset(FALSE);
    *surface = 0x2000;
    snapshot_device_reset(TRUE);
    snapshot_load(76, &flag);
    assert(*surface == 0x2000 && surface[1] == 76);
    snapshot_load(74, &flag);
    assert(*surface == 0x2000 && surface[1] == 74 && *rng == 74);
    snapshot_load(71, &flag);
    assert(!*surface && surface[1] == 71);
    assert(!fallback);
    // A failed write watch requires a full restore, including pages with no undo.
    snapshot_reset();
    heap[0] = 11;
    heap[PAGE] = 22;
    assert(snapshot_save(80, 80));
    heap[0] = 33;
    assert(snapshot_save(81, 81));
    heap[PAGE] = 44;
    watch_failed = TRUE;
    snapshot_load(80, &flag);
    assert(fallback && flag == 80 && heap[0] == 11 && heap[PAGE] == 22);
    return 0;
}
