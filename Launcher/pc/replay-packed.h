// SPDX-License-Identifier: GPL-2.0-or-later
// Reads a file of moments that the launcher has packed (jump_pack.rs), an eighth as large as what replay-cache.c
// writes. What the game's own files have is only referred to, and a page that changes is kept as the difference from
// what it was at the moment before. Nothing here knows of Windows, so that replay-packed-test.c runs anywhere.
//
// After a header like the other kind's come packs, each on a unit of 16 bytes, and then the directory. Both are zstd.
// - A pack of whole pages has up to 64 that are new at one moment. Where a run covers it, it's XORed with a game file.
// - A step has the pages that are changed at one moment, in packs of up to 64. Each is XORed with what that page was at
//   the moment before. At every 32nd moment, a key, it has all pages that aren't a whole one then, XORed with the
//   last whole one they were.
// So a page is its last whole one, XORed with what it has in the last key and in each step since.
// - Contents are textures, buffers, pictures and sounds. One with a `row` is a picture of 32 bits a pixel, in strips of
//   64 rows with a frame each, in which every byte is what it differs from a guess by its neighbours.
// The directory is columns of 32-bit words, in the order that packed_open() takes them.
#pragma once
#include "replay-pack.h"
#include "unzstd.h"
#include <stdlib.h>

enum {
    PACKED_VERSION = 9,
    PACKED_PAGE = 4096,
    PACKED_PAGES = 64,
    PACKED_KEY = 32,
    PACKED_BLOCK = 256, // What a run counts in.
    PACKED_ROWS = 64,
    PACKED_READ = 64 * 1024, // The most of a game file that is asked for at once.
    PACKED_STATE = 48, // Words of a State, without its three counts.
    PACKED_CONTENT = 14,
    PACKED_COUNTS = 10,
};

typedef struct {
    uint32_t start, length, file, offset; // The first two in blocks of the pack or content.
} PackedRun;

typedef struct {
    uint32_t at, size, pages;
    uint32_t first; // Of a pack of whole pages, its first. Of a step, its first place in step_pages.
    uint32_t run, runs;
    uint64_t hash; // Of what is in the file.
    int step;
} Pack;

typedef struct {
    uint64_t key, hash;
    uint32_t size, about[5], at, packed, row, run, runs;
} PackedContent;

typedef struct {
    uint32_t *words; // The directory. Some of what follows is in it.
    uint32_t files, packs, wholes, runs, contents, moments, changes, assets, pictures;
    const char **names;
    const uint32_t *sizes; // Of the files.
    Pack *pack;
    uint64_t *whole_hash;
    uint32_t *whole_pack;
    PackedRun *run;
    PackedContent *content;
    uint32_t *states;                                                // PACKED_STATE for each moment.
    uint32_t *change_first, *asset_first, *picture_first;            // For each moment, and one more.
    const uint32_t *change_page, *asset, *picture;
    uint32_t *change_what;                                           // See PACKED_ZERO.
    uint32_t *asset_content, *picture_content;                       // These count from 1. See packed_open().
    uint32_t *step_first, *step_pack;                                // For each moment, and one more.
    uint16_t *step_pages;
} Packed;

// What a page has become: one of these, or 2 more than the number of a whole one.
enum { PACKED_ZERO, PACKED_CHANGED, PACKED_WHOLE };

static inline void packed_close(Packed *p) {
    if (!p)
        return;
    void *all[] = {p->words, p->names, p->pack, p->whole_hash, p->whole_pack, p->run, p->content, p->states, p->change_first,
                   p->asset_first, p->picture_first, p->change_what, p->asset_content, p->picture_content, p->step_first,
                   p->step_pack, p->step_pages, p};
    for (unsigned i = 0; i < sizeof(all) / sizeof(*all); ++i)
        free(all[i]);
}

static inline uint64_t packed_long(const uint32_t *low, const uint32_t *high, uint32_t i) { return low[i] | (uint64_t)high[i] << 32; }

// Turns how many each has into where each one's begin, and sets *total. `first` has room for one more.
static inline void packed_sum(uint32_t *first, const uint32_t *counts, uint32_t n, uint64_t *total) {
    uint64_t sum = 0;
    for (uint32_t i = 0; i < n; ++i) {
        first[i] = (uint32_t)sum;
        sum += counts[i];
    }
    first[n] = (uint32_t)sum;
    *total = sum;
}

// What pages have become. A whole one that is new is written as such, and one from before by how far back it is.
static inline int packed_whats(uint32_t *out, const uint32_t *in, uint32_t n, uint32_t wholes) {
    uint32_t next = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t back = in[i] - PACKED_WHOLE;
        if (in[i] < PACKED_WHOLE)
            out[i] = in[i];
        else if (back > next || (!back && next == wholes))
            return 0;
        else
            out[i] = PACKED_WHOLE + (back ? next - back : next++);
    }
    return next == wholes;
}

// Each is what it's more than the one before.
static inline int packed_numbers(uint32_t *out, const uint32_t *in, uint32_t n, uint32_t least, uint32_t most) {
    for (uint32_t i = 0, last = 0; i < n; ++i) {
        out[i] = last += in[i];
        if (last < least || last > most)
            return 0;
    }
    return 1;
}

// The pages of each step, which follow from the changes.
static inline int packed_steps(Packed *p, uint32_t pages) {
    uint8_t *changed = calloc(pages, 1);
    uint64_t room = 0, n = 0;
    int good = changed != NULL;
    for (uint32_t pass = 0; good && pass < 2; ++pass) {
        uint32_t pack = 0;
        memset(changed, 0, pages);
        n = 0;
        for (uint32_t m = 0; good && m < p->moments; ++m) {
            uint64_t from = n;
            uint32_t last = 0;
            for (uint32_t i = p->change_first[m]; good && i < p->change_first[m + 1]; ++i) {
                uint32_t page = p->change_page[i];
                good = page < pages && (i == p->change_first[m] || page > last);
                if (!good)
                    break;
                last = page;
                changed[page] = p->change_what[i] == PACKED_CHANGED;
                if (changed[page] && m % PACKED_KEY) {
                    if (pass)
                        p->step_pages[n] = (uint16_t)page;
                    ++n;
                }
            }
            for (uint32_t i = 0; m % PACKED_KEY == 0 && i < pages; ++i)
                if (changed[i]) {
                    if (pass)
                        p->step_pages[n] = (uint16_t)i;
                    ++n;
                }
            if (!pass)
                continue;
            while (pack < p->packs && !p->pack[pack].step)
                ++pack; // Those of this moment's whole pages.
            p->step_first[m] = (uint32_t)from;
            p->step_pack[m] = pack;
            for (uint64_t at = from; good && at < n; at += PACKED_PAGES, ++pack) {
                good = pack < p->packs && p->pack[pack].step &&
                       p->pack[pack].pages == (n - at < PACKED_PAGES ? n - at : PACKED_PAGES);
                if (good)
                    p->pack[pack].first = (uint32_t)at;
            }
        }
        if (pass)
            good = good && n == room && pack == p->packs;
        else if (good)
            good = (p->step_pages = malloc((n + 1) * sizeof(*p->step_pages))) != NULL;
        if (pass && good)
            p->step_first[p->moments] = (uint32_t)n, p->step_pack[p->moments] = pack;
        room = n;
    }
    free(changed);
    return good;
}

// From the directory, which this frees. NULL if it makes no sense. `pages`: of the game, each of which has a number.
static inline Packed *packed_open(uint32_t *words, uint32_t size, uint32_t pages, uint32_t end) {
    Packed *p = calloc(1, sizeof(*p));
    uint32_t left = size / 4;
    if (!p) {
        free(words);
        return NULL;
    }
    p->words = words;
    if (pages > 65536 || left < PACKED_COUNTS)
        goto bad;
    const uint32_t *at = words + PACKED_COUNTS;
    left -= PACKED_COUNTS;
#define TAKE(n)                                                                                                                \
    ({                                                                                                                         \
        uint64_t words_ = (n);                                                                                                 \
        const uint32_t *from_ = at;                                                                                            \
        if (words_ > left)                                                                                                     \
            goto bad;                                                                                                          \
        at += words_;                                                                                                          \
        left -= (uint32_t)words_;                                                                                              \
        from_;                                                                                                                 \
    })
#define MAKE(to, n)                                                                                                            \
    do {                                                                                                                       \
        if (!((to) = calloc((size_t)(n) + 1, sizeof(*(to)))))                                                                  \
            goto bad;                                                                                                          \
    } while (0)
    // The files come first, as the launcher looks at no more than those to see whether one has changed.
    p->files = words[0];
    uint32_t bytes = words[1];
    p->packs = words[2], p->wholes = words[3], p->runs = words[4], p->contents = words[5], p->moments = words[6];
    p->changes = words[7], p->assets = words[8], p->pictures = words[9];
    // Each of these has at least a word, so none is more than there are. That also bounds what is allocated.
    for (unsigned i = 0; i < PACKED_COUNTS; ++i)
        if (words[i] > size)
            goto bad;
    const uint32_t *lengths = TAKE(p->files);
    p->sizes = TAKE(p->files);
    TAKE(2ull * p->files); // When each was written.
    const char *name = (const char *)TAKE((bytes + 3ull) / 4);
    MAKE(p->names, p->files);
    for (uint32_t i = 0, from = 0; i < p->files; ++i) {
        if (!lengths[i] || lengths[i] > bytes - from || name[from + lengths[i] - 1])
            goto bad;
        p->names[i] = name + from;
        from += lengths[i];
    }
    const uint32_t *pack = TAKE(7ull * p->packs), *hash = TAKE(2ull * p->wholes), *content = TAKE((uint64_t)PACKED_CONTENT * p->contents);
    const uint32_t *run = TAKE(4ull * p->runs), *state = TAKE((uint64_t)PACKED_STATE * p->moments), *counts = TAKE(3ull * p->moments);
    p->change_page = TAKE(p->changes);
    const uint32_t *what = TAKE(p->changes);
    p->asset = TAKE(p->assets);
    const uint32_t *asset = TAKE(p->assets);
    p->picture = TAKE(p->pictures);
    const uint32_t *picture = TAKE(p->pictures);
    MAKE(p->pack, p->packs);
    MAKE(p->whole_hash, p->wholes);
    MAKE(p->whole_pack, p->wholes);
    MAKE(p->content, p->contents);
    MAKE(p->run, p->runs);
    MAKE(p->states, (uint64_t)PACKED_STATE * p->moments);
    MAKE(p->change_first, p->moments + 1);
    MAKE(p->asset_first, p->moments + 1);
    MAKE(p->picture_first, p->moments + 1);
    MAKE(p->change_what, p->changes);
    MAKE(p->asset_content, p->assets);
    MAKE(p->picture_content, p->pictures);
    MAKE(p->step_first, p->moments + 1);
    MAKE(p->step_pack, p->moments + 1);

    uint32_t runs = 0, whole = 0;
    for (uint32_t i = 0, n = p->packs; i < n; ++i) {
        Pack *k = &p->pack[i];
        int step = pack[3 * n + i] != 0; // packed_steps() finds out what it has.
        *k = (Pack){pack[i], pack[n + i], pack[2 * n + i], whole, runs, pack[4 * n + i],
                    packed_long(pack + 5 * n, pack + 6 * n, i), step};
        if (!k->pages || k->pages > PACKED_PAGES || k->at > end || k->size > (uint64_t)(end - k->at) * 16 || k->runs > p->runs - runs ||
            (!step && k->pages > p->wholes - whole))
            goto bad;
        for (uint32_t j = 0; !step && j < k->pages; ++j)
            p->whole_pack[whole++] = i;
        runs += k->runs;
    }
    for (uint32_t i = 0; i < p->wholes; ++i)
        p->whole_hash[i] = packed_long(hash, hash + p->wholes, i);
    for (uint32_t i = 0, n = p->contents; i < n; ++i) {
        const uint32_t *c = content + i;
        p->content[i] = (PackedContent){packed_long(c, c + n, 0), packed_long(c + 2 * n, c + 3 * n, 0), c[4 * n],
                                        {c[5 * n], c[6 * n], c[7 * n], c[8 * n], c[9 * n]}, c[10 * n], c[11 * n], c[12 * n], runs, c[13 * n]};
        const PackedContent *k = &p->content[i];
        if (k->at > end || k->packed > (uint64_t)(end - k->at) * 16 || k->runs > p->runs - runs || k->size > 1u << 27 ||
            (k->row && (k->row % 4 || k->row > 2048 || !k->size || k->size % k->row)))
            goto bad;
        runs += k->runs;
    }
    if (whole != p->wholes || runs != p->runs)
        goto bad;
    uint32_t before = 0, file = 0, offset = 0;
    for (uint32_t i = 0, n = p->runs, owner = 0; i < n; ++i) {
        // Each owner's runs count from its start, and a run goes on in the file from where the one before ended, unless it says so.
        while (owner < p->packs + p->contents &&
               i >= (owner < p->packs ? p->pack[owner].run + p->pack[owner].runs
                                      : p->content[owner - p->packs].run + p->content[owner - p->packs].runs))
            ++owner, before = 0;
        uint32_t size_ = owner < p->packs ? p->pack[owner].pages * PACKED_PAGE : p->content[owner - p->packs].size;
        PackedRun *r = &p->run[i];
        file += run[2 * n + i];
        *r = (PackedRun){before + run[i], run[n + i], file, offset + run[3 * n + i]};
        uint32_t blocks = (size_ + PACKED_BLOCK - 1) / PACKED_BLOCK;
        if (r->file >= p->files || r->start > blocks || !r->length || r->length > blocks - r->start)
            goto bad;
        before = r->start + r->length;
        offset = r->offset + r->length * PACKED_BLOCK;
        uint32_t last = before * PACKED_BLOCK < size_ ? before * PACKED_BLOCK : size_;
        if (r->offset > p->sizes[file] || last - r->start * PACKED_BLOCK > p->sizes[file] - r->offset)
            goto bad;
    }
    for (uint32_t w = 0; w < PACKED_STATE; ++w)
        for (uint32_t i = 0; i < p->moments; ++i)
            p->states[i * PACKED_STATE + w] = state[w * p->moments + i] ^ (i ? p->states[(i - 1) * PACKED_STATE + w] : 0);
    uint64_t changes, assets, pictures;
    packed_sum(p->change_first, counts, p->moments, &changes);
    packed_sum(p->asset_first, counts + p->moments, p->moments, &assets);
    packed_sum(p->picture_first, counts + 2 * p->moments, p->moments, &pictures);
    if (left || changes != p->changes || assets != p->assets || pictures != p->pictures ||
        !packed_whats(p->change_what, what, p->changes, p->wholes) || !packed_numbers(p->asset_content, asset, p->assets, 1, p->contents + p->pictures) ||
        !packed_numbers(p->picture_content, picture, p->pictures, 0, p->contents) || !packed_steps(p, pages))
        goto bad;
    return p;
bad:
    packed_close(p);
    return NULL;
#undef TAKE
#undef MAKE
}

// --- Unpacking ------------------------------------------------------------------------------------

static inline int packed_frame(ZSTD_DCtx *z, const void *in, uint32_t size, void *out, uint32_t room) {
    return ZSTD_decompressDCtx(z, out, room, in, size) == room;
}

static inline void packed_xor(uint8_t *to, const uint8_t *with, uint32_t size) { pack_difference(to, to, with, size); }

// Part of a game file, or NULL if it isn't there. It lasts until the next one is asked for.
typedef const uint8_t *(*PackedFile)(void *about, uint32_t file, uint32_t offset, uint32_t size);

// Puts what the game's files have into `data`, which is `size` bytes.
static inline int packed_refer(const Packed *p, uint32_t run, uint32_t runs, uint8_t *data, uint32_t size, PackedFile look, void *about) {
    for (const PackedRun *r = p->run + run; runs--; ++r) {
        uint32_t from = r->start * PACKED_BLOCK, length = r->length * PACKED_BLOCK;
        if (length > size - from)
            length = size - from;
        for (uint32_t done = 0, part; done < length; done += part) {
            part = length - done < PACKED_READ ? length - done : PACKED_READ;
            const uint8_t *there = look(about, r->file, r->offset + done, part);
            if (!there)
                return 0;
            packed_xor(data + from + done, there, part);
        }
    }
    return 1;
}

static inline uint8_t packed_guess(uint8_t left, uint8_t above, uint8_t corner) {
    uint8_t low = left < above ? left : above, high = left < above ? above : left;
    return corner >= high ? low : corner <= low ? high : (uint8_t)(left + above - corner);
}

// A strip's bytes are by channel, and blue and red are what they differ from green by. `work` has room for one strip.
static inline void packed_strip(const uint8_t *in, uint8_t *work, uint8_t *out, uint32_t row, uint32_t rows) {
    const uint32_t width = row / 4, all = width * rows;
    for (unsigned channel = 0; channel < 4; ++channel) {
        const uint8_t *from = in + channel * all;
        uint8_t *to = work + channel * all;
        uint8_t left = 0;
        for (uint32_t x = 0; x < width; ++x)
            to[x] = left = (uint8_t)(from[x] + left); // Nothing is above, so the guess is the one to the left.
        for (uint32_t y = 1; y < rows; ++y) {
            const uint8_t *above = to + (y - 1) * width;
            uint8_t *line = to + y * width, corner = 0;
            from += width;
            left = 0;
            for (uint32_t x = 0; x < width; ++x) {
                left = (uint8_t)(from[x] + packed_guess(left, above[x], corner));
                corner = above[x];
                line[x] = left;
            }
        }
    }
    const uint8_t *blue = work, *green = work + all, *red = work + 2 * all, *alpha = work + 3 * all;
    for (uint32_t i = 0; i < all; ++i) {
        out[i * 4] = (uint8_t)(blue[i] + green[i]);
        out[i * 4 + 1] = green[i];
        out[i * 4 + 2] = (uint8_t)(red[i] + green[i]);
        out[i * 4 + 3] = alpha[i];
    }
}

static inline uint32_t packed_strips(const PackedContent *c) { return c->row ? (c->size / c->row + PACKED_ROWS - 1) / PACKED_ROWS : 1; }

// One strip of a picture, or all of another content. `work`: room for two strips, for a picture.
static inline int packed_content(const PackedContent *c, uint32_t strip, ZSTD_DCtx *z, const uint8_t *in, uint8_t *work, uint8_t *out) {
    if (!c->row)
        return packed_frame(z, in, c->packed, out, c->size);
    uint32_t left = c->packed, most = c->row * PACKED_ROWS, from = strip * most, size = c->size - from < most ? c->size - from : most;
    for (uint32_t i = 0;; ++i) {
        size_t frame = ZSTD_findFrameCompressedSize(in, left);
        if (ZSTD_isError(frame))
            return 0;
        if (i == strip) {
            if (!packed_frame(z, in, (uint32_t)frame, work, size))
                return 0;
            packed_strip(work, work + most, out + from, c->row, size / c->row);
            return 1;
        }
        in += frame;
        left -= (uint32_t)frame;
    }
}

// --- Going to a moment ----------------------------------------------------------------------------

// What it takes to have some pages as they are at a moment. Each job is a pack, and they can be done in any order and by
// several threads, as all they do is XOR. The thread that adds the last part of a page calls
// `done`, which may write to it, as it's still at hand.
typedef struct {
    uint32_t page, whole, since; // The whole one it goes by, or UINT32_MAX for zeros, and the first moment after it became that.
    uint32_t next;               // Another that goes by the same, one past its place, or 0.
    uint32_t at;                 // Which of the pages that are put together it is, or UINT32_MAX if that whole one is all of it.
    volatile uint32_t left;      // How many parts are still to come. It changes for who has `busy`.
    volatile uint32_t busy, begun;
} PackedWant;
typedef struct {
    const Packed *packed;
    uint32_t moment, wants, jobs, mixed; // `mixed`: how many pages have to be put together.
    PackedWant *want;
    uint32_t *place;     // For each of the game's pages, one past its place in `want`, or 0.
    uint32_t *wanted;    // For each whole one, the same.
    uint32_t *job;       // Which pack.
    uint32_t *job_step;  // The moment that a step is of.
    uint8_t *data;       // Room for the mixed ones.
    void (*done)(uint32_t page, uint8_t *data); // Or NULL.
} PackedTrip;

static inline void packed_want(PackedTrip *t, uint32_t page, uint32_t whole, uint32_t since) {
    PackedWant *w = &t->want[t->wants++];
    *w = (PackedWant){page, whole, since, 0, UINT32_MAX, whole != UINT32_MAX, 0, 0};
    t->place[page] = t->wants;
    if (whole != UINT32_MAX) {
        w->next = t->wanted[whole];
        t->wanted[whole] = t->wants;
    }
}

// Lists the jobs, once all that is wanted is known, and how many pages it takes to put together. `changed`: whether any
// of it isn't a whole one.
static inline void packed_plan(PackedTrip *t, int changed) {
    const Packed *p = t->packed;
    t->jobs = 0;
    for (uint32_t i = 0; i < p->packs; ++i) {
        const Pack *k = &p->pack[i];
        for (uint32_t j = 0; !k->step && j < k->pages; ++j)
            if (t->wanted[k->first + j]) {
                t->job_step[t->jobs] = UINT32_MAX;
                t->job[t->jobs++] = i;
                break;
            }
    }
    for (uint32_t m = t->moment / PACKED_KEY * PACKED_KEY; changed && m <= t->moment; ++m)
        for (uint32_t i = p->step_first[m], pack = p->step_pack[m]; i < p->step_first[m + 1]; i += PACKED_PAGES, ++pack) {
            uint32_t wanted = 0;
            for (uint32_t j = i; j < i + PACKED_PAGES && j < p->step_first[m + 1]; ++j) {
                uint32_t place = t->place[p->step_pages[j]];
                if (place && t->want[place - 1].since <= m)
                    ++wanted, ++t->want[place - 1].left;
            }
            if (wanted) {
                t->job_step[t->jobs] = m;
                t->job[t->jobs++] = pack;
            }
        }
    t->mixed = 0;
    for (uint32_t i = 0; i < t->wants; ++i)
        if (t->want[i].whole == UINT32_MAX || t->want[i].left > 1 || t->want[i].next)
            t->want[i].at = t->mixed++;
}

static inline void packed_add(PackedTrip *t, PackedWant *w, const uint8_t *data) {
    while (__atomic_exchange_n(&w->busy, 1, __ATOMIC_ACQUIRE))
        _mm_pause();
    uint8_t *to = t->data + (size_t)w->at * PACKED_PAGE;
    if (w->begun)
        packed_xor(to, data, PACKED_PAGE);
    else
        memcpy(to, data, PACKED_PAGE);
    w->begun = 1;
    uint32_t left = --w->left;
    __atomic_store_n(&w->busy, 0, __ATOMIC_RELEASE);
    if (!left && t->done)
        t->done(w->page, to);
}

// `in`: that pack, as it is in the file. `work`: room for PACKED_PAGES. `size_of`: how large each of the game's pages is.
static inline int packed_job(PackedTrip *t, uint32_t job, ZSTD_DCtx *z, const uint8_t *in, uint8_t *work, uint32_t (*size_of)(uint32_t page),
                             PackedFile look, void *about) {
    const Packed *p = t->packed;
    const Pack *k = &p->pack[t->job[job]];
    uint32_t step = t->job_step[job];
    if (pack_hash(in, k->size).low != k->hash || !packed_frame(z, in, k->size, work, k->pages * PACKED_PAGE))
        return 0;
    if (step != UINT32_MAX) {
        for (uint32_t j = 0; j < k->pages; ++j) {
            uint32_t place = t->place[p->step_pages[k->first + j]];
            if (place && t->want[place - 1].since <= step)
                packed_add(t, &t->want[place - 1], work + j * PACKED_PAGE);
        }
        return 1;
    }
    if (!packed_refer(p, k->run, k->runs, work, k->pages * PACKED_PAGE, look, about))
        return 0;
    for (uint32_t j = 0; j < k->pages; ++j)
        for (uint32_t place = t->wanted[k->first + j]; place; place = t->want[place - 1].next) {
            // A game file can have changed, so nothing is used before this has been looked at.
            PackedWant *w = &t->want[place - 1];
            if (pack_hash(work + j * PACKED_PAGE, size_of(w->page)).low != p->whole_hash[k->first + j])
                return 0;
            if (w->at != UINT32_MAX) {
                packed_add(t, w, work + j * PACKED_PAGE);
                continue;
            }
            w->begun = 1;
            w->left = 0;
            if (t->done)
                t->done(w->page, work + j * PACKED_PAGE);
        }
    return 1;
}

// Whether every page had all of its parts. One that had none makes no sense.
static inline int packed_all(const PackedTrip *t) {
    for (uint32_t i = 0; i < t->wants; ++i)
        if (!t->want[i].begun || t->want[i].left)
            return 0;
    return 1;
}

// Forgets what was wanted, which costs as little as that was.
static inline void packed_done(PackedTrip *t) {
    for (uint32_t i = 0; i < t->wants; ++i) {
        t->place[t->want[i].page] = 0;
        if (t->want[i].whole != UINT32_MAX)
            t->wanted[t->want[i].whole] = 0;
    }
    t->wants = t->jobs = 0;
}
