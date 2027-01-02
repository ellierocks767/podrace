// SPDX-License-Identifier: GPL-2.0-or-later
#include "replay-cache.h"
#include "mods.h"
#include "pacing.h"
#include "replay-audio.h"
#include "replay-graphics.h"
#include "replay-packed.h"
#include "replay-saves.h"
#include "replay.h"
#include "snapshot.h"
#include "soft-sound.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

enum { PAGE = 4096, UNIT = 16, ZERO_PAGE = 1, FIRST = 4, LARGEST = 8 << 20, MOST_CONTENT = 128 << 20, MOST_DIRECTORY = 128 << 20 };

// --- What a moment consists of --------------------------------------------------------------------

typedef struct {
    BYTE *ptr;
    unsigned size;
} Range;
// In addition to snapshot.c's simulation ranges keep the room's material lists,
// texture animation and loader globals. Leave the device, window, CRT, stream
// thread, DirectSound manager and physical inputs where they are. In between, at 2ee21ac,
// are the targets to go back to after drawing to a texture, which are only of use while that lasts. At 300a020,
// 300a060 and 300a508 is what a room's reflections, lights and other effects go by.
// The camera is the one thing that steps hand on to each other outside all of these, on the game's own heap:
// each draws only as far as the step before it said.
#define RANGE(a, b) {(BYTE *)(a), (b) - (a)}
static Range camera(void) { return (Range){*(BYTE **)0x32b74a0, 0x68}; }
static const Range extra[] = {
    RANGE(0x77c000, 0x77c2a8), RANGE(0x2c006c0, 0x2c1b588),
    RANGE(0x2ee1838, 0x2ee21ac), RANGE(0x2ee21bc, 0x2f519e8), RANGE(0x2f53d00, 0x2fcbb00),
    RANGE(0x300a020, 0x300a024), RANGE(0x300a060, 0x300a0c4), RANGE(0x300a508, 0x300a50c),
    RANGE(0x3312700, 0x331f830),
};

unsigned replay_cache_rest(BYTE *kept, BOOL put_back) {
    unsigned at = 0;
    for (unsigned i = 0; i <= ARRAYSIZE(extra); ++i) {
        Range r = i < ARRAYSIZE(extra) ? extra[i] : camera();
        if (kept)
            memcpy(put_back ? r.ptr : kept + at, put_back ? kept + at : r.ptr, r.size);
        at += r.size;
    }
    return at;
}

// The arena's pages, then the game's globals up to `globals`, then what the mods and the graphics keep, the
// save files, and the camera.
static Range *layout;
static unsigned count, arena, globals;

static BOOL make_layout(void) {
    unsigned local, graphics, objects, saved;
    BYTE *own = mods_local(&local), *shown = replay_graphics_memory(&graphics, &objects), *saves = replay_saves(&saved);
    arena = snapshot_arena_pages();
    const Range others[] = {{own, local}, {shown, graphics}, {saves, saved}, camera()};
    unsigned fixed = snapshot_fixed_pages(), room = fixed + (local + graphics + saved) / PAGE + ARRAYSIZE(others);
    for (unsigned i = 0; i < ARRAYSIZE(extra); ++i)
        room += extra[i].size / PAGE + 1;
    if (!arena || !shown || !(layout = malloc(room * sizeof(*layout))))
        return FALSE;
    for (count = 0; count < fixed; ++count)
        layout[count].ptr = snapshot_place(count, &layout[count].size);
    for (unsigned i = 0; i < ARRAYSIZE(extra) + ARRAYSIZE(others); ++i) {
        Range r = i < ARRAYSIZE(extra) ? extra[i] : others[i - ARRAYSIZE(extra)];
        if (i == ARRAYSIZE(extra))
            globals = count;
        for (unsigned j = 0; j < r.size; j += PAGE)
            layout[count++] = (Range){r.ptr + j, min(PAGE, r.size - j)};
    }
    return TRUE;
}

// --- Several threads at once ----------------------------------------------------------------------

// Going to a moment is mostly unpacking its pages, which these share with the game's own thread.
enum { MOST_THREADS = 7 };
static struct {
    SRWLOCK lock;
    CONDITION_VARIABLE begun, done;
    void (*work)(unsigned from, unsigned to);
    unsigned count, chunk, job, busy;
    volatile LONG next;
} crew;

static void help(void) {
    unsigned from;
    while ((from = InterlockedExchangeAdd(&crew.next, crew.chunk)) < crew.count)
        crew.work(from, min(from + crew.chunk, crew.count));
}

static DWORD WINAPI crew_thread(void *unused) {
    (void)unused;
    AcquireSRWLockExclusive(&crew.lock);
    for (unsigned job = 0;;) {
        while (crew.job == job)
            SleepConditionVariableSRW(&crew.begun, &crew.lock, INFINITE, 0);
        job = crew.job;
        ++crew.busy;
        ReleaseSRWLockExclusive(&crew.lock);
        help();
        AcquireSRWLockExclusive(&crew.lock);
        if (!--crew.busy)
            WakeConditionVariable(&crew.done);
    }
}

static void crew_install(void) {
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    for (unsigned i = 1; i < system.dwNumberOfProcessors && i <= MOST_THREADS; ++i) {
        HANDLE thread = CreateThread(NULL, 128 * 1024, crew_thread, NULL, 0, NULL);
        if (thread)
            CloseHandle(thread);
    }
}

static void crew_rest(void) {
    while (crew.busy)
        SleepConditionVariableSRW(&crew.done, &crew.lock, INFINITE, 0);
}

// Has everything from 0 to `count` worked on, `chunk` at a time. This thread joins in once it gets to crew_finish().
static void crew_begin(void (*work)(unsigned from, unsigned to), unsigned count, unsigned chunk) {
    AcquireSRWLockExclusive(&crew.lock);
    crew_rest(); // One that woke up late may still be looking for something to do.
    crew.work = work;
    crew.count = count;
    crew.chunk = chunk;
    crew.next = 0;
    ++crew.job;
    ReleaseSRWLockExclusive(&crew.lock);
    WakeAllConditionVariable(&crew.begun);
}

static void crew_finish(void) {
    help();
    AcquireSRWLockExclusive(&crew.lock);
    crew_rest();
    ReleaseSRWLockExclusive(&crew.lock);
}

// --- The file -------------------------------------------------------------------------------------

// Places in it are in units of 16 bytes. It only ever grows, and `end` is written last. Once it's complete, the launcher
// makes a smaller one from it, which replay-packed.h reads. Where that has its directory is only in the header of those.
typedef struct {
    char magic[8];
    uint32_t version, base, arena_at, graphics_at, pages, frames;
    volatile uint32_t end, complete;
    uint32_t directory, directory_packed, directory_size, directory_hash[2], reserved;
} Header;
_Static_assert(sizeof(Header) == FIRST * UNIT, "The first part follows the header");
static const char magic[] = "PODRSEEK";
enum { VERSION = 8, PART = 0x54524150 };
enum { KNOWN = 128 }; // Before how many steps what was in view is known. More than from one moment to the next.
extern IMAGE_DOS_HEADER __ImageBase;

typedef struct {
    uint32_t base; // Another one that this is the difference from, or 0.
    WORD packed, size;
    uint64_t hash;
} Blob; // Then its data.
typedef struct {
    uint64_t key;
    uint32_t packed, size, about[5], reserved;
    uint64_t hash;
} Content; // Then its data.
typedef struct {
    uint32_t magic, units, state, reserved;
} Part; // Then everything new, and a State.
typedef struct {
    uint32_t frame, hash, pages, assets, pictures; // hash: the game's state, as a recording has it.
    uint32_t mirrored, mirror, exposures, sound; // The step that the mirror is for, and where the contents are, or 0.
    uint32_t why;                                // See below.
    uint32_t in_view[KNOWN / 32];                // One bit for this step and each before it, from the lowest: see below.
    int32_t flag;
    ReplayAudio audio;
    ReplayText text;
} State; // Then a Change for each page, asset and frozen picture.
_Static_assert(sizeof(State) == (PACKED_STATE + 3) * 4 && offsetof(State, mirrored) == 5 * 4, "The launcher takes it apart");
// The moment is there for more than quicker jumps, as where a room starts.
enum { WHY_NEEDED = 1 };
// A step's bit is set if the game may show something that it froze then. It can show that again long after.
typedef struct {
    uint32_t what, at; // what: a picture's step. at: 0 for a picture that the game has to make again.
} Change;

typedef struct {
    uint32_t state, blob;
    uint32_t whole; // In a packed file, one past the version that this one goes by, or 0.
} Version;
typedef struct {
    Version *list;
    uint32_t count, room;
} Versions;
typedef struct {
    uint32_t frame, hash, mirrored, mirror, exposures, sound, why, in_view[KNOWN / 32];
    int32_t flag;
    ReplayAudio audio;
    ReplayText text;
} Moment;

// Part of the file, and the start of the next part, so that nothing is in two halves. They stay open until
// others need the room, as going far takes something from most of them.
typedef struct {
    const BYTE *volatile data;
    uint32_t size;
    unsigned used;
} View;
enum { VIEW = 16 << 20, VIEWS = 256 };

// A run is one recording for each time the game was started, and each has a file of its own. This game
// started as the one at `home` did.
typedef struct {
    WCHAR *path;
    uint32_t total_frames;
    HANDLE file;
    const volatile Header *header;
    uint32_t end; // Up to where it has been read, or written.
    BOOL given_up, discarded;
    enum { WAITING, FITS, DIFFERS } fit;
    // Its index, which every reader builds.
    Versions *versions; // Of each page, by the state that brought it.
    Moment *moments;
    Change *pictures;
    uint32_t *asset_at; // Where each asset's contents are.
    uint32_t *there;    // What it has in place of each of `owns`.
    unsigned moment_count, moment_room, picture_count, picture_room, asset_room, there_room;
    View views[VIEWS];
    Packed *packed; // What it has, if the launcher has packed it.
    HANDLE volatile *games, opener; // The game's own files that it refers to, and the thread that opens them.
    volatile LONG closing;
    uint32_t *wanted, *jobs; // See PackedTrip.
} Store;
static Store *stores, *store, *home; // store: the one in use.
static unsigned store_count;
static BOOL writing, own_file;
static CacheUse use;

static unsigned visits, most_views;
static BOOL sharing; // Several threads are looking, so none can be closed.

static void close_view(View *v) {
    if (v->data)
        UnmapViewOfFile(v->data);
    *v = (View){0};
}

static void close_views(Store *of) {
    for (unsigned i = 0; i < VIEWS; ++i)
        close_view(&of->views[i]);
}

// Closes what was looked at longest ago until there is room for one more.
static void make_room(void) {
    for (;;) {
        View *oldest = NULL;
        unsigned open = 0;
        for (Store *s = stores; s < stores + store_count; ++s)
            for (View *v = s->views; v < s->views + VIEWS; ++v)
                if (v->data) {
                    ++open;
                    if (!oldest || v->used < oldest->used)
                        oldest = v;
                }
        if (open < most_views)
            return;
        close_view(oldest);
    }
}

static const void *map(uint32_t offset, uint32_t size) {
    HANDLE mapping = CreateFileMappingW(store->file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!mapping)
        return NULL;
    void *data = MapViewOfFile(mapping, FILE_MAP_READ, 0, offset, size);
    CloseHandle(mapping);
    return data;
}

static uint32_t view_size(const View *v) {
    return min(store->end * UNIT - (uint32_t)(v - store->views) * VIEW, VIEW + LARGEST);
}

static BOOL open_view(View *v) {
    if (!sharing) {
        make_room();
        v->used = ++visits;
    }
    uint32_t size = view_size(v);
    const BYTE *data = map((uint32_t)(v - store->views) * VIEW, size);
    if (!data)
        return FALSE;
    v->size = size; // The same from every thread.
    if (InterlockedCompareExchangePointer((void *volatile *)&v->data, (void *)data, NULL))
        UnmapViewOfFile(data);
    return TRUE;
}

// Part of the file, valid until a few more have been looked at. NULL if it isn't all there.
static const void *look(uint32_t at, uint32_t size) {
    if (at < FIRST || at >= store->end || size > (uint64_t)(store->end - at) * UNIT || size > LARGEST)
        return NULL;
    // 2^28 units is 4 GiB, past which nothing is added.
    uint32_t byte = at * UNIT, within = byte % VIEW;
    View *v = &store->views[byte / VIEW];
    if (v->data && within + size > v->size)
        close_view(v); // The file has grown since. share_views() sees to that for other threads.
    if (!v->data && !open_view(v))
        return NULL;
    if (v->used != visits)
        v->used = visits;
    return v->data + within;
}

// From here on several threads can look at once.
static void share_views(void) {
    ++visits;
    make_room();
    for (View *v = store->views; v < store->views + VIEWS; ++v)
        if (v->data && v->size < view_size(v))
            close_view(v);
    sharing = TRUE;
}

static BOOL more(void *array, unsigned *room, unsigned need, size_t size) {
    if (need <= *room)
        return TRUE;
    unsigned next = *room ? *room : 4;
    while (next < need)
        next = next > UINT_MAX / 2 ? need : next * 2;
    void *grown = realloc(*(void **)array, next * size);
    if (!grown)
        return FALSE;
    memset((BYTE *)grown + *room * size, 0, (next - *room) * size);
    *(void **)array = grown;
    *room = next;
    return TRUE;
}

static const Version *find_version(unsigned page, unsigned state) {
    const Versions *v = &store->versions[page];
    unsigned low = 0, high = v->count;
    while (low < high) {
        unsigned mid = (low + high) / 2;
        if (v->list[mid].state <= state)
            low = mid + 1;
        else
            high = mid;
    }
    return low ? &v->list[low - 1] : NULL;
}

static uint32_t version_at(unsigned page, unsigned state) {
    const Version *v = find_version(page, state);
    return v ? v->blob : ZERO_PAGE;
}

static uint32_t latest(unsigned page) {
    const Versions *v = &store->versions[page];
    return v->count ? v->list[v->count - 1].blob : ZERO_PAGE;
}

static Moment moment_of(const State *s) {
    Moment m = {s->frame, s->hash, s->mirrored, s->mirror, s->exposures, s->sound, s->why, {0}, s->flag, s->audio, s->text};
    memcpy(m.in_view, s->in_view, sizeof(m.in_view));
    return m;
}

static BOOL add_state(const State *s, uint32_t size) {
    const Change *change = (const Change *)(s + 1);
    if (size < sizeof(*s) || s->pages > count ||
        (size - sizeof(*s)) / sizeof(*change) < (uint64_t)s->pages + s->assets + s->pictures ||
        !more(&store->pictures, &store->picture_room, store->picture_count + s->pictures, sizeof(*store->pictures)) ||
        (store->moment_count && s->frame <= store->moments[store->moment_count - 1].frame) ||
        !more(&store->moments, &store->moment_room, store->moment_count + 1, sizeof(*store->moments)))
        return FALSE;
    for (unsigned i = 0; i < s->pages; ++i, ++change) {
        Versions *v = change->what < count ? &store->versions[change->what] : NULL;
        if (!v || !more(&v->list, &v->room, v->count + 1, sizeof(*v->list)))
            return FALSE;
        v->list[v->count++] = (Version){store->moment_count, change->at, 0};
    }
    for (unsigned i = 0; i < s->assets; ++i, ++change) {
        if (change->what >= 1 << 24 || !more(&store->asset_at, &store->asset_room, change->what + 1, sizeof(*store->asset_at)))
            return FALSE;
        store->asset_at[change->what] = change->at;
    }
    for (unsigned i = 0; i < s->pictures; ++i, ++change)
        store->pictures[store->picture_count++] = *change;
    store->moments[store->moment_count++] = moment_of(s);
    return TRUE;
}

// A computer that was cut off can leave anything in what it wrote last. Without the file, the next game to watch this
// has it made again.
static void discard(void) {
    if (!store->path || writing || store->discarded)
        return;
    fprintf(stderr, "Podrace PC: replay cache: damaged, so it will be made again\n");
    store->discarded = TRUE;
    DeleteFileW(store->path);
}

// A few are larger than a view has room for. Those are read, and last until the next one.
static const void *look_content(uint32_t at, uint32_t size) {
    static BYTE *block;
    static unsigned room;
    if (size <= LARGEST)
        return look(at, size);
    const uint64_t offset = (uint64_t)at * UNIT;
    OVERLAPPED where = {.Offset = (DWORD)offset, .OffsetHigh = (DWORD)(offset >> 32)};
    DWORD got;
    BOOL good = offset + size <= (uint64_t)store->end * UNIT && more(&block, &room, size, 1) &&
                ReadFile(store->file, block, size, &got, &where) && got == size;
    return good ? block : NULL;
}

// What a thread needs to unpack something from a packed file. One takes any that is free.
typedef struct {
    volatile LONG busy;
    ZSTD_DCtx *z;
    BYTE *work; // WORK, and then room for part of a game file.
} Worker;
enum { WORK = PACKED_PAGES * PAGE };

static Worker *take_worker(void) {
    static Worker workers[MOST_THREADS + 1];
    for (unsigned i = 0;; i = (i + 1) % ARRAYSIZE(workers))
        if (!InterlockedExchange(&workers[i].busy, 1)) {
            Worker *w = &workers[i];
            if ((w->z || (w->z = ZSTD_createDCtx())) && (w->work || (w->work = malloc(WORK + PACKED_READ))))
                return w;
            InterlockedExchange(&w->busy, 0);
            return NULL;
        }
}

static void leave_worker(Worker *w) { InterlockedExchange(&w->busy, 0); }

// Opening a file takes long enough to notice when a room needs many, so they stay open.
static HANDLE open_game(Store *of, uint32_t file) {
    HANDLE volatile *to = &of->games[file];
    WCHAR path[MAX_PATH];
    if (*to)
        return *to;
    if (!MultiByteToWideChar(CP_UTF8, 0, of->packed->names[file], -1, path, ARRAYSIZE(path)))
        return NULL;
    HANDLE game = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (game == INVALID_HANDLE_VALUE)
        return NULL;
    if (InterlockedCompareExchangePointer((void *volatile *)to, game, NULL))
        CloseHandle(game);
    return *to;
}

// Part of a game file, or of the packed one, which comes after those.
typedef struct {
    uint32_t file, from, to;
} Stretch;
typedef struct {
    Stretch *all;
    unsigned count, room;
} Stretches;

// A pack or a content, and what it refers to.
static BOOL add_stretches(Stretches *to, const Packed *p, uint32_t at, uint32_t size, uint32_t run, uint32_t runs) {
    if (!more(&to->all, &to->room, to->count + runs + 1, sizeof(*to->all)))
        return FALSE;
    to->all[to->count++] = (Stretch){p->files, at * UNIT, at * UNIT + size};
    for (const PackedRun *r = p->run + run; runs--; ++r)
        to->all[to->count++] = (Stretch){r->file, r->offset, min(r->offset + r->length * PACKED_BLOCK, p->sizes[r->file])};
    return TRUE;
}

static int compare_stretches(const void *a, const void *b) {
    const Stretch *x = a, *y = b;
    return x->file != y->file ? (x->file < y->file ? -1 : 1) : x->from < y->from ? -1 : x->from > y->from;
}

static volatile LONG going; // To a moment, which goes before anything that isn't needed yet.
static volatile BOOL has_gone;

static BOOL give_way(const Store *s, double ms) {
    Sleep((DWORD)ms);
    while (going && !s->closing)
        Sleep(2);
    return !s->closing;
}

// Reads these in the order they have on the disk, and leaves it to the system to keep them. Gaps are read too where that
// takes less time than going past them. What the system has already is only looked at here and there. `gently`: takes
// half of the disk's time, and none while the game goes to a moment.
static void read_in_order(Store *s, Stretches *l, uint32_t gap, BOOL gently) {
    enum { MOST = 1 << 20, STEP = 256 << 10 };
    BYTE *block = malloc(MOST);
    if (l->count)
        qsort(l->all, l->count, sizeof(*l->all), compare_stretches);
    for (unsigned i = 0; block && i < l->count;) {
        Stretch one = l->all[i++];
        for (; i < l->count && l->all[i].file == one.file && l->all[i].from <= (uint64_t)one.to + gap; ++i)
            one.to = max(one.to, l->all[i].to);
        HANDLE from = one.file == s->packed->files ? s->file : open_game(s, one.file);
        BOOL slow = FALSE;
        double took = 0;
        while (from && one.from < one.to && (!gently || give_way(s, took))) {
            OVERLAPPED where = {.Offset = one.from};
            DWORD got;
            double began = pacing_now_ms();
            if (!ReadFile(from, block, min(one.to - one.from, slow ? MOST : PAGE), &got, &where) || !got)
                break;
            took = pacing_now_ms() - began;
            slow = slow || took > 0.3;
            one.from += slow ? got : min(one.to - one.from, STEP);
        }
        if (s->closing)
            break;
    }
    free(block);
}

// What takes the time on a slow disk is the game's own files, as those aren't packed. So all that this recording has in
// them is read once while it is watched. Nothing is where the disk is quick.
static DWORD WINAPI open_games(void *of) {
    Store *s = of;
    const Packed *p = s->packed;
    for (uint32_t i = 0; i < p->files && !s->closing; ++i)
        open_game(s, i);
    MEMORYSTATUSEX memory = {.dwLength = sizeof(memory)};
    if (use != CACHE_WATCH || !GlobalMemoryStatusEx(&memory) || memory.ullAvailPhys < 2ull << 30)
        return 0;
    // The game starts first, and goes to where it was asked to. Of a run in parts, one part at a time.
    static SRWLOCK turn = SRWLOCK_INIT;
    for (unsigned i = 0; i < 300 && !has_gone && !s->closing; ++i)
        Sleep(10);
    BOOL mine;
    while (!(mine = TryAcquireSRWLockExclusive(&turn)) && !s->closing)
        Sleep(50);
    if (!mine)
        return 0;
    Stretches l = {0};
    BOOL good = TRUE;
    for (uint32_t i = 0; good && i < p->packs; ++i)
        good = add_stretches(&l, p, p->pack[i].at, p->pack[i].size, p->pack[i].run, p->pack[i].runs);
    for (uint32_t i = 0; good && i < p->contents; ++i)
        good = add_stretches(&l, p, p->content[i].at, p->content[i].packed, p->content[i].run, p->content[i].runs);
    if (good)
        read_in_order(s, &l, 512 << 10, TRUE);
    free(l.all);
    ReleaseSRWLockExclusive(&turn);
    return 0;
}

// How long the longest read took that this jump waited for, in milliseconds.
static volatile LONG slowest_read;

static void read_took(double ms) {
    LONG took = (LONG)ms;
    if (took > slowest_read)
        slowest_read = took; // Another thread's may get lost. There will be more.
}

// The launcher looked at whether these had changed. If one has even so, the pages from it won't be as they should.
static const uint8_t *look_game(void *worker, uint32_t file, uint32_t offset, uint32_t size) {
    BYTE *to = ((Worker *)worker)->work + WORK;
    HANDLE game = open_game(store, file);
    OVERLAPPED where = {.Offset = offset};
    DWORD got;
    double began = pacing_now_ms();
    BOOL good = game && ReadFile(game, to, size, &got, &where) && got == size;
    read_took(pacing_now_ms() - began);
    return good ? to : NULL;
}

static struct {
    const PackedContent *content;
    const BYTE *from;
    BYTE *to;
    volatile LONG failed;
} unpacking;

static void unpack_strips(unsigned from, unsigned to) {
    Worker *w = take_worker();
    for (unsigned i = from; i < to; ++i)
        if (!w || !packed_content(unpacking.content, i, w->z, unpacking.from, w->work, unpacking.to))
            unpacking.failed = TRUE;
    if (w)
        leave_worker(w);
}

static BOOL unpack_content(const PackedContent *c, BYTE *to) {
    const BYTE *from = look_content(c->at, c->packed);
    if (!from)
        return FALSE;
    unpacking.content = c;
    unpacking.from = from;
    unpacking.to = to;
    unpacking.failed = FALSE;
    unsigned strips = packed_strips(c);
    if (strips > 1 && !sharing) {
        crew_begin(unpack_strips, strips, 1);
        crew_finish();
    } else {
        unpack_strips(0, strips); // The others are at work on pages.
    }
    if (unpacking.failed || !c->runs)
        return !unpacking.failed;
    Worker *w = take_worker();
    BOOL good = w && packed_refer(store->packed, c->run, c->runs, to, c->size, look_game, w);
    if (w)
        leave_worker(w);
    return good;
}

static BOOL find_content(uint32_t at, GraphicsContent *out, BOOL data) {
    static BYTE *block;
    static unsigned room;
    Content about;
    const PackedContent *packed = NULL;
    if (store->packed) {
        if (!at || at > store->packed->contents)
            return FALSE;
        packed = &store->packed->content[at - 1];
        about = (Content){.key = packed->key, .size = packed->size, .hash = packed->hash};
        memcpy(about.about, packed->about, sizeof(about.about));
    } else {
        const Content *c = look(at, sizeof(*c));
        if (!c || c->size > MOST_CONTENT || c->packed > pack_bound(c->size))
            return FALSE;
        about = *c;
    }
    *out = (GraphicsContent){NULL, about.size, about.key, {0}};
    memcpy(out->about, about.about, sizeof(out->about));
    if (!data)
        return TRUE;
    if (!more(&block, &room, about.size, 1))
        return FALSE;
    if (packed) {
        if (!unpack_content(packed, block))
            return FALSE;
    } else {
        const Content *c = look_content(at, sizeof(*c) + about.packed);
        if (!c || !unpack((const BYTE *)(c + 1), about.packed, block, about.size))
            return FALSE;
    }
    if (pack_hash(block, about.size).low != about.hash)
        return FALSE;
    out->data = block;
    return TRUE;
}

// Pictures that the game froze and that aren't in the file, which it has made again on the way to a place that shows
// them. Each is a megabyte, and only needed until the next one that it's in.
typedef struct {
    const Store *of;
    unsigned step; // 0 for none.
    GraphicsContent content; // Without data if it couldn't be made.
} Again;
static Again again[8];

static const Again *made_again(const Store *of, unsigned step) {
    for (unsigned i = 0; i < ARRAYSIZE(again); ++i)
        if (again[i].step == step && again[i].of == of)
            return &again[i];
    return NULL;
}

void replay_cache_made(unsigned step, const GraphicsContent *c) {
    static unsigned next;
    if (made_again(store, step))
        return;
    BYTE *copy = c ? malloc(c->size) : NULL;
    Again *a = &again[next++ % ARRAYSIZE(again)];
    free((void *)a->content.data);
    *a = (Again){store, step, copy ? *c : (GraphicsContent){0}};
    a->content.data = copy ? memcpy(copy, c->data, c->size) : NULL;
}

static BOOL find_asset(unsigned asset, GraphicsContent *out, BOOL data) {
    if (asset >= store->asset_room || !store->asset_at[asset])
        return FALSE;
    if (store->packed && store->asset_at[asset] > store->packed->contents) {
        const Again *a = made_again(store, store->pictures[store->asset_at[asset] - store->packed->contents - 1].what);
        if (!a || !a->content.data)
            return FALSE;
        *out = a->content;
        return TRUE;
    }
    BOOL good = find_content(store->asset_at[asset], out, data);
    if (!good)
        discard();
    return good;
}

// --- Pages ----------------------------------------------------------------------------------------

static const BYTE zero[PAGE];
static uint64_t zero_hash[PAGE / 4 + 1]; // Of that many words. Almost every page is whole.

static uint64_t hash_zero(unsigned size) {
    if (size % 4)
        return pack_hash(zero, size).low;
    if (!zero_hash[size / 4])
        zero_hash[size / 4] = pack_hash(zero, size).low;
    return zero_hash[size / 4];
}

// In a packed file, a page that isn't zeros has an even number if it's a whole one. Any other is as it was at the
// version before, but for what a step has. fetch() knows how to get those.
static uint32_t packed_whole(uint32_t at) { return at % 2 ? UINT32_MAX : at / 2 - 1; }

static uint64_t blob_hash(uint32_t at, unsigned size) {
    if (store->packed && at != ZERO_PAGE)
        return packed_whole(at) < store->packed->wholes ? store->packed->whole_hash[packed_whole(at)] : 0;
    const Blob *b = at == ZERO_PAGE ? NULL : look(at, sizeof(*b));
    return at == ZERO_PAGE ? hash_zero(size) : b ? b->hash : 0;
}

// Sets *base to what it's the difference from, or 0.
static BOOL unpack_blob(uint32_t at, BYTE *out, unsigned size, uint32_t *base) {
    const Blob *b = look(at, sizeof(*b));
    if (!b || b->size != size)
        return FALSE;
    uint32_t packed = b->packed;
    *base = b->base;
    return (b = look(at, sizeof(*b) + packed)) != NULL && unpack((const BYTE *)(b + 1), packed, out, size);
}

// A whole one. Those next to it are often needed after it.
static BOOL unpack_whole(uint32_t whole, BYTE *out, unsigned size) {
    static BYTE *pages;
    static const Store *of;
    static uint32_t last;
    const Packed *p = store->packed;
    if (whole >= p->wholes || (!pages && !(pages = malloc(WORK))))
        return FALSE;
    const Pack *k = &p->pack[p->whole_pack[whole]];
    if (of != store || last != p->whole_pack[whole]) {
        Worker *w = take_worker();
        const BYTE *from = look(k->at, k->size);
        of = NULL;
        BOOL good = w && from && pack_hash(from, k->size).low == k->hash && packed_frame(w->z, from, k->size, pages, k->pages * PAGE) &&
                    packed_refer(p, k->run, k->runs, pages, k->pages * PAGE, look_game, w);
        if (w)
            leave_worker(w);
        if (!good)
            return FALSE;
        of = store;
        last = p->whole_pack[whole];
    }
    memcpy(out, pages + (whole - k->first) * PAGE, size);
    return pack_hash(out, size).low == p->whole_hash[whole];
}

static BOOL unpack_page(uint32_t at, BYTE *out, unsigned size) {
    if (at == ZERO_PAGE) {
        memset(out, 0, size);
        return TRUE;
    }
    if (store->packed)
        return unpack_whole(packed_whole(at), out, size);
    BYTE whole[PAGE];
    uint32_t base, none;
    if (!unpack_blob(at, out, size, &base))
        return FALSE;
    if (base) {
        if (!unpack_blob(base, whole, size, &none) || none)
            return FALSE;
        pack_difference(out, out, whole, size);
    }
    return pack_hash(out, size).low == blob_hash(at, size);
}

// --- What only one process has --------------------------------------------------------------------

// A few of the globals hold addresses of the system's objects, which stay the same for as long as the game
// runs. The first moment of the file shows which: there everything else is the same in both games.
typedef struct {
    WORD page, word;
    uint32_t here;
} Own;
static Own *owns;
static unsigned own_count, own_room, *own_from; // own_from: the first of each page.
static BOOL owns_known;
static struct {
    unsigned frame;
    uint64_t *hashes;
    BYTE *globals; // As they were here.
} opening;

static BOOL note_opening(unsigned frame) {
    opening.hashes = malloc(count * sizeof(*opening.hashes));
    opening.globals = malloc((globals - arena) * PAGE);
    BYTE *changes = snapshot_changes();
    if (!opening.hashes || !opening.globals || !changes)
        return FALSE;
    for (unsigned i = 0; i < count; ++i)
        opening.hashes[i] = i < arena && !changes[i] ? hash_zero(PAGE) : pack_hash(layout[i].ptr, layout[i].size).low;
    for (unsigned i = arena; i < globals; ++i)
        memcpy(opening.globals + (i - arena) * PAGE, layout[i].ptr, layout[i].size);
    opening.frame = frame;
    replay_graphics_started(use == CACHE_PREPARE);
    return TRUE;
}

// Where every game so far has had its own. One can happen to be the same here as in the first file, and still
// not be in those of the run's other parts.
static const DWORD usual[][2] = {
    {0x2c1b5e8, 0x2c1b694}, {0x2ee21c0, 0x2ee21c4}, {0x2ee2234, 0x2ee2238}, {0x3295680, 0x32956b4},
    {0x32b74a0, 0x32b74a4}, {0x32ee274, 0x32ee280}, {0x3318760, 0x3318764}, {0x331f7b0, 0x331f804},
};

static BOOL usually_own(const void *at, unsigned size) {
    for (unsigned i = 0; i < ARRAYSIZE(usual); ++i)
        if ((DWORD)at < usual[i][1] && (DWORD)at + size > usual[i][0])
            return TRUE;
    return FALSE;
}

// Compares this game's opening with the file's.
static BOOL compare_opening(void) {
    unsigned different = 0;
    own_count = 0;
    if (!own_from && !(own_from = calloc(count + 1, sizeof(*own_from))))
        return FALSE;
    for (unsigned i = 0; i < count; ++i) {
        own_from[i] = own_count;
        uint32_t blob = version_at(i, 0), there[PAGE / 4];
        if (blob_hash(blob, layout[i].size) == opening.hashes[i] && !usually_own(layout[i].ptr, layout[i].size))
            continue;
        const uint32_t *here = (const uint32_t *)layout[i].ptr;
        // A video's pictures can be of another size, which is in a few more places. Its game is still at the opening.
        BOOL known_place = i >= arena && i < globals;
        if (known_place)
            here = (const uint32_t *)(opening.globals + (i - arena) * PAGE);
        if ((!known_place && use != CACHE_FILM) || !unpack_page(blob, (BYTE *)there, layout[i].size)) {
            if (!different++)
                fprintf(stderr, "Podrace PC: replay cache: %p isn't the same here\n", layout[i].ptr);
            continue;
        }
        for (unsigned w = 0; w < layout[i].size / 4; ++w)
            if ((here[w] != there[w] || usually_own(layout[i].ptr + w * 4, 4)) && more(&owns, &own_room, own_count + 1, sizeof(*owns)) &&
                more(&store->there, &store->there_room, own_count + 1, sizeof(*store->there))) {
                store->there[own_count] = there[w];
                owns[own_count++] = (Own){i, w, here[w]};
            }
    }
    own_from[count] = own_count;
    owns_known = !different;
    fprintf(stderr, "Podrace PC: replay cache: %s (%u pages differ, %u addresses are this game's)\n",
            different ? "made by a game unlike this one" : "fits this game", different, own_count);
    return !different;
}

// The other parts of the run were made by games like the one that made the first, so theirs are at the same
// places.
static BOOL learn_owns(void) {
    if (!more(&store->there, &store->there_room, own_count + 1, sizeof(*store->there)))
        return FALSE;
    for (unsigned i = 0; i < own_count; ++i) {
        uint32_t page[PAGE / 4];
        unsigned size = layout[owns[i].page].size;
        if (!unpack_page(version_at(owns[i].page, 0), (BYTE *)page, size))
            return FALSE;
        store->there[i] = page[owns[i].word];
    }
    return TRUE;
}

static void swap_own(unsigned page, BYTE *data, BOOL to_file) {
    for (unsigned i = own_from ? own_from[page] : 0; own_from && i < own_from[page + 1]; ++i) {
        uint32_t *word = (uint32_t *)data + owns[i].word;
        if (*word == (to_file ? owns[i].here : store->there[i]))
            *word = to_file ? store->there[i] : owns[i].here;
    }
}

// The moments in a file of this game's own have the addresses from before its first reset.
static void learn_own(unsigned page, unsigned word, uint32_t was, uint32_t is) {
    if (!own_from && !(own_from = calloc(count + 1, sizeof(*own_from))))
        return;
    unsigned i = own_from[page];
    while (i < own_from[page + 1] && owns[i].word != word)
        ++i;
    if (i == own_from[page + 1]) {
        if (!more(&owns, &own_room, own_count + 1, sizeof(*owns)) ||
            !more(&store->there, &store->there_room, own_count + 1, sizeof(*store->there)))
            return;
        memmove(owns + i + 1, owns + i, (own_count - i) * sizeof(*owns));
        memmove(store->there + i + 1, store->there + i, (own_count - i) * sizeof(*store->there));
        store->there[i] = was;
        ++own_count;
        for (unsigned p = page + 1; p <= count; ++p)
            ++own_from[p];
    }
    owns[i] = (Own){page, word, is};
}

void replay_cache_device_reset(BOOL done) {
    static BYTE *before;
    enum { ADDRESSES = 0x10000 }; // They start here.
    for (unsigned i = 0; i < ARRAYSIZE(again); ++i)
        if (!again[i].content.data)
            again[i].step = 0; // It may only have failed because the device was lost.
    if ((!opening.frame && !own_file) || (!before && !(before = malloc((globals - arena) * PAGE))))
        return;
    for (unsigned i = arena; i < globals; ++i) {
        uint32_t *was = (uint32_t *)(before + (i - arena) * PAGE);
        if (!done) {
            memcpy(was, layout[i].ptr, layout[i].size);
            continue;
        }
        const uint32_t *is = (const uint32_t *)layout[i].ptr;
        for (unsigned w = 0; own_file && w < layout[i].size / 4; ++w)
            if (is[w] != was[w] && is[w] >= ADDRESSES && was[w] >= ADDRESSES)
                learn_own(i, w, was[w], is[w]);
        if (own_file)
            continue;
        uint32_t *first = (uint32_t *)(opening.globals + (i - arena) * PAGE);
        for (unsigned w = 0; w < layout[i].size / 4; ++w)
            if (is[w] != was[w] && first[w] == was[w])
                first[w] = is[w];
        opening.hashes[i] = pack_hash(first, layout[i].size).low;
    }
    if (!done || home->fit != FITS || own_file)
        return;
    Store *was = store;
    store = home;
    compare_opening();
    for (store = stores; store < stores + store_count; ++store)
        if (store != home && store->fit == FITS && !learn_owns())
            store->fit = DIFFERS;
    store = was;
}

// --- Writing --------------------------------------------------------------------------------------

static uint32_t *known; // The page of the file that each page of the game is, until it's written to.
static uint32_t *full;  // The last whole one of each page.
static BYTE *part;
static unsigned part_size, part_room;

typedef struct {
    uint64_t key;
    uint32_t at;
} Place;
typedef struct {
    Place *list;
    unsigned count, room;
} Places;
static Places blobs, contents;

static Place *place_of(Places *p, uint64_t key) {
    if ((p->count + 1) * 2 > p->room) {
        Places grown = {calloc(p->room ? p->room * 2 : 1 << 16, sizeof(Place)), p->count, p->room ? p->room * 2 : 1 << 16};
        if (!grown.list)
            return NULL;
        for (unsigned i = 0; i < p->room; ++i)
            if (p->list[i].at) {
                unsigned k = (unsigned)p->list[i].key & (grown.room - 1);
                while (grown.list[k].at)
                    k = (k + 1) & (grown.room - 1);
                grown.list[k] = p->list[i];
            }
        free(p->list);
        *p = grown;
    }
    unsigned k = (unsigned)key & (p->room - 1);
    while (p->list[k].at && p->list[k].key != key)
        k = (k + 1) & (p->room - 1);
    return &p->list[k];
}

static void remember(Places *p, uint64_t key, uint32_t at) {
    Place *place = place_of(p, key);
    if (place && !place->at) {
        *place = (Place){key, at};
        ++p->count;
    }
}

// Room at the end of the part, on a unit of its own.
static BYTE *extend(unsigned size, uint32_t *at) {
    unsigned from = (part_size + UNIT - 1) & ~(UNIT - 1u);
    if (!more(&part, &part_room, from + size, 1))
        return NULL;
    memset(part + part_size, 0, from - part_size);
    *at = store->end + from / UNIT;
    part_size = from + size;
    return part + from;
}

// What a page was when it was last kept whole. The same ones are needed for every moment.
static const BYTE *unpack_base(uint32_t at, unsigned size) {
    static struct {
        const Store *of;
        uint32_t at;
        BYTE data[PAGE];
    } *bases;
    enum { BASES = 4096 };
    if (!bases && !(bases = calloc(BASES, sizeof(*bases))))
        return NULL;
    unsigned slot = at * 2654435761u >> 20;
    if (bases[slot].at == at && bases[slot].of == store)
        return bases[slot].data;
    uint32_t base;
    bases[slot].at = 0;
    if (!unpack_blob(at, bases[slot].data, size, &base) || base)
        return NULL;
    bases[slot].of = store;
    bases[slot].at = at;
    return bases[slot].data;
}

static uint32_t keep_page(unsigned page, const BYTE *data, unsigned size) {
    uint64_t hash = pack_hash(data, size).low;
    if (hash == hash_zero(size))
        return ZERO_PAGE;
    // A page of another size never has the same number.
    uint64_t key = hash + size;
    Place *place = place_of(&blobs, key);
    if (place && place->at)
        return place->at;
    BYTE whole[PAGE + 64], change[PAGE + 64], different[PAGE];
    uint32_t base = full[page], at;
    unsigned best = UINT_MAX;
    const BYTE *from = base ? unpack_base(base, size) : NULL;
    if (from) {
        pack_difference(different, data, from, size);
        best = pack(different, size, change);
    }
    if (best > PAGE / 4) {
        unsigned alone = pack(data, size, whole);
        if (alone <= best + best / 4) {
            best = alone;
            base = 0;
        }
    }
    Blob *b = (Blob *)extend(sizeof(*b) + best, &at);
    if (!b)
        return 0;
    *b = (Blob){base, best, size, hash};
    memcpy(b + 1, base ? change : whole, best);
    if (!base)
        full[page] = at;
    remember(&blobs, key, at);
    return at;
}

// Sets *at to where they are, or to 0 if they are too large to keep.
static BOOL keep_content(const GraphicsContent *c, uint32_t *at) {
    *at = 0;
    if (c->size > MOST_CONTENT)
        return TRUE;
    Place *place = place_of(&contents, c->key);
    if (place && place->at) {
        *at = place->at;
        return TRUE;
    }
    unsigned was = part_size;
    Content *to = (Content *)extend(sizeof(*to) + pack_bound(c->size), at);
    if (!to)
        return FALSE;
    *to = (Content){.key = c->key, .packed = pack(c->data, c->size, (BYTE *)(to + 1)), .size = c->size,
                    .hash = pack_hash(c->data, c->size).low};
    memcpy(to->about, c->about, sizeof(to->about));
    part_size = max(was, (*at - store->end) * UNIT + sizeof(*to) + to->packed);
    remember(&contents, c->key, *at);
    return TRUE;
}

static Change *kept; // The new assets and pictures.
static unsigned kept_count, kept_room;

static BOOL keep_as(uint32_t what, const GraphicsContent *c) {
    uint32_t at;
    if (!keep_content(c, &at))
        return FALSE;
    if (!at)
        return TRUE;
    if (!more(&kept, &kept_room, kept_count + 1, sizeof(*kept)))
        return FALSE;
    kept[kept_count++] = (Change){what, at};
    return TRUE;
}

static BOOL keep_asset(unsigned asset, const GraphicsContent *c) {
    return (asset < store->asset_room && store->asset_at[asset]) || keep_as(asset, c);
}

// What the game froze since the last moment.
typedef struct {
    unsigned step;
    GraphicsContent content;
} Frozen;
static Frozen *frozen;
static unsigned frozen_count, frozen_room;

void replay_cache_freeze(unsigned step, const GraphicsContent *c) {
    BYTE *copy = writing && step > replay_cache_last() ? malloc(c->size) : NULL;
    if (!copy || !more(&frozen, &frozen_room, frozen_count + 1, sizeof(*frozen))) {
        free(copy);
        return;
    }
    Frozen *f = &frozen[frozen_count++];
    *f = (Frozen){step, *c};
    f->content.data = memcpy(copy, c->data, c->size);
}

BOOL replay_cache_frozen(unsigned step, GraphicsContent *c) {
    for (unsigned i = 0; store && store->fit == FITS && i < store->picture_count; ++i)
        if (store->pictures[i].what == step)
            return store->pictures[i].at && find_content(store->pictures[i].at, c, TRUE);
    return FALSE;
}

// The last picture from before this step.
static const Change *frozen_before(const Store *of, unsigned step) {
    const Change *last = NULL;
    for (unsigned i = 0; of->fit == FITS && i < of->picture_count; ++i)
        if (of->pictures[i].what < step && (!last || of->pictures[i].what > last->what))
            last = &of->pictures[i];
    return last;
}

// Whether the game may show something that it froze at any of these steps.
static BOOL in_view(const Store *of, unsigned from, unsigned until) {
    for (unsigned m = 0; from <= until; ++from) {
        while (m < of->moment_count && of->moments[m].frame < from)
            ++m;
        const unsigned ago = m < of->moment_count ? of->moments[m].frame - from : KNOWN;
        if (ago >= KNOWN || of->moments[m].in_view[ago / 32] >> ago % 32 & 1)
            return TRUE;
    }
    return FALSE;
}

// The first step from this one on at which the game froze something, or `last`.
static unsigned next_frozen(const Store *of, unsigned step, unsigned last) {
    for (unsigned i = 0; i < of->picture_count; ++i)
        if (of->pictures[i].what >= step)
            last = min(last, of->pictures[i].what);
    return last;
}

unsigned replay_cache_lacks(unsigned part, unsigned step) {
    const Store *of = part < store_count && stores[part].packed ? &stores[part] : NULL;
    const Change *froze = of ? frozen_before(of, step) : NULL;
    if (!froze || froze->at || made_again(of, froze->what))
        return 0;
    // The game may show it later on too, until it freezes something else.
    const unsigned until = next_frozen(of, step, max(step + 1, of->moments[of->moment_count - 1].frame));
    return in_view(of, max(froze->what + 1, step - min(step, REPLAY_REFLECTED)), until) ? froze->what : 0;
}

unsigned replay_cache_shows(unsigned from, unsigned until) {
    const Change *froze = store ? frozen_before(store, from) : NULL;
    return froze && in_view(store, from, next_frozen(store, from, until)) ? froze->what : 0;
}

static BOOL write_at(uint32_t at, const void *data, unsigned size) {
    uint64_t offset = (uint64_t)at * UNIT;
    OVERLAPPED where = {.Offset = (DWORD)offset, .OffsetHigh = (DWORD)(offset >> 32)};
    DWORD done;
    return WriteFile(store->file, data, size, &done, &where) && done == size;
}

static void stop_writing(const char *why) {
    if (writing)
        fprintf(stderr, "Podrace PC: replay cache: nothing more is added (%s)\n", why);
    writing = FALSE;
    store->given_up = TRUE;
}

// Leaves some of the disk for the player.
static BOOL disk_is_full(void) {
    static unsigned saved;
    WCHAR folder[MAX_PATH];
    ULARGE_INTEGER left;
    if (saved++ % 64)
        return FALSE;
    wcscpy_s(folder, ARRAYSIZE(folder), store->path && wcslen(store->path) < MAX_PATH ? store->path : L".\\x");
    WCHAR *name = wcsrchr(folder, L'\\');
    if (name)
        name[1] = 0;
    return GetDiskFreeSpaceExW(folder, &left, NULL, NULL) && left.QuadPart < 2ull << 30;
}

static uint32_t views[KNOWN / 32];

// Steps that this doesn't get to see count as if something was in view.
static void note_view(unsigned frame) {
    static unsigned last;
    for (last = max(last, frame - min(frame, KNOWN)); last < frame; ++last) {
        for (unsigned i = ARRAYSIZE(views); --i;)
            views[i] = views[i] << 1 | views[i - 1] >> 31;
        views[0] = views[0] << 1 | (last + 1 < frame || replay_graphics_frozen());
    }
}

static void save(unsigned frame, int flag, uint32_t hash, BOOL needed) {
    static Change *changed;
    BYTE *changes = snapshot_changes(), page[PAGE];
    if (!changes || (!changed && !(changed = malloc(count * sizeof(*changed)))))
        return;
    if (disk_is_full()) {
        stop_writing("the disk is almost full");
        return;
    }
    uint32_t at;
    part_size = 0;
    kept_count = 0;
    Part *head = (Part *)extend(sizeof(*head), &at);
    unsigned n = 0;
    // Most are as at the last moment.
    Moment last = store->moment_count ? store->moments[store->moment_count - 1] : (Moment){0};
    uint32_t mirrored = replay_graphics_mirrored(), mirror = last.mirror, exposures = last.exposures, sound = 0;
    GraphicsContent c;
    BOOL good = head && replay_graphics_keep(keep_asset);
    if (last.mirrored != mirrored)
        mirror = 0; // So if this one can't be read, the next moment tries again.
    good = good && (mirror || !replay_graphics_mirror(&c) || keep_content(&c, &mirror)) &&
           (!replay_graphics_exposures(&c) || keep_content(&c, &exposures));
    if (good && soft_sound_on()) {
        c = (GraphicsContent){0};
        c.data = replay_audio_keep(&c.size);
        c.key = pack_hash(c.data, c.size).low | 1;
        good = keep_content(&c, &sound);
    }
    unsigned assets = kept_count;
    while (frozen_count) {
        Frozen *f = &frozen[--frozen_count];
        good = good && keep_as(f->step, &f->content);
        free((void *)f->content.data);
    }
    for (unsigned i = 0; good && i < count; ++i) {
        uint32_t blob = known[i];
        if (i >= arena || changes[i] == 1) {
            const BYTE *from = layout[i].ptr;
            if (i >= arena && i < globals && own_from && own_from[i] != own_from[i + 1]) {
                from = memcpy(page, from, layout[i].size);
                swap_own(i, page, TRUE);
            }
            blob = known[i] = keep_page(i, from, layout[i].size);
            good = blob != 0;
        }
        if (blob != latest(i))
            changed[n++] = (Change){i, blob};
    }
    State *s = good ? (State *)extend(sizeof(*s) + (n + kept_count) * sizeof(Change), &at) : NULL;
    if (!s) {
        stop_writing("out of memory");
        return;
    }
    *s = (State){frame, hash, n, assets, kept_count - assets, mirrored, mirror, exposures, sound, needed ? WHY_NEEDED : 0, {0}, flag,
                 replay_audio, replay_text};
    memcpy(s->in_view, views, sizeof(views));
    memcpy(s + 1, changed, n * sizeof(Change));
    memcpy((Change *)(s + 1) + n, kept, kept_count * sizeof(Change));
    unsigned state = at, state_size = part_size - (at - store->end) * UNIT;
    extend(0, &at); // Fills up the last unit.
    head = (Part *)part;
    *head = (Part){PART, part_size / UNIT, state - store->end, state_size};
    if ((uint64_t)store->end * UNIT + part_size > 4000ull << 20) {
        stop_writing("it's full");
        return;
    }
    if (!write_at(store->end, part, part_size)) {
        stop_writing("the disk is full");
        return;
    }
    if (!add_state((const State *)(part + (state - store->end) * UNIT), state_size)) {
        stop_writing("out of memory");
        return;
    }
    store->end += part_size / UNIT;
    write_at(offsetof(Header, end) / UNIT, &(uint32_t[4]){store->end}, UNIT);
    for (unsigned i = 0; i < arena; ++i)
        if (changes[i])
            changes[i] = 2;
}

// --- Reading along --------------------------------------------------------------------------------

static void forget_index(void) {
    for (unsigned i = 0; store->versions && i < count; ++i)
        store->versions[i].count = 0;
    store->moment_count = store->picture_count = 0;
    if (store->asset_at)
        memset(store->asset_at, 0, store->asset_room * sizeof(*store->asset_at));
    store->end = FIRST;
}

static Header expected(uint32_t version) {
    unsigned size, objects;
    Header h = {.version = version, .base = (DWORD)&__ImageBase, .arena_at = (DWORD)layout[0].ptr,
                .graphics_at = (DWORD)replay_graphics_memory(&size, &objects), .pages = count, .frames = store->total_frames};
    memcpy(h.magic, magic, sizeof(h.magic));
    return h;
}

static void close_file(void) {
    close_views(store);
    store->closing = TRUE;
    if (store->opener) {
        WaitForSingleObject(store->opener, INFINITE);
        CloseHandle(store->opener);
    }
    for (unsigned i = 0; store->games && i < store->packed->files; ++i)
        if (store->games[i])
            CloseHandle(store->games[i]);
    free((void *)store->games);
    free(store->wanted);
    free(store->jobs);
    packed_close(store->packed);
    store->games = NULL;
    store->opener = NULL;
    store->closing = FALSE;
    store->wanted = store->jobs = NULL;
    store->packed = NULL;
    if (store->header)
        UnmapViewOfFile((const void *)store->header);
    if (store->file != INVALID_HANDLE_VALUE)
        CloseHandle(store->file);
    store->header = NULL;
    store->file = INVALID_HANDLE_VALUE;
}

static BOOL open_file(const WCHAR *name, BOOL write, DWORD flags) {
    store->file = CreateFileW(name, GENERIC_READ | (write ? GENERIC_WRITE : 0), FILE_SHARE_READ | (write ? 0 : FILE_SHARE_WRITE) | FILE_SHARE_DELETE,
                       NULL, write ? OPEN_ALWAYS : OPEN_EXISTING, flags, NULL);
    if (store->file == INVALID_HANDLE_VALUE)
        return FALSE;
    Header have = {0};
    DWORD got;
    BOOL read = ReadFile(store->file, &have, sizeof(have), &got, NULL) && got == sizeof(have);
    // Nothing can be added to a packed one.
    Header want = expected(!write && have.version == PACKED_VERSION ? PACKED_VERSION : VERSION);
    BOOL same = read && !memcmp(&have, &want, offsetof(Header, end)) && have.end >= FIRST;
    if (!same && write) {
        want.end = FIRST;
        SetFilePointer(store->file, 0, NULL, FILE_BEGIN);
        same = SetEndOfFile(store->file) && WriteFile(store->file, &want, sizeof(want), &got, NULL) && got == sizeof(want);
    }
    if (!same || !(store->header = map(0, sizeof(*store->header)))) {
        close_file();
        return FALSE;
    }
    writing = write;
    forget_index();
    return TRUE;
}

// With no one to read along with, this game keeps its own.
static void open_own(void) {
    WCHAR folder[MAX_PATH], name[MAX_PATH];
    close_file();
    if (use == CACHE_FILM) {
        store->given_up = TRUE;
        return;
    }
    own_file = TRUE;
    owns_known = FALSE;
    replay_graphics_started(FALSE);
    store->fit = FITS; // There is no other game's in it.
    if (own_from)
        memset(own_from, 0, (count + 1) * sizeof(*own_from));
    own_count = 0;
    BYTE *changes = snapshot_changes();
    for (unsigned i = 0; changes && i < arena; ++i) {
        known[i] = ZERO_PAGE;
        changes[i] = changes[i] != 0; // Whatever was written has to be kept from here on.
    }
    if (!changes || !GetTempPathW(ARRAYSIZE(folder), folder) || !GetTempFileNameW(folder, L"pod", 0, name) ||
        !open_file(name, TRUE, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE))
        store->given_up = TRUE;
}

// All of a packed file's index. What it's about has been looked at by then, and every part of it is as it's used.
static BOOL read_packed(void) {
    const Header h = *(const Header *)store->header;
    LARGE_INTEGER length;
    if (!h.complete || !GetFileSizeEx(store->file, &length) || (uint64_t)length.QuadPart != (uint64_t)h.end * UNIT || h.directory_size % 4 ||
        h.directory_size > MOST_DIRECTORY)
        return FALSE;
    store->end = h.end;
    const BYTE *from = look_content(h.directory, h.directory_packed);
    uint32_t *words = from ? malloc(h.directory_size + 4) : NULL;
    Worker *w = words ? take_worker() : NULL;
    BOOL good = w && pack_hash(from, h.directory_packed).low == (h.directory_hash[0] | (uint64_t)h.directory_hash[1] << 32) &&
                packed_frame(w->z, from, h.directory_packed, words, h.directory_size);
    if (w)
        leave_worker(w);
    if (!good) {
        free(words);
        return FALSE;
    }
    Packed *p = packed_open(words, h.directory_size, count, h.end);
    if (!p)
        return FALSE;
    // Until all of it is there, close_file() has nothing to forget but these.
    store->packed = p;
    store->games = calloc(p->files + 1, sizeof(*store->games));
    store->wanted = calloc(p->wholes + 1, sizeof(*store->wanted));
    store->jobs = malloc((p->packs * 2 + 1) * sizeof(*store->jobs));
    if (!store->games || !store->wanted || !store->jobs || !more(&store->moments, &store->moment_room, p->moments, sizeof(*store->moments)) ||
        !more(&store->pictures, &store->picture_room, p->pictures, sizeof(*store->pictures)))
        return FALSE;
    for (uint32_t m = 0; m < p->moments; ++m) {
        for (uint32_t i = p->change_first[m]; i < p->change_first[m + 1]; ++i) {
            Versions *v = &store->versions[p->change_page[i]];
            const uint32_t what = p->change_what[i];
            if (!more(&v->list, &v->room, v->count + 1, sizeof(*v->list)))
                return FALSE;
            Version *is = &v->list[v->count++];
            *is = (Version){m, what == PACKED_ZERO ? ZERO_PAGE : what == PACKED_CHANGED ? i * 2 + 3 : (what - PACKED_WHOLE) * 2 + 2, v->count};
            if (what == PACKED_CHANGED)
                is->whole = v->count > 1 ? is[-1].whole : 0;
        }
        for (uint32_t i = p->asset_first[m]; i < p->asset_first[m + 1]; ++i) {
            if (p->asset[i] >= 1 << 24 || !more(&store->asset_at, &store->asset_room, p->asset[i] + 1, sizeof(*store->asset_at)))
                return FALSE;
            store->asset_at[p->asset[i]] = p->asset_content[i];
        }
        State s = {0};
        const uint32_t *state = p->states + m * PACKED_STATE;
        memcpy(&s, state, offsetof(State, pages));
        memcpy(&s.mirrored, state + 2, sizeof(s) - offsetof(State, mirrored));
        if (m && s.frame <= store->moments[m - 1].frame)
            return FALSE;
        store->moments[m] = moment_of(&s);
    }
    for (uint32_t i = 0; i < p->pictures; ++i)
        store->pictures[i] = (Change){p->picture[i], p->picture_content[i]};
    store->picture_count = p->pictures;
    store->moment_count = p->moments;
    store->opener = CreateThread(NULL, 64 * 1024, open_games, store, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    return TRUE;
}

static void read_on(void) {
    uint32_t until = store->header ? store->header->end : 0;
    if (until && store->header->version == PACKED_VERSION) {
        if (!store->packed && !store->given_up && !read_packed()) {
            fprintf(stderr, "Podrace PC: replay cache: damaged\n");
            forget_index();
            store->given_up = TRUE;
        }
        return;
    }
    while (store->end < until) {
        uint32_t from = store->end;
        // look() goes by what has been read, so let it see this part.
        store->end = until;
        const Part *p = look(from, sizeof(*p));
        Part head = p ? *p : (Part){0};
        const State *s = head.magic == PART && head.units && head.units <= until - from && head.state < head.units
                             ? look(from + head.state, head.reserved)
                             : NULL;
        if (!s || !add_state(s, head.reserved)) {
            fprintf(stderr, "Podrace PC: replay cache: damaged after frame %u\n", replay_cache_last());
            store->end = from;
            store->given_up = TRUE;
            return;
        }
        store->end = from + head.units;
    }
}

BOOL replay_cache_add(const WCHAR *path, unsigned frames) {
    Store *grown = realloc(stores, (store_count + 1) * sizeof(*stores));
    if (!grown)
        return FALSE;
    stores = grown;
    stores[store_count++] = (Store){.path = path && *path ? _wcsdup(path) : NULL, .total_frames = frames,
                                    .file = INVALID_HANDLE_VALUE};
    return TRUE;
}

BOOL replay_cache_install(unsigned part, CacheUse how) {
    if (part >= store_count)
        return FALSE;
    store = home = &stores[part];
    use = how;
    replay_graphics_source(find_asset);
    return replay_graphics_install() && replay_saves_install();
}

static BOOL start(void) {
    if (layout)
        return !store->given_up || store->moment_count;
    BOOL good = make_layout() && (known = malloc(count * sizeof(*known))) && (full = calloc(count, sizeof(*full)));
    for (unsigned i = 0; good && i < store_count; ++i)
        good = (stores[i].versions = calloc(count, sizeof(*stores[i].versions))) != NULL;
    if (!good) {
        for (unsigned i = 0; i < store_count; ++i)
            stores[i].given_up = TRUE;
        return FALSE;
    }
    for (unsigned i = 0; i < count; ++i)
        known[i] = i < arena ? ZERO_PAGE : 0;
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    // A view takes 24 MiB of addresses, of which the game usually has 4 GiB, and 2 GiB if its file couldn't be
    // changed (game-start.c).
    most_views = use != CACHE_FILM && (DWORD)system.lpMaximumApplicationAddress >= 0xc0000000 ? 40 : 10;
    if (use != CACHE_PREPARE)
        crew_install();
    if (!home->path)
        open_own();
    return !store->given_up;
}

// What a later part may refer to, for a game that goes on with a file.
static void learn_places(void) {
    for (unsigned i = 0; i < count; ++i)
        for (unsigned k = 0; k < store->versions[i].count; ++k) {
            uint32_t at = store->versions[i].list[k].blob;
            const Blob *b = at == ZERO_PAGE ? NULL : look(at, sizeof(*b));
            if (!b)
                continue;
            if (!b->base)
                full[i] = at;
            remember(&blobs, b->hash + b->size, at);
        }
    for (unsigned i = 0; i < store->asset_room; ++i) {
        const Content *c = store->asset_at[i] ? look(store->asset_at[i], sizeof(*c)) : NULL;
        if (c)
            remember(&contents, c->key, store->asset_at[i]);
    }
}

static double fit_since; // When this game was found to fit.

static void follow(void) {
    static double alone_since;
    if (store->given_up || !store->path || (store == home && (own_file || (writing && store->fit == FITS))) ||
        (store != home && !owns_known))
        return;
    if (store->file == INVALID_HANDLE_VALUE && !open_file(store->path, FALSE, 0)) {
        double now = pacing_now_ms();
        if (!alone_since)
            alone_since = now;
        // The one that prepares opens it first, unless there is none.
        if (store == home && (now - alone_since > 5000 || use == CACHE_FILM)) {
            fprintf(stderr, "Podrace PC: replay cache: no other game is preparing it\n");
            open_own();
        }
        return;
    }
    read_on();
    if (store->given_up && store->header->complete) { // No one is adding to it.
        discard();
        if (store == home && !store->moment_count)
            open_own();
    }
    if (store->fit != WAITING || !store->moment_count)
        return;
    if (store != home) {
        store->fit = learn_owns() ? FITS : DIFFERS;
    } else if (opening.frame) {
        store->fit = store->moments[0].frame == opening.frame && compare_opening() ? FITS : DIFFERS;
        fit_since = pacing_now_ms();
        if (store->fit == DIFFERS) {
            // Unless a game is adding to it, it's from other graphics or an accident, and would never fit.
            if (store->header->complete && use != CACHE_FILM)
                DeleteFileW(store->path);
            open_own();
        }
    }
}

void replay_cache_poll(void) {
    static double next;
    static unsigned other;
    double now = pacing_now_ms();
    if (!layout || now < next)
        return;
    next = now + 15;
    follow();
    // The run's other parts take turns.
    other = (other + 1) % store_count;
    if (&stores[other] == store)
        return;
    Store *was = store;
    store = &stores[other];
    follow();
    store = was;
}

BOOL replay_cache_part(unsigned part) {
    if (part >= store_count || stores[part].fit != FITS || !stores[part].moment_count)
        return FALSE;
    if (store == &stores[part])
        return TRUE;
    // Nothing that is in place now is known to be in that file.
    store = &stores[part];
    memset(known, 0, count * sizeof(*known));
    replay_graphics_forget();
    return TRUE;
}

BOOL replay_cache_waiting(unsigned part) {
    const Store *other = part < store_count ? &stores[part] : NULL;
    return other && other->path && other->fit == WAITING && !other->given_up && !own_file &&
           (home->fit == WAITING || pacing_now_ms() < fit_since + 500);
}

BOOL replay_cache_has(unsigned part) {
    return part < store_count && stores[part].fit == FITS && stores[part].moment_count;
}

BOOL replay_cache_complete(void) { return store->header && store->header->complete && store->fit == FITS && store->end == store->header->end; }

void replay_cache_finish(void) {
    if (writing && store->moment_count)
        write_at(offsetof(Header, end) / UNIT, &(uint32_t[4]){store->end, TRUE}, UNIT);
}

static unsigned nearest(const Store *store, unsigned target) {
    unsigned low = 0, high = store && store->fit == FITS ? store->moment_count : 0;
    while (low < high) {
        unsigned mid = (low + high) / 2;
        if (store->moments[mid].frame <= target)
            low = mid + 1;
        else
            high = mid;
    }
    return low ? store->moments[low - 1].frame : 0;
}

unsigned replay_cache_nearest(unsigned target) { return nearest(store, target); }
BOOL replay_cache_alone(void) { return own_file; }
unsigned replay_cache_last(void) { return nearest(store, UINT_MAX); }
unsigned replay_cache_nearest_in(unsigned part, unsigned target) {
    if (!replay_cache_has(part))
        return 0;
    unsigned found = nearest(&stores[part], target);
    return found ? found : stores[part].moments[0].frame;
}

void replay_cache_step(unsigned frame, int flag, uint32_t hash, BOOL needed) {
    note_view(frame);
    if (!start() || !(needed || frame % REPLAY_CACHE_EVERY == 0))
        return;
    if ((writing && !store->given_up) || !opening.frame || use == CACHE_PREPARE)
        replay_saves_read();
    if (!opening.frame && !own_file && !note_opening(frame)) {
        store->given_up = TRUE;
        return;
    }
    if (use == CACHE_PREPARE && store->file == INVALID_HANDLE_VALUE && !store->given_up && !own_file) {
        if (!open_file(store->path, TRUE, 0)) {
            fprintf(stderr, "Podrace PC: replay cache: another game is preparing it\n");
            replay_stop_now();
        }
        read_on();
        if (!store->moment_count && !store->given_up)
            store->fit = FITS;
        else if (!store->given_up && store->moments[0].frame == frame && compare_opening()) {
            store->fit = FITS;
            learn_places();
        } else {
            // From another version, or damaged. Start over.
            store->given_up = FALSE;
            close_file();
            DeleteFileW(store->path);
            if (!open_file(store->path, TRUE, 0)) {
                store->given_up = TRUE;
                return;
            }
            store->fit = FITS;
            own_count = 0;
            memset(own_from, 0, own_from ? (count + 1) * sizeof(*own_from) : 0);
        }
    }
    replay_cache_poll();
    if (writing && !store->given_up && frame > replay_cache_last())
        save(frame, flag, hash, needed);
}

// What the threads that go to a moment share.
static struct {
    unsigned state;
    BYTE *changes;
    BOOL only_read;
    volatile LONG copied, failed;
} trip;

static PackedTrip fetched; // The pages that are needed, if the file is packed.

// Whether the game has this one in place already, so that nobody has to look at it.
static BOOL in_place(unsigned page, uint32_t blob) { return page < arena && trip.changes[page] != 1 && known[page] == blob; }

static uint32_t page_size(uint32_t page) { return layout[page].size; }

static void place_page(unsigned i, uint32_t blob, BYTE *page) {
    swap_own(i, page, FALSE);
    known[i] = blob;
    if (memcmp(layout[i].ptr, page, layout[i].size)) {
        memcpy(layout[i].ptr, page, layout[i].size);
        InterlockedIncrement(&trip.copied);
    }
    if (i < arena) {
        memcpy(snapshot_kept(i), page, PAGE);
        trip.changes[i] = 2;
    }
}

static void place_fetched(uint32_t page, uint8_t *data) { place_page(page, version_at(page, trip.state), data); }

// Many threads that each wait for a hard disk keep its arm going back and forth, which takes several times as long as
// one that reads in order. So once a read has been slow, one thread does that, and the others wait for it.
static struct {
    SRWLOCK lock;
    volatile BOOL expected, done;
} ordered;

static void order_reads(void) {
    if (ordered.done || (!ordered.expected && slowest_read < 2))
        return;
    AcquireSRWLockExclusive(&ordered.lock);
    if (!ordered.done) {
        double began = pacing_now_ms();
        static Stretches l;
        l.count = 0;
        for (unsigned i = 0; i < fetched.jobs; ++i) {
            const Pack *k = &fetched.packed->pack[fetched.job[i]];
            if (!add_stretches(&l, fetched.packed, k->at, k->size, k->run, k->runs))
                break;
        }
        // A hard disk gets to another place in the time it takes to read half a megabyte or more, and a memory card in
        // that of a few pages.
        read_in_order(store, &l, ordered.expected || slowest_read >= 5 ? 512 << 10 : 64 << 10, FALSE);
        ordered.expected = pacing_now_ms() - began > 100;
        ordered.done = TRUE;
    }
    ReleaseSRWLockExclusive(&ordered.lock);
}

static void fetch_packs(unsigned from, unsigned to) {
    Worker *w = take_worker();
    for (unsigned i = from; i < to; ++i) {
        const Pack *k = &fetched.packed->pack[fetched.job[i]];
        order_reads();
        double began = pacing_now_ms();
        const BYTE *pack = w && !trip.failed ? look(k->at, k->size) : NULL;
        for (uint32_t at = 0; pack && at < k->size; at += PAGE)
            (void)*(const volatile BYTE *)(pack + at);
        read_took(pacing_now_ms() - began);
        if (!pack || !packed_job(&fetched, i, w->z, pack, w->work, page_size, look_game, w))
            trip.failed = TRUE;
    }
    if (w)
        leave_worker(w);
}

static BOOL want_pages(void) {
    static unsigned room;
    BOOL changed = FALSE;
    if ((!fetched.place && !(fetched.place = calloc(count, sizeof(*fetched.place)))) ||
        (!fetched.want && !(fetched.want = malloc(count * sizeof(*fetched.want)))))
        return FALSE;
    fetched.packed = store->packed;
    fetched.moment = trip.state;
    fetched.wanted = store->wanted;
    fetched.job = store->jobs;
    fetched.job_step = store->jobs + store->packed->packs;
    for (unsigned i = 0; i < count; ++i) {
        const Version *v = find_version(i, trip.state);
        if (!v || v->blob == ZERO_PAGE || in_place(i, v->blob))
            continue;
        const Version *whole = v->whole ? &store->versions[i].list[v->whole - 1] : NULL;
        packed_want(&fetched, i, whole && whole->blob != ZERO_PAGE ? packed_whole(whole->blob) : UINT32_MAX, whole ? whole->state + 1 : 0);
        changed |= v != whole;
    }
    packed_plan(&fetched, changed);
    if (fetched.mixed > room) {
        if (fetched.data)
            VirtualFree(fetched.data, 0, MEM_RELEASE);
        room = min(fetched.mixed + fetched.mixed / 2, count);
        if (!(fetched.data = VirtualAlloc(NULL, room * PAGE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE))) {
            room = 0;
            return FALSE;
        }
    }
    return TRUE;
}

// Gets all the pages that the game doesn't have in place from a packed file, and puts them there unless they're only to be
// read. Those that are zeros are in no pack.
static BOOL fetch(void) {
    fetched.done = trip.only_read ? NULL : place_fetched;
    trip.failed = !want_pages();
    slowest_read = 0;
    ordered.done = FALSE;
    going = TRUE;
    if (!trip.failed) {
        share_views();
        crew_begin(fetch_packs, fetched.jobs, 1);
        crew_finish();
        sharing = FALSE;
        trip.failed |= !packed_all(&fetched);
    }
    if (trip.failed) {
        // There may not have been room for everything they looked at. One at a time needs little.
        for (unsigned i = 0; i < store_count; ++i)
            close_views(&stores[i]);
        packed_done(&fetched);
        trip.failed = !want_pages();
        if (!trip.failed) {
            fetch_packs(0, fetched.jobs);
            trip.failed |= !packed_all(&fetched);
        }
    }
    packed_done(&fetched);
    going = FALSE;
    has_gone = TRUE;
    return !trip.failed;
}

static void put_back(unsigned from, unsigned to) {
    BYTE page[PAGE];
    for (unsigned i = from; i < to; ++i) {
        uint32_t blob = version_at(i, trip.state);
        if (in_place(i, blob) || (store->packed && blob != ZERO_PAGE))
            continue;
        if (!unpack_page(blob, page, layout[i].size))
            trip.failed = TRUE;
        else if (!trip.only_read)
            place_page(i, blob, page);
    }
}

static void put_back_others(void) {
    replay_saves_restored();
    replay_graphics_restored(TRUE);
}

// FALSE if the file doesn't have it. A device that won't take it is lost, and comes here again once it's back.
static BOOL put_back_mirror(void) {
    const Moment *m = &store->moments[trip.state];
    GraphicsContent reflected;
    if (m->mirror && !find_content(m->mirror, &reflected, TRUE))
        return FALSE;
    if (m->mirror && !replay_graphics_put_mirror(m->mirrored, &reflected))
        fprintf(stderr, "Podrace PC: replay cache: can't show what frame %u reflects\n", m->frame);
    return TRUE;
}

// The first moment from there on.
static unsigned moment_from(unsigned frame) {
    unsigned low = 0, high = store && store->fit == FITS ? store->moment_count : 0;
    while (low < high) {
        unsigned mid = (low + high) / 2;
        if (store->moments[mid].frame < frame)
            low = mid + 1;
        else
            high = mid;
    }
    return low;
}

BOOL replay_cache_starts(unsigned part, unsigned after, unsigned until) {
    const Store *of = part < store_count ? &stores[part] : NULL;
    for (unsigned m = 0; of && of->fit == FITS && m < of->moment_count; ++m)
        if (of->moments[m].frame > after && of->moments[m].frame <= until && of->moments[m].why & WHY_NEEDED)
            return TRUE;
    return FALSE;
}

BOOL replay_cache_exposures(unsigned frame, GraphicsContent *c) {
    unsigned last = store->fit == FITS ? store->moment_count : 0;
    return last && find_content(store->moments[min(moment_from(frame), last - 1)].exposures, c, TRUE);
}

static BOOL shiny_at(unsigned at) { return at < store->moment_count && store->moments[at].mirrored == store->moments[at].frame; }
void replay_cache_shiny(unsigned frame, BOOL *before, BOOL *after) {
    unsigned at = moment_from(frame);
    BOOL fits = store && store->fit == FITS;
    *before = fits && at && shiny_at(at - 1);
    *after = fits && shiny_at(at);
}

BOOL replay_cache_whole(unsigned frame) {
    GraphicsContent c;
    trip.state = moment_from(frame);
    trip.changes = snapshot_changes();
    if (store->fit != FITS || trip.state == store->moment_count || !trip.changes)
        return FALSE;
    trip.failed = FALSE;
    trip.only_read = TRUE;
    if (store->packed) {
        fetch();
    } else {
        share_views();
        crew_begin(put_back, count, 64);
        crew_finish();
    }
    sharing = trip.only_read = FALSE;
    const uint32_t mirror = store->moments[trip.state].mirror;
    BOOL good = !trip.failed && (!mirror || find_content(mirror, &c, TRUE)) && replay_cache_sound(&c);
    if (!good)
        discard();
    return good;
}

BOOL replay_cache_sound(GraphicsContent *c) {
    const uint32_t at = store->moments[trip.state].sound;
    return at && find_content(at, c, TRUE);
}

uint32_t replay_cache_hash(unsigned frame) {
    unsigned at = moment_from(frame);
    return store && at < store->moment_count && store->moments[at].frame == frame ? store->moments[at].hash : 0;
}

BOOL replay_cache_load(unsigned frame, int *flag) {
    unsigned state = moment_from(frame);
    BYTE *changes = snapshot_changes();
    if (store->fit != FITS || state == store->moment_count || store->moments[state].frame != frame || !changes)
        return FALSE;
    double began = pacing_now_ms();
    trip.state = state;
    trip.changes = changes;
    trip.copied = trip.failed = 0;
    replay_saves_restoring();
    BOOL fetchable = !store->packed || fetch();
    share_views();
    crew_begin(put_back, globals, 64);
    put_back(globals, count);
    BOOL others = fetchable && !trip.failed, mirror = FALSE;
    if (others) {
        put_back_others();
        if (!store->packed)
            mirror = put_back_mirror();
    }
    crew_finish();
    sharing = FALSE;
    if (others && store->packed)
        mirror = put_back_mirror(); // The crew can help with that. It's done with the pages by now.
    // There may not have been room for everything they looked at. One at a time needs little.
    for (unsigned i = 0; (trip.failed || !mirror) && i < store_count; ++i)
        close_views(&stores[i]);
    if (trip.failed) {
        trip.failed = FALSE;
        put_back(0, count);
    }
    if (!others && fetchable && !trip.failed)
        put_back_others();
    if (!fetchable || trip.failed || (!mirror && !put_back_mirror())) {
        // Part of it is in place already, so there is no way back from here.
        fprintf(stderr, "Podrace PC: replay cache: can't read frame %u\n", frame);
        discard();
        replay_start_again();
    }
    snapshot_put_back();
    *flag = store->moments[state].flag;
    replay_audio = store->moments[state].audio;
    replay_text = store->moments[state].text;
    fprintf(stderr, "Podrace PC: restored frame %u (%ld pages in %.1f ms, up to frame %u of %u is ready, %u MiB)\n",
            frame, trip.copied, pacing_now_ms() - began, replay_cache_last(), store->total_frames, store->end / (1048576 / UNIT));
    return TRUE;
}

// Also for one that the file has from an earlier game. This one goes on from there, so it has to make the same things.
BOOL replay_cache_due(unsigned frame) {
    return writing && !store->given_up && frame % REPLAY_CACHE_EVERY == 0;
}

BOOL replay_cache_ahead(double ms) {
    return store && replay_graphics_ahead(store->fit == FITS && !writing ? store->asset_room : 0, ms);
}

void replay_cache_undone(void) {
    BYTE *changes = writing ? snapshot_changes() : NULL;
    for (unsigned i = 0; changes && layout && i < arena; ++i)
        changes[i] = changes[i] != 0;
}

unsigned replay_cache_first(void) { return store && store->fit == FITS && store->moment_count ? store->moments[0].frame : 0; }
