// SPDX-License-Identifier: GPL-2.0-or-later
//
// Both games start a room from the same state, and write only about a hundred of the arena's pages
// while playing it. Comparing whole images of two running games showed that every word no step has
// changed since is either equal in both or an address of that process's own: Direct3D objects, heap
// blocks, window handles. So keep each page as it was when the room began. The host sends the words
// that have changed since then, and the guest puts them over its own copy of that beginning. The
// guest's addresses stay, its differences go, and neither game has to hash its memory.
//
// Some changed words depend on each player's resolution, such as where a character is on screen.
// The guest gets the host's, as nothing in the simulation reads them and the next draw replaces
// most. At worst something on screen sits in the wrong place until it's next placed.
#include "repair.h"
#include "audit.h"
#include "link.h"
#include "pacing.h"
#include "repair-address.h"
#include "repair-wire.h"
#include "replay.h"
#include "snapshot.h"
#include <stdio.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "lockstep.h"
#pragma clang diagnostic pop

enum {
    PAGE = 4096,
    MAX_BLOCKS = 1024, // Of globals. The game has about 400.
    CHUNK_PAGES = 256,
    MAX_TOUCHED = 4096, // 16 MiB. A few minutes of play touch about 150 pages.
    LATEST = 48,        // Frames the guest may replay. The pads are kept for HISTORY.
    PATIENCE_MS = 5000,
    REPEAT_MS = 40,
    ANSWERS = 50,       // How often the host's refusal is repeated.
    BURST = 3,          // Repairs and attempts in a row, and repairs in BURST_FRAMES.
    BURST_FRAMES = 3600,
    LOOSE_FRAMES = 3600, // How long to wait for a room to repair in.
};

enum {
    WHY_NOTHING, WHY_OFF, WHY_LOAD, WHY_OLDER, WHY_SIZE, WHY_ADDRESS, WHY_DATA, WHY_LATE,
    WHY_DIFFERS, WHY_TIME, WHY_OFTEN,
};
static const char *const reasons[] = {
    "no reason", "rollback or repair is off", "a load or save since the games last agreed",
    "the difference is older than the room", "too much differs", "an address with no match",
    "bad repair data", "the frame was too old", "the repaired games still differed",
    "it took too long", "too many repairs",
};
static const char *reason_text(unsigned reason) {
    return reasons[reason < ARRAYSIZE(reasons) ? reason : WHY_DATA];
}

// The words of link.c's GameState, then from CAUSE_AUDIT the audited parts of the level.
static const char *const causes[] = {
    "level", "cutscene", "menu", "paused", "rng", "nu-rng", "p1-flags", "p1-action", "p1-health",
    "p1-x", "p1-y", "p1-z", "p2-flags", "p2-action", "p2-health", "p2-x", "p2-y", "p2-z",
    "mods",
};
enum { CAUSE_MODS = STATE_WORDS, CAUSE_AUDIT = 24 };

static RepairLink game;
static BOOL enabled, trace;
static unsigned seq = 1; // This repair attempt. Shared with the network thread.

// --- The room's beginning -----------------------------------------------------

// The debug console keeps its last message here, with the source line (495840). The two games write
// different ones about their own audio, so these are never copied.
enum { CONSOLE = 0x79b170, CONSOLE_END = 0x79b578 };
// Pieces of 2D drawing, filled from the end before each draw. Each holds a Direct3D object.
enum { PIECES = 0x338cf60, PIECES_END = 0x338f7a0 };
// The executable, at the same place in both games.
enum { IMAGE_START = 0x400000, IMAGE_END = 0x33cc000 };

static BYTE *chunks[MAX_TOUCHED / CHUNK_PAGES];
static BYTE **base; // One per page. NULL while untouched since the room began.
static BYTE *base_globals;
static unsigned epoch, touched, base_pages, arena_pages;
static BOOL keeping, base_lost;
static unsigned drifted; // The room that began with the games already different.
static BOOL owed;        // A difference outside any room, to repair at the start of the next.
static unsigned loose_since, loose; // The mismatches in a row that no room covers.

// A history starts after each load, save and room change. After a repair it's still the same room.
void repair_history(unsigned frame) {
    if (keeping || !enabled) {
        keeping = FALSE;
        return;
    }
    epoch = 0;
    arena_pages = snapshot_arena_pages();
    base_pages = snapshot_pages();
    if (!base) {
        base = malloc((arena_pages + MAX_BLOCKS) * sizeof(*base));
        base_globals = VirtualAlloc(NULL, MAX_BLOCKS * PAGE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        enabled = base && base_globals;
    }
    if (!enabled || base_pages - arena_pages > MAX_BLOCKS)
        return;
    memset(base, 0, arena_pages * sizeof(*base));
    for (unsigned page = arena_pages; page < base_pages; ++page) {
        unsigned size;
        const BYTE *live = snapshot_place(page, &size);
        base[page] = base_globals + (page - arena_pages) * PAGE;
        memcpy(base[page], live, size);
    }
    touched = 0;
    base_lost = FALSE;
    epoch = frame;
}

void repair_touch(unsigned page, const BYTE *before) {
    if (!epoch || base[page] || base_lost)
        return;
    BYTE **chunk = &chunks[touched / CHUNK_PAGES];
    if (touched == MAX_TOUCHED ||
        (!*chunk && !(*chunk = VirtualAlloc(NULL, CHUNK_PAGES * PAGE, MEM_COMMIT | MEM_RESERVE,
                                            PAGE_READWRITE)))) {
        base_lost = TRUE;
        return;
    }
    base[page] = *chunk + touched++ % CHUNK_PAGES * PAGE;
    memcpy(base[page], before, PAGE);
}

void repair_device_word(unsigned page, unsigned word, DWORD before, DWORD now) {
    if (epoch && ((DWORD *)base[page])[word] == before)
        ((DWORD *)base[page])[word] = now;
}

static BOOL console(DWORD address) { return address >= CONSOLE && address < CONSOLE_END; }

static uint32_t page_size(uint32_t page) {
    unsigned size;
    snapshot_place(page, &size);
    return size;
}

static DWORD page_start(unsigned page) {
    unsigned size;
    return (DWORD)snapshot_place(page, &size);
}

// The sizes of the globals' blocks, which both games must share. The collision blocks among them
// sit at different addresses.
static uint32_t layout_hash(void) {
    uint32_t hash = arena_pages;
    for (unsigned page = arena_pages; page < base_pages; ++page)
        hash = (hash ^ page_size(page)) * 16777619u;
    return hash;
}

// --- Addresses ----------------------------------------------------------------

static DWORD arena_start;

// Whether a word can be the address of something that only this process has. What the game points
// to there starts on eight bytes. Plenty of numbers pass too: 1.0 is 3f800000, and this DLL's own
// buffers can sit there.
static BOOL own_address(DWORD value) {
    if (value < 0x10000 || value % 8 || (value >= IMAGE_START && value < IMAGE_END) ||
        value - arena_start <= arena_pages * PAGE)
        return FALSE;
    find_region(value);
    return region.readable;
}

// Coalesced non-image collision blocks (typically <= 4 terrain allocations).
typedef struct {
    DWORD start, end;
    unsigned first_page;
} CollisionBlock;
static CollisionBlock collision_blocks[MAX_BLOCKS];
static unsigned collision_count;

// The collision block page that holds an address, or 0.
static unsigned find_block(DWORD value) {
    for (unsigned i = 0; i < collision_count; ++i)
        if (value >= collision_blocks[i].start && value < collision_blocks[i].end)
            return collision_blocks[i].first_page + (value - collision_blocks[i].start) / PAGE;
    return 0;
}

// Words that may be addresses, and where the room's beginning already held each. Comparing images
// showed that every address the game writes in play is one of those or in a collision block, so
// anything else is a number, unless it leads to a system object.
enum { SUSPECTS = 1 << 14, SUSPECT_BITS = 1 << 15 };
static struct {
    DWORD value; // 0 for none.
    uint32_t from;
    BOOL found;
} suspects[SUSPECTS];
static uint32_t suspect_bits[SUSPECT_BITS / 32]; // 4 KiB L1 prefilter before probing suspects[].
static unsigned suspect_count;
static DWORD suspect_min, suspect_max;
static BOOL suspects_dirty;

static inline unsigned suspect_bit(DWORD value) { return ((uint32_t)value * 2654435769u) >> 17; }

static inline BOOL suspect_maybe(DWORD value) {
    unsigned b = suspect_bit(value);
    return (suspect_bits[b >> 5] >> (b & 31)) & 1u;
}

static unsigned suspect_slot(DWORD value) {
    unsigned slot = value * 2654435769u >> 18;
    while (suspects[slot].value && suspects[slot].value != value)
        slot = (slot + 1) % SUSPECTS;
    return slot;
}

// FALSE when there are too many.
static BOOL suspect(DWORD value) {
    unsigned slot = suspect_slot(value);
    if (!suspects[slot].value) {
        if (++suspect_count > SUSPECTS / 2)
            return FALSE;
        suspects[slot].value = value;
        suspects_dirty = TRUE;
        unsigned b = suspect_bit(value);
        suspect_bits[b >> 5] |= 1u << (b & 31);
        if (value < suspect_min)
            suspect_min = value;
        if (value > suspect_max)
            suspect_max = value;
    }
    return TRUE;
}

static BOOL page_has_console(DWORD start, unsigned size) {
    return start < CONSOLE_END && start + size > CONSOLE;
}

static BOOL page_has_carried(DWORD start, unsigned size) {
    if (start >= IMAGE_END || start + size <= IMAGE_START)
        return FALSE;
    DWORD end = start + size;
    for (unsigned i = 0; i < ROOM_SEEDS; ++i)
        if (replay_seeds[i] >= start && replay_seeds[i] < end)
            return TRUE;
    return audit_counter_overlaps(start, end);
}

// One pass over the globals and the pages touched since. Both games hold the same value at a place
// found here, or their own address of the same thing.
static void find_suspects(void) {
    unsigned remaining = suspect_count;
    if (!remaining)
        return;
    DWORD min_v = suspect_min, range = suspect_max - suspect_min;
    for (unsigned page = base_pages; page--;) {
        const DWORD *then = (const DWORD *)base[page];
        if (!then)
            continue;
        unsigned size;
        DWORD start = (DWORD)snapshot_place(page, &size);
        unsigned words = size / 4;
        if (page < arena_pages || !page_has_console(start, size)) {
            for (unsigned word = 0; word < words; ++word) {
                DWORD v = then[word];
                if (v - min_v > range || (v & 7u) || !suspect_maybe(v))
                    continue;
                unsigned slot = suspect_slot(v);
                if (suspects[slot].value && !suspects[slot].found) {
                    suspects[slot].found = TRUE;
                    suspects[slot].from = page * REPAIR_WORDS + word;
                    if (!--remaining)
                        return;
                }
            }
        } else {
            for (unsigned word = 0; word < words; ++word) {
                DWORD v = then[word];
                if (v - min_v > range || (v & 7u) || !suspect_maybe(v) || console(start + word * 4))
                    continue;
                unsigned slot = suspect_slot(v);
                if (suspects[slot].value && !suspects[slot].found) {
                    suspects[slot].found = TRUE;
                    suspects[slot].from = page * REPAIR_WORDS + word;
                    if (!--remaining)
                        return;
                }
            }
        }
    }
}

// --- The host's message -------------------------------------------------------

static struct {
    unsigned pages, words, addresses;
} built;

static void put_fix(RepairWords *fixes, uint32_t place, uint32_t kind, uint32_t from, uint32_t value) {
    repair_put(fixes, place);
    repair_put(fixes, kind);
    repair_put(fixes, from);
    repair_put(fixes, value);
    ++built.addresses;
}

// The games can come apart where nothing is saved, such as in a cutscene, and begin a room already
// different. A room is set up from its files and the random numbers, which repair_reseed() makes the
// same first. That leaves the random numbers since and the game's own counters, so send those
// whether they have changed or not.
static BOOL building_state; // For a file, which can't ask what differs.
static BOOL uneven(void) { return epoch && drifted == epoch; }

static BOOL carried(DWORD address) {
    for (unsigned i = 0; i < ROOM_SEEDS; ++i)
        if (address == replay_seeds[i])
            return TRUE;
    return audit_counter(address);
}

static RepairWords run_words, fix_words;
static uint32_t open_run;
static DWORD blocks_start, blocks_end; // Around the collision blocks, which sit close together.

// Maximum changed words that can ever fit in run_words (REPAIR_MAX/4) + fix_words (REPAIR_MAX/16).
enum { MAX_CHANGED = REPAIR_MAX / 4 + REPAIR_MAX / 16 };
typedef struct {
    uint32_t place;
    DWORD value;
} ChangedWord;
typedef struct {
    ChangedWord *items;
    uint32_t count, room;
} ChangeList;

static BOOL note_word(uint32_t place, DWORD value) {
    (void)place;
    if (value >= blocks_start && value < blocks_end && find_block(value))
        return TRUE;
    return !own_address(value) || suspect(value);
}

static BOOL record_change(ChangeList *list, uint32_t place, DWORD value) {
    if (list->count == list->room) {
        if (list->count >= MAX_CHANGED)
            return FALSE;
        uint32_t room = list->room ? list->room * 2 : 16384;
        if (room > MAX_CHANGED)
            room = MAX_CHANGED;
        ChangedWord *items = realloc(list->items, room * sizeof(*items));
        if (!items)
            return FALSE;
        list->items = items;
        list->room = room;
    }
    list->items[list->count++] = (ChangedWord){place, value};
    return note_word(place, value);
}

// Collects every word that differs between the frame and the room's beginning in one pass,
// recording suspects inline so the second pass doesn't rescan untouched memory.
static BOOL collect_changes(const BYTE **view, ChangeList *list) {
    BOOL all = building_state || uneven();
    for (unsigned page = 0; page < base_pages; ++page) {
        const DWORD *now = (const DWORD *)view[page], *then = (const DWORD *)base[page];
        if (!then)
            continue;
        unsigned size;
        DWORD start = (DWORD)snapshot_place(page, &size);
        unsigned words = size / 4;
        uint32_t page_base = page * REPAIR_WORDS;
        BOOL has_carried = all && page >= arena_pages && page_has_carried(start, size);
        BOOL has_con = page >= arena_pages && page_has_console(start, size);
        if (!has_carried && !has_con) {
            unsigned word = 0;
            for (; word + 8 <= words; word += 8) {
                uint32_t diff = (now[word] ^ then[word]) | (now[word + 1] ^ then[word + 1]) |
                                (now[word + 2] ^ then[word + 2]) | (now[word + 3] ^ then[word + 3]) |
                                (now[word + 4] ^ then[word + 4]) | (now[word + 5] ^ then[word + 5]) |
                                (now[word + 6] ^ then[word + 6]) | (now[word + 7] ^ then[word + 7]);
                if (!diff)
                    continue;
                for (unsigned k = 0; k < 8; ++k) {
                    DWORD v = now[word + k];
                    if (v != then[word + k] && !record_change(list, page_base + word + k, v))
                        return FALSE;
                }
            }
            for (; word < words; ++word) {
                DWORD v = now[word];
                if (v != then[word] && !record_change(list, page_base + word, v))
                    return FALSE;
            }
        } else {
            for (unsigned word = 0; word < words; ++word) {
                DWORD addr = start + word * 4;
                if ((now[word] != then[word] || (has_carried && carried(addr))) &&
                    (!has_con || !console(addr)) &&
                    !record_change(list, page_base + word, now[word]))
                    return FALSE;
            }
        }
    }
    return TRUE;
}

static BOOL send_word(uint32_t place, DWORD value) {
    static unsigned last_page;
    if (!built.words++ || place / REPAIR_WORDS != last_page)
        ++built.pages;
    last_page = place / REPAIR_WORDS;
    unsigned block = value >= blocks_start && value < blocks_end ? find_block(value) : 0;
    if (block) {
        put_fix(&fix_words, place, FIX_BLOCK, block, value - page_start(block));
    } else if (suspect_count && value >= suspect_min && value <= suspect_max && !(value & 7u) &&
               suspect_maybe(value)) {
        unsigned slot = suspect_slot(value);
        if (suspects[slot].value && suspects[slot].found) {
            put_fix(&fix_words, place, FIX_ALIAS, suspects[slot].from, 0);
        } else if (suspects[slot].value && system_object(value)) {
            put_fix(&fix_words, place, FIX_OWN, 0, 0);
            DWORD at = page_start(place / REPAIR_WORDS) + place % REPAIR_WORDS * 4;
            if (trace && (at < PIECES || at >= PIECES_END))
                fprintf(stderr, "PC repair %u: %08lx holds a system object, %08lx\n", seq, at, value);
        } else {
            repair_change(&run_words, &open_run, place, value);
        }
    } else {
        repair_change(&run_words, &open_run, place, value);
    }
    return !run_words.full && !fix_words.full;
}

// Fills run_words and fix_words, which the caller frees.
static unsigned gather(unsigned frame, int *flag) {
    memset(&run_words, 0, sizeof(run_words));
    memset(&fix_words, 0, sizeof(fix_words));
    // A place has 25 bits.
    if (snapshot_pages() != base_pages || base_pages > 1u << 15)
        return WHY_LOAD;
    const BYTE **view = malloc(base_pages * sizeof(*view));
    if (!view)
        return WHY_SIZE;
    *flag = snapshot_view(frame, view);
    arena_start = arena_pages ? page_start(0) : 0;
    blocks_start = 0xffffffff;
    blocks_end = 0;
    collision_count = 0;
    unsigned prev_page = 0, prev_size = 0;
    for (unsigned page = arena_pages; page < base_pages; ++page) {
        unsigned size;
        DWORD start = (DWORD)snapshot_place(page, &size);
        if (start >= IMAGE_START && start < IMAGE_END)
            continue;
        DWORD end = start + size;
        blocks_start = start < blocks_start ? start : blocks_start;
        blocks_end = end > blocks_end ? end : blocks_end;
        if (collision_count && prev_size == PAGE && page == prev_page + 1 &&
            start == collision_blocks[collision_count - 1].end) {
            collision_blocks[collision_count - 1].end = end;
        } else {
            collision_blocks[collision_count++] = (CollisionBlock){start, end, page};
        }
        prev_page = page;
        prev_size = size;
    }
    memset(&region, 0, sizeof(region));
    if (suspects_dirty) {
        memset(suspects, 0, sizeof(suspects));
        memset(suspect_bits, 0, sizeof(suspect_bits));
        suspects_dirty = FALSE;
    }
    memset(&built, 0, sizeof(built));
    suspect_count = open_run = 0;
    suspect_min = 0xffffffffu;
    suspect_max = 0;
    ChangeList list = {0};
    BOOL fits = collect_changes(view, &list);
    if (fits) {
        find_suspects();
        for (uint32_t i = 0; i < list.count; ++i)
            if (!send_word(list.items[i].place, list.items[i].value)) {
                fits = FALSE;
                break;
            }
    }
    free(list.items);
    free(view);
    return fits ? WHY_NOTHING : WHY_SIZE;
}

static unsigned build(unsigned frame, uint8_t **data, uint32_t *total) {
    int flag;
    unsigned why = gather(frame, &flag);
    uint32_t size = sizeof(RepairImage) + (run_words.used + fix_words.used) * 4;
    uint8_t *out = !why && size <= REPAIR_MAX ? malloc(size) : NULL;
    if (out) {
        RepairImage image = {
            .frame = frame,
            .epoch = epoch,
            .flag = flag,
            .hash = game.hashes[frame % HISTORY],
            .arena = page_start(0),
            .pages = base_pages,
            .layout = layout_hash(),
            .runs = run_words.used,
            .fixes = fix_words.used / 4,
        };
        memcpy(image.index[0], game.indices[(frame - 1) % HISTORY], sizeof(image.index[0]));
        memcpy(image.index[1], game.indices[frame % HISTORY], sizeof(image.index[1]));
        memcpy(out, &image, sizeof(image));
        if (run_words.used)
            memcpy(out + sizeof(image), run_words.words, run_words.used * 4);
        if (fix_words.used)
            memcpy(out + sizeof(image) + run_words.used * 4, fix_words.words, fix_words.used * 4);
        *data = out;
        *total = size;
    }
    free(run_words.words);
    free(fix_words.words);
    return why || out ? why : WHY_SIZE;
}

// --- The guest's side ---------------------------------------------------------

static const BYTE *base_page(unsigned page) { return base[page]; }

// The place has been checked. Nothing outside the simulation's ranges has one.
static void write_word(uint32_t at, DWORD value) {
    unsigned page = at / REPAIR_WORDS;
    DWORD start = page_start(page);
    if (console(start + at % REPAIR_WORDS * 4))
        return;
    repair_touch(page, (const BYTE *)start);
    ((DWORD *)start)[at % REPAIR_WORDS] = value;
}

// The pads a frame can have used are the last few before it.
static BOOL valid_indices(const RepairImage *image) {
    for (unsigned s = 0; s < 2; ++s) {
        uint32_t before = image->index[0][s], now = image->index[1][s];
        if (before > now || now >= image->frame || now + MAX_HOLD < image->frame ||
            before + MAX_HOLD + 1 < image->frame)
            return FALSE;
    }
    return TRUE;
}

// What an address of the host's is here. FALSE when nothing matches.
static BOOL own_value(const RepairFix *f, DWORD *value) {
    DWORD address = page_start(f->place / REPAIR_WORDS) + f->place % REPAIR_WORDS * 4;
    if (f->kind == FIX_BLOCK) {
        if (f->from < arena_pages || f->from >= base_pages || f->value >= page_size(f->from))
            return FALSE;
        *value = page_start(f->from) + f->value;
        return TRUE;
    }
    if (f->kind == FIX_ALIAS)
        return TRUE; // Read once the memory is as the room began.
    *value = *(DWORD *)address;
    if (own_address(*value))
        return TRUE;
    *value = 0;
    return address >= PIECES && address < PIECES_END;
}

static BOOL match_fixes(const RepairFix *fixes, uint32_t count, DWORD *values) {
    arena_start = arena_pages ? page_start(0) : 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (own_value(&fixes[i], &values[i]))
            continue;
        fprintf(stderr, "Podrace PC: repair can't match the address at %08lx (kind %u, here %08lx)\n",
                page_start(fixes[i].place / REPAIR_WORDS) + fixes[i].place % REPAIR_WORDS * 4,
                (unsigned)fixes[i].kind, values[i]);
        return FALSE;
    }
    return TRUE;
}

// The memory as the room began, then everything that is different by now.
static BOOL restore(const uint32_t *runs, uint32_t run_count, const RepairFix *fixes, uint32_t fix_count,
                    DWORD *values) {
    if (!snapshot_rebase(base_page))
        return FALSE;
    for (uint32_t i = 0; i < fix_count; ++i)
        if (fixes[i].kind == FIX_ALIAS)
            values[i] = ((DWORD *)page_start(fixes[i].from / REPAIR_WORDS))[fixes[i].from % REPAIR_WORDS];
    for (uint32_t i = 0; i < run_count;) {
        uint32_t head = runs[i++], count = (head & 127) + 1;
        for (uint32_t n = 0; n < count; ++n)
            write_word((head >> 7) + n, runs[i++]);
    }
    for (uint32_t i = 0; i < fix_count; ++i)
        write_word(fixes[i].place, values[i]);
    keeping = TRUE;
    return TRUE;
}

// Checks everything before it writes anything. Sets keeping once the state is the host's.
static unsigned apply(const RepairReceiver *message, unsigned *frame, uint32_t *cause) {
    if (!epoch || base_lost || !*game.first || snapshot_pages() != base_pages)
        return WHY_LOAD;
    memset(&region, 0, sizeof(region));
    const uint32_t *runs;
    const RepairFix *fixes;
    const RepairImage *image = repair_parse(message->data, message->total, message->check, base_pages,
                                            page_size, &runs, &fixes);
    unsigned live = *game.live;
    if (!image)
        return WHY_DATA;
    if (image->epoch != epoch || image->layout != layout_hash())
        return WHY_LOAD;
    if (image->arena != page_start(0))
        return WHY_ADDRESS;
    if (image->frame <= epoch || image->frame > live || live - image->frame > LATEST)
        return WHY_LATE;
    if (!valid_indices(image) || (int)image->flag != **game.step_flag)
        return WHY_DATA;
    DWORD *values = malloc((image->fixes + 1) * sizeof(*values));
    if (!values)
        return WHY_SIZE;
    if (!match_fixes(fixes, image->fixes, values)) {
        free(values);
        return WHY_ADDRESS;
    }
    uint32_t old[STATE_WORDS], before = game.hashes[image->frame % HISTORY];
    memcpy(old, game.state(image->frame), sizeof(old));
    game.replaying(image->frame);
    BOOL restored = restore(runs, image->runs, fixes, image->fixes, values);
    free(values);
    if (!restored)
        return WHY_LOAD;
    *frame = image->frame;
    unsigned slot = image->frame % HISTORY;
    game.hashes[slot] = game.state_hash(image->frame);
    game.audits[slot] = game.audit(image->frame);
    memcpy(game.indices[(image->frame - 1) % HISTORY], image->index[0], sizeof(image->index[0]));
    memcpy(game.indices[slot], image->index[1], sizeof(image->index[1]));
    const uint32_t *now = game.state(image->frame);
    for (unsigned i = 0; i < ARRAYSIZE(old); ++i)
        if (old[i] != now[i])
            *cause |= 1u << i;
    // The hash covers one more thing than the words.
    if (!*cause && before != game.hashes[slot])
        *cause = 1u << CAUSE_MODS;
    return game.hashes[slot] == image->hash ? WHY_NOTHING : WHY_DIFFERS;
}

// --- States in a replay -------------------------------------------------------

// Pages are numbered as this build cuts the memory, so a file names places by address instead: the
// globals by their own, the arena from PLACE_ARENA and each collision block from PLACE_BLOCKS.
static uint32_t lasting[MAX_BLOCKS]; // Where each page after the arena starts.

static uint32_t name_pages(void) {
    uint32_t block = 0, at = 0, sizes = 2166136261u;
    DWORD end = 0;
    for (unsigned page = arena_pages; page < base_pages; ++page) {
        DWORD start = page_start(page);
        if (start >= IMAGE_START && start < IMAGE_END) {
            lasting[page - arena_pages] = start;
            continue;
        }
        at = start == end ? at + PAGE : PLACE_BLOCKS + block++ * PLACE_BLOCK;
        end = start + page_size(page);
        lasting[page - arena_pages] = at;
        sizes = ((sizes ^ at) * 16777619u ^ page_size(page)) * 16777619u;
    }
    return sizes;
}

static uint32_t to_file(uint32_t place) {
    unsigned page = place / REPAIR_WORDS;
    return page < arena_pages ? PLACE_ARENA + place * 4
                              : lasting[page - arena_pages] + place % REPAIR_WORDS * 4;
}

// FALSE for a place this build doesn't keep.
static BOOL from_file(uint32_t at, uint32_t *place) {
    static unsigned last;
    if (at % 4)
        return FALSE;
    if (at >= PLACE_ARENA && at - PLACE_ARENA < arena_pages * PAGE) {
        *place = (at - PLACE_ARENA) / 4;
        return TRUE;
    }
    unsigned count = base_pages - arena_pages;
    for (unsigned i = 0; i < count; ++i) {
        unsigned n = (last + i) % count;
        if (at - lasting[n] < page_size(arena_pages + n)) {
            last = n;
            *place = (arena_pages + n) * REPAIR_WORDS + (at - lasting[n]) / 4;
            return TRUE;
        }
    }
    return FALSE;
}

void repair_alone(void) {
    enabled = TRUE;
    trace = GetEnvironmentVariableA("PODRACE_PC_TRACE", NULL, 0) != 0;
}

unsigned state_base(void) { return base_lost ? 0 : epoch; }

BOOL state_build(unsigned frame, uint32_t reason, uint32_t level, uint32_t hash, uint8_t **data,
                 uint32_t *size) {
    int flag;
    if (!state_base() || base_pages - arena_pages > MAX_BLOCKS)
        return FALSE;
    building_state = TRUE;
    BOOL fits = gather(frame, &flag) == WHY_NOTHING;
    building_state = FALSE;
    uint32_t fixes = fix_words.used / 4, at = 0;
    // A run's head becomes two words, and a run has at least one more.
    uint32_t *out = fits ? malloc(sizeof(StateHead) + (run_words.used * 3 / 2 + fixes * STATE_FIX_WORDS) * 4)
                         : NULL;
    if (out) {
        uint32_t layout = name_pages();
        at = sizeof(StateHead) / 4;
        for (uint32_t i = 0; i < run_words.used;) {
            uint32_t head = run_words.words[i++], count = (head & 127) + 1;
            out[at++] = to_file(head >> 7);
            out[at++] = count;
            memcpy(out + at, run_words.words + i, count * 4);
            at += count;
            i += count;
        }
        StateHead head = {
            .frame = frame,
            .base = epoch,
            .reason = reason,
            .level = level,
            .hash = hash,
            .flag = (uint32_t)flag,
            .arena = page_start(0),
            .arena_size = arena_pages * PAGE,
            .layout = layout,
            .runs = at - sizeof(StateHead) / 4,
            .fixes = fixes,
        };
        memcpy(out, &head, sizeof(head));
        for (uint32_t i = 0; i < fixes; ++i) {
            const RepairFix *f = (const RepairFix *)fix_words.words + i;
            out[at++] = to_file(f->place);
            out[at++] = f->kind;
            out[at++] = f->kind == FIX_BLOCK   ? to_file(f->from * REPAIR_WORDS) + f->value
                        : f->kind == FIX_ALIAS ? to_file(f->from)
                                               : 0;
        }
        *data = (uint8_t *)out;
        *size = at * 4;
    }
    free(run_words.words);
    free(fix_words.words);
    return out != NULL;
}

// A state from a file in this build's own terms.
static BOOL read_state(const StateHead *head, const uint32_t *words, RepairWords *runs, RepairFix *fixes,
                       uint32_t *fix_count) {
    uint32_t run = 0, place;
    for (uint32_t i = 0; i < head->runs;) {
        uint32_t at = words[i++], count = words[i++];
        for (uint32_t n = 0; n < count; ++n, ++i)
            if (from_file(at + n * 4, &place))
                repair_change(runs, &run, place, words[i]);
            else if (at + n * 4 >= IMAGE_END)
                return FALSE; // A global this build leaves alone is all that may be missing.
    }
    const uint32_t *f = words + head->runs;
    for (uint32_t i = 0; i < head->fixes; ++i, f += STATE_FIX_WORDS) {
        RepairFix fix = {.kind = f[1]};
        if (!from_file(f[0], &fix.place)) {
            if (f[0] >= IMAGE_END)
                return FALSE;
            continue;
        }
        if (fix.kind == FIX_BLOCK) {
            if (!from_file(f[2] & ~3u, &place))
                return FALSE;
            fix.from = place / REPAIR_WORDS;
            fix.value = place % REPAIR_WORDS * 4 + f[2] % 4;
        } else if (fix.kind == FIX_ALIAS ? !from_file(f[2], &fix.from) : fix.kind != FIX_OWN) {
            return FALSE;
        }
        fixes[(*fix_count)++] = fix;
    }
    return !runs->full;
}

BOOL state_apply(const StateHead *head, const uint8_t *data, const char **why) {
    *why = "the memory is laid out differently";
    if (state_base() != head->base || snapshot_pages() != base_pages ||
        base_pages - arena_pages > MAX_BLOCKS || head->arena != page_start(0) ||
        head->arena_size != arena_pages * PAGE || head->layout != name_pages())
        return FALSE;
    uint32_t bytes = (head->runs + head->fixes * STATE_FIX_WORDS) * 4, fix_count = 0;
    uint32_t *words = malloc(bytes + 4);
    RepairFix *fixes = malloc((head->fixes + 1) * sizeof(*fixes));
    DWORD *values = malloc((head->fixes + 1) * sizeof(*values));
    RepairWords runs = {0};
    BOOL ok = words && fixes && values;
    if (ok) {
        memcpy(words, data, bytes); // It may not be aligned in the file.
        memset(&region, 0, sizeof(region));
        *why = "it has a place this Podrace doesn't know";
        ok = read_state(head, words, &runs, fixes, &fix_count);
    }
    if (ok) {
        *why = "an address has no match in this game";
        ok = match_fixes(fixes, fix_count, values);
    }
    ok = ok && restore(runs.words, runs.used, fixes, fix_count, values);
    free(runs.words);
    free(values);
    free(fixes);
    free(words);
    if (ok)
        *why = NULL;
    return ok;
}

// --- What happens when --------------------------------------------------------

// Shared with the network thread, under the link's lock.
static enum { IDLE, WANTED, SENDING, WAITING, REPLAYING, OVER } phase;
static RepairSender sender;
static RepairReceiver receiver;
static RepairReport report; // The guest's, repeated until the host has finished with it.
static BOOL reporting;
static double reported_at;
static RepairReport result; // The host's copy of the guest's last word on seq.
static RepairAnswer answer;
static unsigned answers; // How often the answer is still to be sent.
static double answered_at;
static BOOL refused; // The partner has given up.
static unsigned refused_reason;

// The game thread's.
static double started;
static unsigned mismatch, through, image_frame, failed, repairs, starts[BURST], start_count;
static uint32_t cause, audit_cause;
static BOOL told, differed;
static unsigned test_frames[8], test_count;

void repair_init(const RepairLink *link) {
    char value[80];
    game = *link;
    trace = GetEnvironmentVariableA("PODRACE_PC_TRACE", NULL, 0) != 0;
    enabled = !(GetEnvironmentVariableA("PODRACE_PC_REPAIR", value, sizeof(value)) == 1 && value[0] == '0');
    DWORD size = GetEnvironmentVariableA("PODRACE_PC_TEST_DIVERGE", value, sizeof(value));
    for (char *at = value; size && size < sizeof(value) && *at && test_count < ARRAYSIZE(test_frames);) {
        char *end;
        test_frames[test_count++] = strtoul(at, &end, 10);
        at = *end == ',' ? end + 1 : "";
    }
}

static void fill_head(RepairHead *head, unsigned kind, unsigned number) {
    head->magic = REPAIR_MAGIC;
    memcpy(head->run, game.local->run, sizeof(head->run));
    memcpy(head->token, game.local->token, sizeof(head->token));
    head->kind = kind;
    head->seq = number;
}

static void send_answer(unsigned number, unsigned reason) {
    answer.reason = reason;
    fill_head(&answer.head, REPAIR_ANSWER, number);
    answers = reason ? ANSWERS : 1;
    answered_at = 0;
}

static void send_report(unsigned kind, unsigned reason) {
    report.phase = kind;
    report.reason = reason;
    report.through = kind == REPAIR_DONE ? through : 0;
    report.cause = kind == REPAIR_DONE ? cause : 0;
    report.count = 0;
    fill_head(&report.head, REPAIR_REPORT, seq);
    reporting = TRUE;
    reported_at = 0;
}

BOOL repair_enabled(void) { return enabled; }
BOOL repair_active(void) { return phase != IDLE && phase != OVER; }
BOOL repair_pending(void) { return game.seat && phase == WAITING; }

BOOL repair_busy(void) {
    return (phase == SENDING && sender.held < sender.count) || reporting || answers;
}

static void receive_data(const void *packet, unsigned size) {
    // The first chunk can beat the hash that shows why it was sent.
    if ((phase != IDLE && phase != WAITING) || ((const RepairHead *)packet)->seq != seq ||
        !repair_chunk(&receiver, packet, size))
        return;
    report.phase = REPAIR_RECEIVING;
    report.reason = report.through = report.cause = 0;
    report.count = receiver.count;
    memcpy(report.held, receiver.have, sizeof(receiver.have));
    fill_head(&report.head, REPAIR_REPORT, seq);
    reporting = TRUE;
    // Some of these get lost, so one for each few chunks. The last can't wait.
    if (repair_complete(&receiver) || receiver.held % 4 == 0)
        reported_at = 0;
}

static void receive_answer(const RepairAnswer *a) {
    if (a->reason) {
        refused = TRUE;
        refused_reason = a->reason;
        reporting = FALSE;
    } else if (report.head.seq == a->head.seq && report.phase != REPAIR_RECEIVING) {
        reporting = FALSE;
    }
}

static void receive_report(const RepairReport *r) {
    if (r->phase == REPAIR_REFUSED) {
        refused = TRUE;
        refused_reason = r->reason;
        send_answer(r->head.seq, 0);
    } else if (r->head.seq < seq) {
        send_answer(r->head.seq, 0);
    } else if (r->head.seq == seq && phase == SENDING) {
        if (r->phase == REPAIR_RECEIVING)
            repair_acked(&sender, r);
        else
            result = *r;
    }
}

BOOL repair_receive(const void *packet, unsigned size, const uint32_t token[2]) {
    const RepairHead *head = packet;
    if (size < sizeof(*head) || head->magic != REPAIR_MAGIC)
        return FALSE;
    if (memcmp(head->run, game.local->run, sizeof(head->run)) ||
        memcmp(head->token, token, sizeof(head->token)))
        return TRUE;
    if (game.seat && head->kind == REPAIR_DATA)
        receive_data(packet, size);
    else if (game.seat && head->kind == REPAIR_ANSWER && size == sizeof(RepairAnswer))
        receive_answer(packet);
    else if (!game.seat && head->kind == REPAIR_REPORT && repair_valid_report(packet, size))
        receive_report(packet);
    return TRUE;
}

unsigned repair_poll(void *packet, double now, int ping) {
    if (answers && now - answered_at >= REPEAT_MS) {
        --answers;
        answered_at = now;
        memcpy(packet, &answer, sizeof(answer));
        return sizeof(answer);
    }
    if (reporting && now - reported_at >= REPEAT_MS) {
        reported_at = now;
        memcpy(packet, &report, sizeof(report));
        return sizeof(report);
    }
    if (phase != SENDING)
        return 0;
    unsigned size = repair_next(&sender, now, REPEAT_MS + 1.5 * (ping < 0 ? 200 : ping), packet);
    if (size)
        fill_head(packet, REPAIR_DATA, seq);
    return size;
}

static void give_up(unsigned reason) {
    phase = OVER;
    fprintf(stderr, "Podrace PC: desync at frame %u not repaired: %s\n", mismatch, reason_text(reason));
    fflush(stderr);
    replay_event(REPLAY_GAVE_UP, game.seat, mismatch, *game.live, 0, reason);
    if (game.seat)
        send_report(REPAIR_REFUSED, reason);
    else
        send_answer(seq, reason);
}

static unsigned blocked(void) {
    if (!enabled || !game.local->rollback || !game.peer->rollback || !link_predicting())
        return WHY_OFF;
    return !epoch || !*game.first || base_lost || mismatch <= epoch ? WHY_LOAD : WHY_NOTHING;
}

int repair_mismatch(unsigned frame) {
    // The host may still hold hashes from before the guest's repair. The guest has replaced its own.
    if (phase != IDLE || (!game.seat && frame <= through))
        return REPAIR_KNOWN;
    mismatch = frame;
    started = pacing_now_ms();
    unsigned reason = blocked();
    if (reason == WHY_LOAD && !base_lost) {
        // There is nothing to repair from until a room begins.
        BOOL news = !loose || frame > loose + 1;
        if (!owed) // Now, as the run may end before the repair.
            replay_event(REPLAY_DESYNC, game.seat, frame, frame, 0, 0);
        owed = TRUE;
        if (news)
            loose_since = frame;
        loose = frame;
        if (frame - loose_since < LOOSE_FRAMES) {
            if (news)
                fprintf(stderr, "Podrace PC: the games differ at frame %u, to repair in the next room\n",
                        frame);
            return REPAIR_KNOWN;
        }
    }
    if (owed)
        drifted = epoch;
    else
        replay_event(REPLAY_DESYNC, game.seat, frame, frame, 0, 0);
    owed = FALSE;
    if (!reason && start_count >= BURST && frame - starts[start_count % BURST] < BURST_FRAMES)
        reason = WHY_OFTEN;
    if (reason) {
        told = TRUE;
        give_up(reason);
        return REPAIR_IMPOSSIBLE;
    }
    starts[start_count++ % BURST] = frame;
    failed = 0;
    phase = game.seat ? WAITING : WANTED;
    return REPAIR_STARTED;
}

// The state that is compared every frame can come to match by itself while the rest still differs.
BOOL repair_owed(unsigned frame) { return owed && epoch && frame > epoch && *game.first; }

uint32_t repair_seed(unsigned frame, unsigned i) { return (frame + i) * 0x9e3779b1u; }

// Setting up a room draws from the random numbers to place and time things. Both games have compared
// every step up to this one, so they owe a repair together or not at all.
BOOL repair_reseed(unsigned frame) {
    if (!owed)
        return FALSE;
    for (unsigned i = 0; i < ROOM_SEEDS; ++i)
        *(DWORD *)replay_seeds[i] = repair_seed(frame, i);
    fprintf(stderr, "Podrace PC: the games load a room apart at frame %u, with the same random numbers\n",
            frame);
    return TRUE;
}

void repair_drift(unsigned frame) {
    if (!game.seat && frame <= through)
        return; // The guest has replaced it since.
    // Each part is audited once in AUDIT_GROUPS frames, so these cover the room's beginning.
    if (epoch && frame <= epoch + AUDIT_GROUPS)
        drifted = epoch;
    uint32_t part = 1u << (CAUSE_AUDIT + frame % AUDIT_GROUPS);
    // The caller logs a part's first difference only.
    if (repairs && phase == IDLE && !(audit_cause & part))
        fprintf(stderr, "PC audit frame %u %s differs after a repair\n", frame, audit_name(frame));
    audit_cause |= part;
}

BOOL repair_gave_up(void) {
    BOOL news = phase == OVER && !told;
    told |= news;
    return news;
}

void repair_cause_text(uint32_t mask, char *out, unsigned size) {
    unsigned used = 0;
    snprintf(out, size, "nothing found");
    for (unsigned i = 0; i < 32; ++i) {
        const char *name = i < ARRAYSIZE(causes) ? causes[i]
                           : i >= CAUSE_AUDIT    ? audit_name(i - CAUSE_AUDIT)
                                                 : NULL;
        if ((mask >> i & 1) && name && used < size)
            used += snprintf(out + used, size - used, "%s%s", used ? "," : "", name);
    }
}

static void finished(unsigned bytes) {
    char what[240], message[120];
    ++repairs;
    ++seq;
    phase = IDLE;
    audit_cause = 0;
    repair_cause_text(cause, what, sizeof(what));
    fprintf(stderr,
            "Podrace PC: repaired desync %u: the games differed at frame %u, %s took the host's state "
            "at frame %u and matched again through frame %u, cause=%s bytes=%u ms=%.0f\n",
            repairs, mismatch, game.seat ? "this game" : "the partner's game", image_frame, through, what,
            bytes, pacing_now_ms() - started);
    fflush(stderr);
    replay_event(REPLAY_REPAIRED, game.seat, mismatch, image_frame, through, cause);
    snprintf(message, sizeof(message), "lk {\"status\":\"repaired\",\"detail\":\"frame %u\"}\n", mismatch);
    DWORD written;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), message, (DWORD)strlen(message), &written, NULL);
}

// Another attempt with a newer frame, or the end of it.
static void attempt_failed(unsigned reason) {
    fprintf(stderr, "Podrace PC: repair attempt %u failed: %s\n", seq, reason_text(reason));
    // A number that looks like an address on one frame rarely does on the next.
    if ((reason != WHY_LATE && reason != WHY_DIFFERS && reason != WHY_ADDRESS) || ++failed == BURST) {
        give_up(reason == WHY_DIFFERS && uneven() ? WHY_OLDER : reason);
        return;
    }
    if (game.seat) {
        send_report(REPAIR_RETRY, reason);
        repair_forget(&receiver);
        phase = WAITING;
    } else {
        phase = WANTED;
    }
    ++seq;
}

// The newest frame that both players' real pads led to. A step's snapshot is saved when it runs,
// so that can be the one before the step that is about to. The guest may be waiting at a load and
// go no further, so prefer a frame that it's known to have reached.
static unsigned newest_confirmed(void) {
    unsigned reached = game.peer->confirmed, newest = 0;
    for (unsigned frame = *game.confirmed; *game.first && frame > epoch && frame >= *game.first; --frame) {
        if (snapshot_has(frame)) {
            if (frame <= reached)
                return frame;
            newest = newest ? newest : frame;
        } else if (newest) {
            break;
        } else if (*game.confirmed - frame > WINDOW) {
            break;
        }
    }
    return newest;
}

static void send_image(void) {
    double before = pacing_now_ms();
    uint8_t *data = NULL;
    uint32_t total = 0;
    unsigned frame = newest_confirmed(), reason = blocked();
    // A room's first step can be confirmed before its state is saved.
    if (!reason && !frame && pacing_now_ms() - started < PATIENCE_MS) {
        if (trace)
            fprintf(stderr, "PC repair %u waits for a state after frame %u\n", seq, epoch);
        return;
    }
    if (!reason)
        reason = frame ? build(frame, &data, &total) : WHY_LOAD;
    if (reason) {
        give_up(reason);
        return;
    }
    image_frame = frame;
    free(sender.data);
    repair_send(&sender, data, total, pacing_now_ms());
    memset(&result, 0, sizeof(result));
    phase = SENDING;
    if (trace)
        fprintf(stderr,
                "PC repair %u sends frame %u: %u bytes, %u words in %u pages, %u addresses, "
                "%u pages touched since frame %u, build_us=%.0f\n",
                seq, frame, (unsigned)total, built.words, built.pages, built.addresses, touched, epoch,
                (pacing_now_ms() - before) * 1000);
}

static void host_step(void) {
    if (phase == WANTED) {
        send_image();
    } else if (result.phase == REPAIR_DONE) {
        // A hash that the guest replaced can't be newer than its own last frame.
        unsigned last = game.local->last + HISTORY;
        through = result.through < last ? result.through : last;
        cause = result.cause | audit_cause;
        if (trace)
            fprintf(stderr, "PC repair %u took %u packets for %u chunks\n", seq, (unsigned)sender.sends,
                    (unsigned)sender.count);
        send_answer(seq, 0);
        finished(sender.total);
    } else if (result.phase == REPAIR_RETRY) {
        send_answer(seq, 0);
        attempt_failed(result.reason);
    } else if (pacing_now_ms() - started > PATIENCE_MS) {
        give_up(WHY_TIME);
    }
}

// Back at the present. The hashes that went out are the old game's, so replace them.
static void check_replay(void) {
    Packet *local = game.local;
    const Packet *peer = game.peer;
    // Past these the replay has used predicted pads, or hasn't got there yet.
    for (unsigned f = image_frame; f <= local->confirmed && f <= *game.confirmed + 1; ++f) {
        unsigned i = f % HISTORY;
        local->hash[i] = game.hashes[i];
        local->audit[i] = game.audits[i];
        if (f <= peer->confirmed && peer->confirmed - f < HISTORY &&
            (local->hash[i] != peer->hash[i] || local->audit[i] != peer->audit[i])) {
            if (!differed)
                fprintf(stderr, "PC repair %u still differs at frame %u: %08x/%08x %s %04x/%04x\n", seq, f,
                        (unsigned)local->hash[i], (unsigned)peer->hash[i], audit_name(f), local->audit[i],
                        peer->audit[i]);
            differed = TRUE;
        }
    }
    if (differed) {
        attempt_failed(WHY_DIFFERS);
        return;
    }
    through = local->confirmed;
    cause |= audit_cause;
    unsigned bytes = receiver.total;
    send_report(REPAIR_DONE, 0);
    repair_forget(&receiver);
    finished(bytes);
}

// The network thread leaves a complete message alone, so this needs no lock.
static BOOL apply_image(void) {
    // The host can be a few frames ahead. Wait until this game has reached the frame too.
    const RepairImage *image = (const void *)receiver.data;
    if (receiver.total >= sizeof(*image) && image->frame > *game.live &&
        image->frame - *game.live < LATEST && pacing_now_ms() - started < PATIENCE_MS)
        return FALSE;
    // The host has played this frame, so its pad is on the way.
    if (receiver.total >= sizeof(*image) && !game.pads_ready(image->index[1][0]) &&
        pacing_now_ms() - started < PATIENCE_MS)
        return FALSE;
    double before = pacing_now_ms();
    unsigned live = *game.live;
    cause = 0;
    unsigned reason = apply(&receiver, &image_frame, &cause);
    if (reason && !keeping) {
        attempt_failed(reason);
        return FALSE;
    }
    if (trace)
        fprintf(stderr, "PC repair %u applies frame %u at frame %u: %u bytes, apply_us=%.0f\n", seq,
                image_frame, live, (unsigned)receiver.total, (pacing_now_ms() - before) * 1000);
    differed = reason != WHY_NOTHING;
    phase = REPLAYING;
    *game.first = *game.cursor = image_frame;
    *game.confirmed = image_frame - 1;
    return TRUE;
}

BOOL repair_step(void) {
    if (phase == IDLE || phase == OVER)
        return FALSE;
    BOOL ready = FALSE;
    EnterCriticalSection(game.lock);
    if (refused)
        give_up(refused_reason);
    else if (!game.seat)
        host_step();
    else if (phase == REPLAYING)
        check_replay();
    else if (repair_complete(&receiver))
        ready = TRUE;
    else if (pacing_now_ms() - started > PATIENCE_MS)
        give_up(WHY_TIME);
    if (ready)
        ready = apply_image();
    LeaveCriticalSection(game.lock);
    return ready;
}

unsigned repair_count(void) { return repairs; }

const char *repair_notice(int ping) {
    static char text[16];
    static double until;
    static unsigned shown;
    if (phase != IDLE && phase != OVER)
        return "REPAIRING";
    if (!repairs)
        return NULL;
    double now = pacing_now_ms();
    if (shown != repairs) {
        shown = repairs;
        until = now + 10000;
    }
    if (ping < 0 || now < until)
        snprintf(text, sizeof(text), "REPAIRED %u", repairs);
    else
        snprintf(text, sizeof(text), "%u ms REPAIRED", ping > 999 ? 999u : (unsigned)ping);
    return text;
}

// PODRACE_PC_TEST_DIVERGE=FRAME[,FRAME...] changes the game itself on those frames: a player's
// place, the random numbers and one word in every audited part of the level.
void repair_diverge(unsigned frame) {
    for (unsigned i = 0; i < test_count; ++i) {
        if (frame != test_frames[i])
            continue;
        BYTE *player = ((BYTE **)0x78b2b4)[1];
        if (player)
            *(float *)(player + 0x68) += 0.25f;
        *(DWORD *)0x76b024 ^= 0x5a5a;
        for (unsigned group = 0; group < AUDIT_GROUPS; ++group)
            audit_test_drift(group);
    }
}

// PODRACE_PC_TEST_DUMP=N writes the image of every Nth confirmed frame F to image-F.bin, for
// image-diff.py: a page count and the flag, each page's address and size, then the pages.
void repair_test_dump(unsigned confirmed) {
    static int every = -1;
    static unsigned last;
    if (every < 0)
        every = getenv("PODRACE_PC_TEST_DUMP") ? atoi(getenv("PODRACE_PC_TEST_DUMP")) : 0;
    unsigned frame = every > 0 ? confirmed - confirmed % every : 0;
    if (frame == last || !*game.first || frame < *game.first || !snapshot_has(frame))
        return;
    last = frame;
    unsigned count = snapshot_pages();
    const BYTE **pages = malloc(count * sizeof(*pages));
    char name[40];
    snprintf(name, sizeof(name), "image-%u.bin", frame);
    FILE *file = fopen(name, "wb");
    if (pages && file) {
        static const BYTE zero[PAGE];
        const DWORD head[] = {count, snapshot_view(frame, pages)};
        fwrite(head, sizeof(head), 1, file);
        for (unsigned i = 0; i < count; ++i) {
            const DWORD about[] = {page_start(i), page_size(i)};
            fwrite(about, sizeof(about), 1, file);
        }
        for (unsigned i = 0; i < count; ++i) {
            fwrite(pages[i], 1, page_size(i), file);
            fwrite(zero, 1, PAGE - page_size(i), file);
        }
    }
    if (file)
        fclose(file);
    free(pages);
}
