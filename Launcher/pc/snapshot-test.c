// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
static unsigned char data[0x33b2000 - 0x740000];
#define JP_DATA(address) (data + ((address) - 0x740000))
#include "snapshot.c"
#include "repair-address.h"

BOOL link_predicting(void) { return TRUE; }
BOOL replay_playing(void) { return FALSE; }
static BOOL recording;
BOOL replay_recording_alone(void) { return recording; }
// A mod that changes the game keeps one page, after the four of the game's own.
unsigned mods_shared_size(void) { return PAGE; }
static BYTE *mod_memory;
void mods_place(BYTE *memory) { mod_memory = memory; }
void mods_save(unsigned frame) { (void)frame; }
void mods_load(unsigned frame) { (void)frame; }
static BOOL fallback;
void link_fallback(void) { fallback = TRUE; }

// What repair.c does with these: keep each page as it was when the history began.
static BYTE *kept[5 + 1024];
void repair_history(unsigned frame) {
    (void)frame;
    memset(kept, 0, sizeof(kept));
    for (unsigned page = snapshot_arena_pages(); page < snapshot_pages(); ++page) {
        unsigned size;
        const BYTE *live = snapshot_place(page, &size);
        kept[page] = malloc(PAGE);
        memcpy(kept[page], live, size);
    }
}
void repair_touch(unsigned page, const BYTE *before) {
    if (!kept[page])
        kept[page] = memcpy(malloc(PAGE), before, PAGE);
}
void repair_device_word(unsigned page, unsigned word, DWORD before, DWORD now) {
    if (((DWORD *)kept[page])[word] == before)
        ((DWORD *)kept[page])[word] = now;
}
static const BYTE *kept_page(unsigned page) { return kept[page]; }

// A repair reads a kept frame in place, and puts the memory back to how the history began.
static void repair(BYTE *heap, DWORD *rng, DWORD *audio) {
    static const BYTE *view[ARRAYSIZE(kept)];
    snapshot_reset();
    memset(heap, 0, 4 * PAGE);
    heap[3 * PAGE] = 5;
    *rng = 100;
    for (unsigned f = 100; f <= 120; ++f) {
        assert(snapshot_save(f, f));
        *rng = f + 1;
        heap[f % 2 * PAGE] = f + 1;
    }
    unsigned size, globals = snapshot_arena_pages();
    assert(globals == 5 && kept[0] && kept[1] && !kept[2] && !kept[3]);
    assert(snapshot_view(110, view) == 110);
    assert(view[0][0] == 109 && view[1][0] == 110 && view[3][0] == 5 && heap[0] == 121);
    BYTE *first = snapshot_place(globals, &size);
    assert(first == JP_DATA(0x74f000) && size == PAGE);
    unsigned block = globals + (0x76b000 - 0x74f000) / PAGE;
    assert(snapshot_place(block, &size) == JP_DATA(0x76b000) && ((DWORD *)view[block])[9] == 110);
    // A write after the last save is undone too, in a page the history never touched.
    heap[2 * PAGE] = 77;
    *audio = 88;
    assert(snapshot_rebase(kept_page));
    assert(*rng == 100 && !heap[0] && !heap[PAGE] && !heap[2 * PAGE] && heap[3 * PAGE] == 5);
    assert(*audio == 88 && !snapshot_has(120));
    assert(!snapshot_rebase(kept_page)); // No history to undo.
    heap[2 * PAGE] = 9;
    assert(snapshot_save(110, 0));
    heap[2 * PAGE] = 10;
    int flag;
    snapshot_load(110, &flag);
    assert(heap[2 * PAGE] == 9 && !heap[0] && *rng == 100);
}

// Only a real object counts, not a number that leads into a library some other way.
static void objects(void) {
    typedef HRESULT(WINAPI * CreateStream)(void *, BOOL, void **);
    HMODULE ole = LoadLibraryA("ole32.dll");
    CreateStream create = (CreateStream)(void *)GetProcAddress(ole, "CreateStreamOnHGlobal");
    void *stream = NULL;
    assert(create && create(NULL, TRUE, &stream) == S_OK);
    DWORD table = *(DWORD *)stream, *fake = malloc(8);
    assert(system_object((DWORD)stream));
    fake[0] = table;
    assert(system_object((DWORD)fake));
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    if ((DWORD)info.lpMaximumApplicationAddress >= 0x80000000u) {
        DWORD *high = VirtualAlloc(NULL, PAGE, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_READWRITE);
        assert((DWORD)high >= 0x80000000u);
        high[0] = table;
        assert(system_object((DWORD)high));
        VirtualFree(high, 0, MEM_RELEASE);
    }
    assert(!system_object(table));      // Inside a library, and leads to its code.
    fake[0] = (DWORD)ole;
    assert(!system_object((DWORD)fake)); // Leads to a library, but not to a table of functions.
    fake[0] = (DWORD)fake;
    assert(!system_object((DWORD)fake));
    assert(!system_object(0) && !system_object(0xfffffff8));
}

int main(void) {
    objects();
    // Stand in for JP's .data. Exercise the actual inclusion list, including
    // the gaps for the audio thread, loader and device state.
    BYTE *heap = snapshot_arena(4 * PAGE, NULL, 0);
    assert(heap && mod_memory == heap + 4 * PAGE);
    DWORD *rng = (DWORD *)JP_DATA(0x76b024), *pad = (DWORD *)JP_DATA(0x2f52340);
    DWORD *audio = (DWORD *)JP_DATA(0x2c1c028), *worker = (DWORD *)JP_DATA(0x78afcc);
    DWORD *device = (DWORD *)JP_DATA(0x2f52484);
    DWORD *surface = (DWORD *)JP_DATA(0x2c1b5e8);
    // A solo room exit uses the last pre-step image even after the game changes
    // the arena, shared mod state and globals. No undo buffers should be needed.
    snapshot_reset();
    recording = TRUE;
    heap[0] = 12;
    *surface = 0x1000;
    for (unsigned f = 100; f <= 140; ++f) {
        *rng = mod_memory[7] = f;
        if (f > 100)
            heap[0] = f;
        assert(snapshot_save(f, f));
        assert(snapshot_has(f) && !snapshot_has(f - 1));
        assert(!ring[f % SLOTS].capacity);
    }
    heap[0] = mod_memory[7] = *rng = 0;
    snapshot_device_reset(FALSE);
    *surface = 0x2000;
    snapshot_device_reset(TRUE);
    const BYTE *view[ARRAYSIZE(kept)];
    assert(snapshot_view(140, view) == 140);
    assert(view[0][0] == 140 && kept[0][0] == 12 && view[4][7] == 140);
    for (unsigned i = 0; i < block_count; ++i) {
        const BYTE *page = view[snapshot_arena_pages() + i];
        if (blocks[i].base == (BYTE *)surface)
            assert(*(const DWORD *)page == 0x2000);
        if ((BYTE *)rng >= blocks[i].base && (BYTE *)rng < blocks[i].base + blocks[i].size)
            assert(*(const DWORD *)(page + ((BYTE *)rng - blocks[i].base)) == 140);
    }
    recording = FALSE;
    snapshot_reset();
    for (unsigned f = 1; f <= 40; ++f) {
        *rng = *pad = *audio = *worker = *device = f;
        heap[0] = mod_memory[7] = f;
        heap[(1 + f % 3) * PAGE] = f;
        assert(snapshot_save(f, f));
    }
    assert(!snapshot_has(1) && snapshot_has(32));
    int flag;
    heap[PAGE] = 0;
    snapshot_load(32, &flag);
    assert(flag == 32 && *rng == 32 && *pad == 32 && heap[0] == 32 && mod_memory[7] == 32);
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
    // A replay saves the frame it starts from again, which must neither cost that frame its
    // undo list nor hide what the frame changes next.
    heap[0] = 1;
    assert(snapshot_save(72, 7));
    heap[0] = 2;
    assert(snapshot_save(73, 8));
    heap[0] = 3;
    snapshot_load(72, &flag);
    assert(flag == 7 && heap[0] == 1 && snapshot_save(72, flag));
    heap[0] = 4;
    *rng = 5;
    assert(snapshot_save(73, 9));
    heap[0] = 6;
    snapshot_load(73, &flag);
    assert(flag == 9 && heap[0] == 4 && *rng == 5);
    snapshot_load(72, &flag);
    assert(flag == 7 && heap[0] == 1 && *rng == 71);
    snapshot_load(71, &flag);
    assert(*rng == 71);
    repair(heap, rng, audio);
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
