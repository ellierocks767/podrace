// SPDX-License-Identifier: GPL-2.0-or-later
// What a desync repair sends (repair.c drives it): the host's memory changes for one confirmed
// frame, as one message over the UDP link. Nothing here touches the game, Windows or a socket, so
// repair-test.c runs it natively. Everything read from a packet or a message is checked first.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
    REPAIR_MAGIC = 0x31525050,
    REPAIR_CHUNK = 900,
    REPAIR_MAX = 1 << 20, // Largest message.
    REPAIR_CHUNKS = (REPAIR_MAX + REPAIR_CHUNK - 1) / REPAIR_CHUNK,
    REPAIR_RATE = 500,   // Bytes per millisecond (4 Mbit/s), beside the inputs.
    REPAIR_BURST = 2000, // Bytes that may leave at once, so a pad waits behind two chunks at most.
    REPAIR_FLIGHT = 48,  // Chunks sent and not yet acknowledged, so a slow uplink limits itself.
    REPAIR_WORDS = 1024, // Per page.
};

enum { REPAIR_DATA = 1, REPAIR_REPORT, REPAIR_ANSWER };
typedef struct {
    uint32_t magic;
    char run[16];
    uint32_t token[2];
    uint32_t kind, seq;
} RepairHead;
typedef struct {
    RepairHead head;
    uint32_t total, check; // Bytes in the whole message, and its hash.
    uint32_t index, length;
    uint8_t data[REPAIR_CHUNK];
} RepairData;
// The guest's progress. RETRY asks for a newer frame. REFUSED ends repairs for the run.
enum { REPAIR_RECEIVING = 1, REPAIR_DONE, REPAIR_RETRY, REPAIR_REFUSED };
typedef struct {
    RepairHead head;
    uint32_t phase, reason;
    uint32_t through, cause; // DONE: the last frame whose hash was replaced, and what differed.
    uint32_t count;
    uint8_t held[(REPAIR_CHUNKS + 7) / 8];
    uint8_t padding[2];
} RepairReport;
// The host has finished with seq. A reason ends repairs for the run.
typedef struct {
    RepairHead head;
    uint32_t reason;
} RepairAnswer;
_Static_assert(sizeof(RepairData) == 36 + 16 + REPAIR_CHUNK, "Repair packets must have no padding");
_Static_assert(sizeof(RepairReport) == 36 + 20 + (REPAIR_CHUNKS + 7) / 8 + 2,
               "Repair packets must have no padding");

static uint32_t repair_hash(const void *data, uint32_t size) {
    const uint8_t *bytes = data;
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0; i < size; ++i)
        hash = (hash ^ bytes[i]) * 16777619u;
    return hash;
}

static uint32_t repair_chunks(uint32_t total) { return (total + REPAIR_CHUNK - 1) / REPAIR_CHUNK; }

// --- Host: sending ------------------------------------------------------------

typedef struct {
    uint8_t *data;
    uint32_t total, check, count, held, sends;
    double credit, last;
    double sent_at[REPAIR_CHUNKS]; // 0 before the first time.
    uint8_t acked[REPAIR_CHUNKS];
} RepairSender;

static void repair_send(RepairSender *s, uint8_t *data, uint32_t total, double now) {
    memset(s, 0, sizeof(*s));
    s->data = data;
    s->total = total;
    s->check = repair_hash(data, total);
    s->count = repair_chunks(total);
    s->credit = REPAIR_BURST;
    s->last = now;
}

// Fills `out`, but for its head, with the next chunk that may leave now. Returns the packet's
// size, or 0.
static uint32_t repair_next(RepairSender *s, double now, double resend_ms, RepairData *out) {
    if (!s->data || s->held == s->count)
        return 0;
    double credit = s->credit + (now - s->last) * REPAIR_RATE;
    s->credit = credit > REPAIR_BURST ? REPAIR_BURST : credit;
    s->last = now;
    if (s->credit < REPAIR_CHUNK)
        return 0;
    uint32_t flying = 0, pick = s->count;
    for (uint32_t i = 0; i < s->count; ++i) {
        if (s->acked[i])
            continue;
        if (s->sent_at[i] && now - s->sent_at[i] < resend_ms)
            ++flying;
        else if (pick == s->count || s->sent_at[i] < s->sent_at[pick])
            pick = i; // New chunks first, then the oldest loss.
    }
    if (pick == s->count || flying >= REPAIR_FLIGHT)
        return 0;
    uint32_t at = pick * REPAIR_CHUNK, left = s->total - at;
    out->total = s->total;
    out->check = s->check;
    out->index = pick;
    out->length = left < REPAIR_CHUNK ? left : REPAIR_CHUNK;
    memcpy(out->data, s->data + at, out->length);
    s->sent_at[pick] = now > 0 ? now : 1e-9;
    s->credit -= out->length;
    ++s->sends;
    return offsetof(RepairData, data) + out->length;
}

static int repair_valid_report(const void *packet, uint32_t size) {
    const RepairReport *r = packet;
    return size == sizeof(*r) && r->phase >= REPAIR_RECEIVING && r->phase <= REPAIR_REFUSED &&
           r->count <= REPAIR_CHUNKS;
}

static void repair_acked(RepairSender *s, const RepairReport *r) {
    if (!s->data || r->count != s->count)
        return;
    for (uint32_t i = 0; i < s->count; ++i) {
        if (!s->acked[i] && (r->held[i / 8] >> (i % 8) & 1)) {
            s->acked[i] = 1;
            ++s->held;
        }
    }
}

// --- Guest: receiving ---------------------------------------------------------

typedef struct {
    uint8_t *data;
    uint32_t total, check, count, held;
    uint8_t have[(REPAIR_CHUNKS + 7) / 8];
} RepairReceiver;

static void repair_forget(RepairReceiver *r) {
    free(r->data);
    memset(r, 0, sizeof(*r));
}

// Returns 1 for a good chunk of this message, new or not.
static int repair_chunk(RepairReceiver *r, const void *packet, uint32_t size) {
    const RepairData *d = packet;
    if (size < offsetof(RepairData, data) || !d->total || d->total > REPAIR_MAX ||
        d->index >= repair_chunks(d->total))
        return 0;
    uint32_t at = d->index * REPAIR_CHUNK, left = d->total - at;
    if (d->length != (left < REPAIR_CHUNK ? left : REPAIR_CHUNK) ||
        size != offsetof(RepairData, data) + d->length)
        return 0;
    if (!r->data) {
        r->data = malloc(d->total);
        if (!r->data)
            return 0;
        r->total = d->total;
        r->check = d->check;
        r->count = repair_chunks(d->total);
    }
    if (d->total != r->total || d->check != r->check)
        return 0;
    if (!(r->have[d->index / 8] >> (d->index % 8) & 1)) {
        memcpy(r->data + at, d->data, d->length);
        r->have[d->index / 8] |= 1u << (d->index % 8);
        ++r->held;
    }
    return 1;
}

static int repair_complete(const RepairReceiver *r) { return r->data && r->held == r->count; }

// --- The message --------------------------------------------------------------

// Pages count through the arena and then the globals' blocks, as in snapshot.c. A place is
// page * REPAIR_WORDS + word.
typedef struct {
    uint32_t frame, epoch, flag, hash;
    uint32_t index[2][2]; // Each seat's pad index on the frame before, and on the frame.
    uint32_t arena, pages, layout;
    uint32_t runs, fixes; // Words of runs, then fixes. They fill the rest exactly.
} RepairImage;

// A run is one word, place << 7 | count - 1, and then the count new words.
// A fix is a word that holds, or may hold, an address the two games don't share.
enum {
    FIX_BLOCK = 1, // `value` bytes into the globals' block `from`.
    FIX_ALIAS,     // What `from` held when the room began.
    FIX_OWN,       // A system object that nothing held then: the guest keeps its own there.
};
typedef struct {
    uint32_t place, kind, from, value;
} RepairFix;

typedef struct {
    uint32_t *words, used, room;
    int full;
} RepairWords;

static void repair_put(RepairWords *w, uint32_t word) {
    if (w->used == w->room) {
        uint32_t room = w->room ? w->room * 2 : 16384;
        uint32_t *words = room > REPAIR_MAX / 4 ? NULL : realloc(w->words, room * sizeof(*words));
        if (!words) {
            w->full = 1;
            return;
        }
        w->words = words;
        w->room = room;
    }
    w->words[w->used++] = word;
}

// Adds a changed word. `run` is where the open run's head is, plus 1. Start with 0.
static void repair_change(RepairWords *w, uint32_t *run, uint32_t place, uint32_t value) {
    if (*run) {
        uint32_t head = w->words[*run - 1], count = (head & 127) + 1;
        // A run stays inside its page.
        if ((head >> 7) + count == place && count < 128 && place % REPAIR_WORDS) {
            repair_put(w, value);
            if (!w->full)
                ++w->words[*run - 1];
            return;
        }
    }
    repair_put(w, place << 7);
    *run = w->used;
    repair_put(w, value);
}

// The size of a page in bytes. Only asked for pages below RepairImage.pages.
typedef uint32_t (*RepairPageSize)(uint32_t page);

// Checks a whole message before anything is written: every place it names is inside its page.
// `pages` is how many the reader has.
static const RepairImage *repair_parse(const uint8_t *data, uint32_t total, uint32_t check,
                                       uint32_t pages, RepairPageSize page_size,
                                       const uint32_t **runs, const RepairFix **fixes) {
    const RepairImage *image = (const void *)data;
    if (total < sizeof(*image) || total % 4 || repair_hash(data, total) != check ||
        image->pages != pages)
        return NULL;
    uint32_t words = (total - sizeof(*image)) / 4;
    if (image->runs > words || image->fixes > (words - image->runs) / 4 ||
        image->runs + image->fixes * 4 != words)
        return NULL;
    *runs = (const uint32_t *)(image + 1);
    *fixes = (const RepairFix *)(*runs + image->runs);
    for (uint32_t i = 0; i < image->runs;) {
        uint32_t head = (*runs)[i++], place = head >> 7, count = (head & 127) + 1;
        uint32_t page = place / REPAIR_WORDS;
        if (page >= pages || count > image->runs - i ||
            place % REPAIR_WORDS + count > page_size(page) / 4)
            return NULL;
        i += count;
    }
    for (uint32_t i = 0; i < image->fixes; ++i) {
        const RepairFix *f = &(*fixes)[i];
        uint32_t page = f->place / REPAIR_WORDS, from = f->from / REPAIR_WORDS;
        if (f->kind < FIX_BLOCK || f->kind > FIX_OWN || page >= pages ||
            f->place % REPAIR_WORDS >= page_size(page) / 4)
            return NULL;
        if (f->kind == FIX_ALIAS && (from >= pages || f->from % REPAIR_WORDS >= page_size(from) / 4))
            return NULL;
    }
    return image;
}
