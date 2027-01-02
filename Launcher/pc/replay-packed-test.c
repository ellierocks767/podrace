// SPDX-License-Identifier: GPL-2.0-or-later
// cc -O2 -Wall -Wextra -Werror -fsanitize=address,undefined pc/replay-packed-test.c -o /tmp/t && /tmp/t
// Goes to moments of the file in testdata/jumps, which is made up and which the launcher's tests have packed. Each
// moment says what the hash of all pages is there.
#undef NDEBUG
#include "replay-packed.h"
#include <assert.h>
#include <stdio.h>

enum { PAGES = 200, MOMENTS = 70, MADE_AGAIN = 7, HASH = 1, MIRROR = 3, SOUND = 5 };
static uint8_t *file, *room, work[PACKED_PAGES * PACKED_PAGE], now[PAGES * PACKED_PAGE];
static uint32_t file_size, room_size;
static ZSTD_DCtx *z;

static uint8_t *load(const char *name, uint32_t *size) {
    char path[1024];
    const char *slash = strrchr(__FILE__, '/');
    snprintf(path, sizeof(path), "%.*s/../testdata/jumps/%s", slash ? (int)(slash - __FILE__) : 1, slash ? __FILE__ : ".", name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    *size = (uint32_t)ftell(f);
    rewind(f);
    uint8_t *data = malloc(*size);
    assert(fread(data, 1, *size, f) == *size);
    fclose(f);
    return data;
}

static uint32_t word(unsigned i) {
    uint32_t v;
    memcpy(&v, file + i * 4, 4);
    return v;
}

static Packed *open_directory(unsigned cut, int flip) {
    uint32_t at = word(10) * 16, packed = word(11), size = word(12);
    uint32_t *words = malloc(size);
    assert(pack_hash(file + at, packed).low == (word(13) | (uint64_t)word(14) << 32));
    assert(packed_frame(z, file + at, packed, words, size));
    if (flip >= 0)
        words[flip] ^= 1u << flip % 32;
    return packed_open(words, size - cut, PAGES, word(8));
}

static const uint8_t *look(void *about, uint32_t which, uint32_t offset, uint32_t size) {
    const Packed *p = about;
    assert(which == 0 && !strcmp(p->names[0], "lego_data/Levels/room.nup") && p->sizes[0] == room_size);
    return room && offset <= room_size && size <= room_size - offset ? room + offset : NULL;
}

static uint32_t size_of(uint32_t page) { return page < PAGES ? PACKED_PAGE : 0; }

static void done(uint32_t page, uint8_t *data) { memcpy(now + page * PACKED_PAGE, data, PACKED_PAGE); }

// Has all pages as they are at `to`. Returns how many jobs that took, or 0 if one of them failed.
static uint32_t go(Packed *p, uint32_t to, int backwards) {
    static uint32_t place[PAGES], jobs[10000], steps[10000];
    static PackedWant want[PAGES];
    static uint8_t data[PAGES * PACKED_PAGE];
    uint32_t *wanted = calloc(p->wholes + 1, 4);
    PackedTrip t = {.packed = p, .moment = to, .want = want, .place = place, .wanted = wanted, .job = jobs, .job_step = steps, .data = data, .done = done};
    uint32_t what[PAGES] = {0}, whole[PAGES], since[PAGES] = {0};
    memset(whole, 255, sizeof(whole));
    for (uint32_t m = 0; m <= to; ++m)
        for (uint32_t i = p->change_first[m]; i < p->change_first[m + 1]; ++i) {
            uint32_t page = p->change_page[i];
            what[page] = p->change_what[i];
            if (what[page] != PACKED_CHANGED) {
                whole[page] = what[page] == PACKED_ZERO ? UINT32_MAX : what[page] - PACKED_WHOLE;
                since[page] = m + 1;
            }
        }
    int changed = 0, good = 1;
    for (uint32_t i = 0; i < PAGES; ++i)
        if (what[i] != PACKED_ZERO) {
            packed_want(&t, i, whole[i], since[i]);
            changed |= what[i] == PACKED_CHANGED;
        }
    packed_plan(&t, changed);
    memset(now, 0, sizeof(now));
    for (uint32_t i = 0; good && i < t.jobs; ++i) {
        uint32_t job = backwards ? t.jobs - 1 - i : i;
        const Pack *k = &p->pack[t.job[job]];
        uint8_t *exact = malloc(k->size); // So that reading past its end is caught.
        memcpy(exact, file + k->at * 16, k->size);
        good = packed_job(&t, job, z, exact, work, size_of, look, p);
        free(exact);
    }
    if (good)
        good = packed_all(&t);
    uint32_t count = t.jobs;
    packed_done(&t);
    for (uint32_t i = 0; i < PAGES; ++i)
        assert(!place[i]);
    free(wanted);
    return good ? count + 1 : 0;
}

static void contents(const Packed *p) {
    unsigned pictures = 0, referred = 0;
    for (uint32_t i = 0; i < p->contents; ++i) {
        const PackedContent *c = &p->content[i];
        uint8_t *out = malloc(c->size + 1), *exact = malloc(c->packed);
        memcpy(exact, file + c->at * 16, c->packed);
        for (uint32_t strip = packed_strips(c); strip--;) // In any order.
            assert(packed_content(c, strip, z, exact, work, out));
        assert(packed_refer(p, c->run, c->runs, out, c->size, look, (void *)p));
        assert(pack_hash(out, c->size).low == c->hash);
        pictures += c->row != 0;
        referred += c->runs != 0;
        free(exact);
        free(out);
    }
    assert(pictures > 10 && referred > 5);
}

int main(void) {
    z = ZSTD_createDCtx();
    file = load("run.packed", &file_size);
    room = load("lego_data/Levels/room.nup", &room_size);
    assert(!memcmp(file, "PODRSEEK", 8) && word(2) == PACKED_VERSION && word(8) * 16 == file_size && word(9) == 1 && word(6) == PAGES);
    Packed *p = open_directory(0, -1);
    assert(p && p->moments == MOMENTS && p->files == 1);
    for (uint32_t m = 0; m < MOMENTS; ++m)
        for (int backwards = 0; backwards < 2; ++backwards) {
            uint32_t jobs = go(p, m, backwards);
            assert(jobs);
            assert((uint32_t)pack_hash(now, sizeof(now)).low == p->states[m * PACKED_STATE + HASH]);
            assert(p->states[m * PACKED_STATE + SOUND] <= p->contents && p->states[m * PACKED_STATE + MIRROR] <= p->contents);
        }
    contents(p);
    // What shows a picture that isn't there says which it is.
    unsigned none = 0, shown = 0;
    for (uint32_t i = 0; i < p->pictures; ++i)
        none += !p->picture_content[i];
    for (uint32_t i = 0; i < p->assets; ++i)
        if (p->asset_content[i] > p->contents) {
            assert(!p->picture_content[p->asset_content[i] - p->contents - 1]);
            ++shown;
        }
    assert(none == MADE_AGAIN && shown == MADE_AGAIN - 1 && p->pictures > MADE_AGAIN); // Two of them are the same.

    // A game file that is another one now, or gone. No page of it may be taken for the right one.
    unsigned refused = 0;
    for (uint32_t at = 0; at < room_size; at += 997) {
        room[at] ^= 1;
        if (!go(p, MOMENTS - 1, 0))
            ++refused;
        else
            assert((uint32_t)pack_hash(now, sizeof(now)).low == p->states[(MOMENTS - 1) * PACKED_STATE + HASH]);
        room[at] ^= 1;
    }
    assert(refused > 20);
    uint8_t *kept = room;
    room = NULL;
    assert(!go(p, MOMENTS - 1, 0));
    room = kept;
    // So with the file itself.
    for (uint32_t i = 0; i < p->packs; i += 3) {
        uint8_t *byte = file + p->pack[i].at * 16 + p->pack[i].size / 2;
        *byte ^= 4;
        for (uint32_t m = 0; m < MOMENTS; m += 23)
            if (go(p, m, 0))
                assert((uint32_t)pack_hash(now, sizeof(now)).low == p->states[m * PACKED_STATE + HASH]);
        *byte ^= 4;
    }
    packed_close(p);

    // Whatever a directory says, nothing outside of it or of the file is read.
    unsigned made = 0;
    for (unsigned i = 0; i < word(12) / 4; i += i < 400 ? 1 : 41)
        if ((p = open_directory(0, (int)i))) {
            ++made;
            for (uint32_t j = 0; j < p->packs; ++j)
                assert(p->pack[j].at * 16ull + p->pack[j].size <= file_size);
            packed_close(p);
        }
    for (unsigned cut = 4; cut < 400; cut += 4)
        assert(!open_directory(cut, -1));
    printf("replay-packed: ok (%u changed directories still made sense)\n", made);
}
