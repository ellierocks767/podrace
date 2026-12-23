// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
#include <stdio.h>
#include "repair-wire.h"

static uint32_t rng = 1;
static uint32_t roll(void) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    return rng ^= rng << 5;
}

// Sends a message with `loss` percent of the packets lost each way and checks that it arrives.
// Returns the milliseconds it took.
static double transfer(uint32_t total, unsigned loss, double one_way) {
    enum { FLYING = 4096 };
    static struct {
        double at;
        uint32_t size;
        union {
            RepairData data;
            RepairReport report;
        } packet;
    } flying[FLYING];
    static RepairSender sender;
    static RepairReceiver receiver;
    memset(flying, 0, sizeof(flying));
    uint8_t *data = malloc(total);
    for (uint32_t i = 0; i < total; ++i)
        data[i] = roll();
    repair_send(&sender, data, total, 0);
    double now = 0, window = 0;
    uint32_t sent_in_window = 0;
    for (; !repair_complete(&receiver); now += 0.5) {
        assert(now < 60000);
        for (unsigned i = 0; i < FLYING; ++i) {
            if (!flying[i].size || flying[i].at > now)
                continue;
            if (flying[i].packet.data.head.kind == REPAIR_DATA) {
                assert(repair_chunk(&receiver, &flying[i].packet, flying[i].size));
                if (roll() % 100 >= loss) {
                    RepairReport r = {.phase = REPAIR_RECEIVING, .count = receiver.count};
                    memcpy(r.held, receiver.have, sizeof(receiver.have));
                    assert(repair_valid_report(&r, sizeof(r)));
                    flying[i].packet.report = r;
                    flying[i].size = sizeof(r);
                    flying[i].at = now + one_way;
                    continue;
                }
            } else {
                repair_acked(&sender, &flying[i].packet.report);
            }
            flying[i].size = 0;
        }
        RepairData out = {.head = {.kind = REPAIR_DATA}};
        uint32_t burst = 0;
        for (uint32_t size; (size = repair_next(&sender, now, 40 + 3 * one_way, &out));) {
            burst += size;
            sent_in_window += size;
            if (roll() % 100 < loss)
                continue;
            unsigned slot = 0;
            while (flying[slot].size)
                assert(++slot < FLYING);
            flying[slot].packet.data = out;
            flying[slot].size = size;
            flying[slot].at = now + one_way;
        }
        assert(burst <= REPAIR_BURST + sizeof(RepairData));
        if (now - window >= 100) {
            // The rate leaves room for the pads, whatever is lost.
            assert(sent_in_window <= REPAIR_RATE * 100 * 1.1 + REPAIR_BURST);
            window = now;
            sent_in_window = 0;
        }
    }
    assert(receiver.total == total && !memcmp(receiver.data, data, total));
    assert(repair_hash(receiver.data, total) == receiver.check);
    repair_forget(&receiver);
    free(data);
    return now;
}

static void bad_chunks(void) {
    static uint8_t bytes[2000];
    RepairSender sender;
    RepairReceiver receiver = {0};
    RepairData good, bad;
    repair_send(&sender, bytes, sizeof(bytes), 0);
    uint32_t size = repair_next(&sender, 0, 40, &good);
    assert(size == sizeof(good) && good.index == 0);
    assert(!repair_chunk(&receiver, &good, size - 1) && !repair_chunk(&receiver, &good, 20));
#define REJECT(change)                                                                             \
    bad = good;                                                                                    \
    change;                                                                                        \
    assert(!repair_chunk(&receiver, &bad, size))
    REJECT(bad.index = 3);
    REJECT(bad.index = 0xffffffffu);
    REJECT(bad.length = 899);
    REJECT(bad.length = 0xffffffffu);
    REJECT(bad.total = 0);
    REJECT(bad.total = REPAIR_MAX + 1);
    REJECT(bad.total = 0xffffffffu);
    assert(!receiver.data && repair_chunk(&receiver, &good, size) && receiver.held == 1);
    assert(repair_chunk(&receiver, &good, size) && receiver.held == 1); // Again.
    // Once a message has started, a chunk of another one changes nothing.
    REJECT(bad.total = 1900);
    REJECT(++bad.check);
    REJECT(bad.index = 2); // The last is shorter.
    assert(receiver.held == 1);
    RepairReport report = {.phase = REPAIR_RECEIVING, .count = REPAIR_CHUNKS + 1};
    assert(!repair_valid_report(&report, sizeof(report)));
    report.count = 2; // Another message's.
    memset(report.held, 255, sizeof(report.held));
    repair_acked(&sender, &report);
    assert(!sender.held);
    report.phase = 5;
    assert(!repair_valid_report(&report, sizeof(report)) && !repair_valid_report(&report, 50));
    repair_forget(&receiver);
}

enum { PAGES = 6 };
static const uint32_t sizes[PAGES] = {4096, 4096, 4096, 2720, 4, 4096};
static uint32_t size_of_page(uint32_t page) {
    assert(page < PAGES);
    return sizes[page];
}

static uint32_t pack(uint8_t *out, const RepairWords *runs, const RepairFix *fixes, uint32_t count) {
    RepairImage image = {.pages = PAGES, .runs = runs->used, .fixes = count};
    memcpy(out, &image, sizeof(image));
    memcpy(out + sizeof(image), runs->words, runs->used * 4);
    memcpy(out + sizeof(image) + runs->used * 4, fixes, count * sizeof(*fixes));
    return sizeof(image) + runs->used * 4 + count * sizeof(*fixes);
}

static int parses(const uint8_t *data, uint32_t total) {
    const uint32_t *runs;
    const RepairFix *fixes;
    return repair_parse(data, total, repair_hash(data, total), PAGES, size_of_page, &runs, &fixes) != NULL;
}

// Writes a parsed message as repair.c does, with an assertion where a write would leave a page.
static void replay(const uint8_t *data, uint32_t total, uint32_t (*memory)[REPAIR_WORDS]) {
    const uint32_t *runs;
    const RepairFix *fixes;
    const RepairImage *image =
        repair_parse(data, total, repair_hash(data, total), PAGES, size_of_page, &runs, &fixes);
    if (!image)
        return;
    for (uint32_t i = 0; i < image->runs;) {
        uint32_t head = runs[i++], count = (head & 127) + 1;
        for (uint32_t n = 0; n < count; ++n) {
            uint32_t place = (head >> 7) + n, page = place / REPAIR_WORDS;
            assert(page < PAGES && place % REPAIR_WORDS < sizes[page] / 4 && i < image->runs);
            memory[page][place % REPAIR_WORDS] = runs[i++];
        }
    }
    for (uint32_t i = 0; i < image->fixes; ++i) {
        uint32_t page = fixes[i].place / REPAIR_WORDS;
        assert(page < PAGES && fixes[i].place % REPAIR_WORDS < sizes[page] / 4);
        assert(fixes[i].kind != FIX_ALIAS || (fixes[i].from / REPAIR_WORDS < PAGES &&
                                              fixes[i].from % REPAIR_WORDS <
                                                  sizes[fixes[i].from / REPAIR_WORDS] / 4));
        memory[page][fixes[i].place % REPAIR_WORDS] = fixes[i].value;
    }
}

static void messages(void) {
    static uint32_t before[PAGES][REPAIR_WORDS], now[PAGES][REPAIR_WORDS], other[PAGES][REPAIR_WORDS];
    static uint8_t data[1 << 17];
    RepairWords runs = {0};
    uint32_t run = 0;
    for (unsigned page = 0; page < PAGES; ++page) {
        for (unsigned word = 0; word < sizes[page] / 4; ++word) {
            before[page][word] = now[page][word] = roll();
            // All of page 1, to cross into page 2 and past the longest run.
            if (page == 1 || (page == 2 && word < 3) || roll() % 5 == 0)
                now[page][word] = roll();
            if (now[page][word] != before[page][word])
                repair_change(&runs, &run, page * REPAIR_WORDS + word, now[page][word]);
        }
    }
    assert(!runs.full);
    RepairFix fixes[2] = {{.place = 3 * REPAIR_WORDS, .kind = FIX_ALIAS, .from = 4 * REPAIR_WORDS, .value = 9},
                          {.place = 4 * REPAIR_WORDS, .kind = FIX_OWN, .value = 8}};
    uint32_t total = pack(data, &runs, fixes, 2);
    now[3][0] = 9;
    now[4][0] = 8;
    memcpy(other, before, sizeof(other));
    replay(data, total, other);
    assert(!memcmp(other, now, sizeof(now)));

    // One thing wrong at a time.
    const uint32_t *r;
    const RepairFix *f;
    assert(!repair_parse(data, total, repair_hash(data, total) + 1, PAGES, size_of_page, &r, &f));
    assert(!repair_parse(data, total, repair_hash(data, total), PAGES + 1, size_of_page, &r, &f));
    assert(!parses(data, total - 4) && !parses(data, total - 1) && !parses(data, 8) && !parses(data, 0));
    const uint32_t bad_runs[][2] = {
        {(PAGES * REPAIR_WORDS) << 7, 1},          // No such page.
        {0xffffffffu, 1},                          //
        {(3 * REPAIR_WORDS + 680) << 7, 1},        // Past a short block.
        {(4 * REPAIR_WORDS + 1) << 7, 1},          //
        {(0 * REPAIR_WORDS + 1023) << 7 | 1, 1},   // Runs into the next page.
        {5, 1},                                    // More words than there are.
    };
    for (unsigned i = 0; i < sizeof(bad_runs) / sizeof(bad_runs[0]); ++i) {
        RepairWords one = {.words = (uint32_t *)bad_runs[i], .used = 2};
        assert(!parses(data, pack(data, &one, fixes, 0)));
    }
    const uint32_t good_run[2] = {(3 * REPAIR_WORDS + 679) << 7, 1};
    RepairWords one = {.words = (uint32_t *)good_run, .used = 2};
    assert(parses(data, pack(data, &one, fixes, 2)));
    RepairImage *image = (RepairImage *)data;
    image->fixes = 0x40000002u; // Times sixteen, this wraps to 32.
    assert(!parses(data, total));
    const RepairFix bad_fixes[] = {
        {.place = PAGES * REPAIR_WORDS, .kind = FIX_OWN},
        {.place = 3 * REPAIR_WORDS + 680, .kind = FIX_OWN},
        {.place = 0, .kind = 0},
        {.place = 0, .kind = FIX_OWN + 1},
        {.place = 0, .kind = FIX_ALIAS, .from = 0xffffffffu},
        {.place = 0, .kind = FIX_ALIAS, .from = 4 * REPAIR_WORDS + 1},
    };
    for (unsigned i = 0; i < sizeof(bad_fixes) / sizeof(bad_fixes[0]); ++i)
        assert(!parses(data, pack(data, &one, &bad_fixes[i], 1)));

    // Random damage either fails to parse or stays inside the pages.
    unsigned accepted = 0;
    static uint8_t damaged[sizeof(data)];
    total = pack(data, &runs, fixes, 2);
    for (unsigned i = 0; i < 20000; ++i) {
        memcpy(damaged, data, total);
        for (unsigned n = 1 + roll() % 4; n; --n) {
            uint32_t at = roll() % 3 ? roll() % total : roll() % sizeof(RepairImage);
            damaged[at] = roll();
        }
        accepted += parses(damaged, total);
        replay(damaged, total, other);
    }
    assert(accepted);
    free(runs.words);
}

int main(void) {
    bad_chunks();
    messages();
    transfer(1, 0, 10);
    transfer(REPAIR_CHUNK, 0, 10);
    transfer(REPAIR_CHUNK + 1, 50, 10);
    transfer(REPAIR_MAX, 10, 50);
    printf("60 KB one way at 25 ms: %.0f ms, 5%% loss %.0f ms, 20%% loss %.0f ms\n",
           transfer(60000, 0, 25), transfer(60000, 5, 25), transfer(60000, 20, 25));
    return 0;
}
