// SPDX-License-Identifier: GPL-2.0-or-later
// cc -O2 -Wall -Wextra -Werror Launcher/pc/replay-test.c -o replay-test
// The bytes here are what released files hold. A change that breaks this test breaks those files.
#include <assert.h>
#include <stdio.h>
#include "replay-format.h"

static uint8_t file[4096];
static size_t length;
static uint32_t crc;

static void begin(unsigned version) {
    memset(file, 0, sizeof(file));
    memcpy(file, "PODP", 4);
    file[4] = (uint8_t)version;
    length = PODP_HEADER_SIZE;
    crc = podp_crc(0, file, length);
}

static void add(uint8_t tag, const void *data, uint32_t size) {
    uint8_t *head = file + length;
    head[0] = tag;
    put_u32(head + 1, size);
    if (size)
        memcpy(head + PODP_CHUNK_HEAD, data, size);
    crc = podp_crc(crc, head, PODP_CHUNK_HEAD + size);
    length += PODP_CHUNK_HEAD + size;
    if (file[4] >= PODP_CHECKED) {
        put_u32(file + length, crc);
        length += PODP_CHUNK_TAIL;
    }
}

static unsigned count(PodpReader *r, size_t size) {
    PodpChunk c;
    unsigned chunks = 0;
    assert(podp_open(r, file, size));
    while (podp_next(r, &c))
        ++chunks;
    return chunks;
}

// The launcher's tests hold the same bytes.
static void bytes(void) {
    assert(podp_crc(0, "123456789", 9) == 0xcbf43926u);
    assert(podp_crc(podp_crc(0, "1234", 4), "56789", 5) == 0xcbf43926u);
    static const uint8_t expected[] = {
        'P', 'O', 'D', 'P', 4, 0, 0, 0,                   // Header.
        1, 2, 0, 0, 0, '{', '}', 0x62, 0x71, 0x31, 0xb6,  // META.
        4, 0, 0, 0, 0, 0x90, 0x34, 0xe5, 0x94,            // FOOTER, empty here.
    };
    begin(4);
    add(PODP_META, "{}", 2);
    add(PODP_FOOTER, NULL, 0);
    if (length != sizeof(expected) || memcmp(file, expected, length)) {
        for (size_t i = 0; i < length; ++i)
            fprintf(stderr, "0x%02x, ", file[i]);
        assert(!"the file's bytes changed");
    }
}

static void versions(void) {
    PodpReader r;
    for (unsigned version = 1; version <= 4; ++version) {
        begin(version);
        add(PODP_META, "{}", 2);
        add(0x7f, "from a newer Podrace", 20);
        add(PODP_FOOTER, "12345678", 8);
        assert(count(&r, length) == 3 && !r.cut && r.version == version);
    }
    begin(5);
    assert(!podp_open(&r, file, length) && r.version == 5);
    begin(0);
    assert(!podp_open(&r, file, length));
    begin(4);
    file[3] = 'R';
    assert(!podp_open(&r, file, length));
    assert(!podp_open(&r, file, 7));
}

// Wherever it was cut or damaged, everything before that is good.
static void damage(void) {
    PodpReader r;
    size_t ends[4] = {PODP_HEADER_SIZE};
    begin(4);
    for (unsigned i = 1; i < 4; ++i) {
        add(PODP_FRAMES, "some steps", 10);
        ends[i] = length;
    }
    for (size_t size = PODP_HEADER_SIZE; size <= length; ++size) {
        unsigned whole = 0;
        while (whole < 3 && ends[whole + 1] <= size)
            ++whole;
        assert(count(&r, size) == whole && r.cut == (size != ends[whole]) && !r.damaged);
    }
    for (size_t at = PODP_HEADER_SIZE; at < length; ++at) {
        unsigned whole = 0;
        while (ends[whole + 1] <= at)
            ++whole;
        file[at] ^= 0x10;
        assert(count(&r, length) == whole && r.cut);
        // Damage to a length can look like a file that was cut off.
        size_t in = at - ends[whole];
        assert(r.damaged || (in >= 1 && in <= 4));
        file[at] ^= 0x10;
    }
    // A chunk taken out, or two in the wrong order, shows too.
    memmove(file + ends[1], file + ends[2], length - ends[2]);
    assert(count(&r, length - (ends[2] - ends[1])) == 1 && r.damaged);
}

static int state(const uint32_t *words, uint32_t size) {
    uint8_t data[256];
    StateHead head;
    for (uint32_t i = 0; i < size / 4; ++i)
        put_u32(data + i * 4, words[i]);
    PodpChunk c = {PODP_STATE, size, data};
    return podp_state(&c, &head);
}

static void states(void) {
    assert(STATE_HEAD_WORDS == 11 && SUMMARY_BYTES == 80 && WORD_PLAYERS + 2 * PLAYER_WORDS == STATE_WORDS);
    uint32_t words[] = {90, 30, STATE_PLAY, 2, 0x1234, 1, 0, 0, 0, 7, 1, // The head.
                        0x700000, 2, 5, 6, PLACE_ARENA, 1, 7,            // Two runs.
                        0x700004, 0, 0};                                // One fix.
    uint32_t size = sizeof(words);
    assert(state(words, size));
    assert(!state(words, size - 4) && !state(words, 40) && !state(words, size - 1));
    words[1] = 90;
    assert(!state(words, size)); // It has to come after its base.
    words[1] = 30;
    words[12] = 6;
    assert(!state(words, size)); // A run past the end of the runs.
    words[12] = 0;
    assert(!state(words, size));
    words[12] = 2;
    words[9] = 0xffffffff;
    assert(!state(words, size));
    words[9] = 7;
    words[10] = 0x55555556; // Three times this is 2 more than a u32 holds.
    assert(!state(words, size));
}

int main(void) {
    bytes();
    versions();
    damage();
    states();
    puts("replay tests: ok");
}
