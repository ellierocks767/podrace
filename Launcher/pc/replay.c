// SPDX-License-Identifier: GPL-2.0-or-later
// Plays a replay back and says whether the game did the same again. Where it didn't, the next state
// in the file that fits puts it right, so that one difference doesn't cost the rest of the run.
#include "replay.h"
#include "mods.h"
#include "pad-word.h"
#include "repair.h"
#include "snapshot.h"
#include "tour.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { DESYNC_WORDS = 6, MAX_DESYNCS = 64 };
enum { VERIFIED = 0, FAILED = 5, CORRECTED = 6 }; // How the process ends. An unchecked one is CORRECTED.

const uintptr_t replay_seeds[ROOM_SEEDS] = {0x76b024, 0x77a51c, 0x77a624, 0x789db0, 0x798d5c, 0x2c1b588};

static void say(const char *format, ...) {
    va_list args;
    va_start(args, format);
    fputs("Podrace PC: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    fflush(stderr);
    va_end(args);
}

void tell_launcher(const char *status, const char *format, ...) {
    char detail[320], line[400];
    va_list args;
    va_start(args, format);
    vsnprintf(detail, sizeof(detail), format, args);
    va_end(args);
    snprintf(line, sizeof(line), "lk {\"status\":\"%s\",\"detail\":\"%s\"}\n", status, detail);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written;
    if (out && out != INVALID_HANDLE_VALUE)
        WriteFile(out, line, (DWORD)strlen(line), &written, NULL);
}

// Normalize a Unix absolute path to Z:\... when running under Wine so CLI tests
// and launchers can pass either form.
static BOOL resolve_env_path(const WCHAR *var, WCHAR *out, DWORD cap) {
    WCHAR raw[4096];
    DWORD n = GetEnvironmentVariableW(var, raw, (DWORD)(sizeof(raw) / sizeof(raw[0])));
    if (!n || n >= (DWORD)(sizeof(raw) / sizeof(raw[0])))
        return FALSE;
    BOOL wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != NULL;
    if (wine && raw[0] == L'/') {
        if (n + 3 > cap)
            return FALSE;
        out[0] = L'Z';
        out[1] = L':';
        for (DWORD i = 0; i <= n; ++i)
            out[2 + i] = raw[i] == L'/' ? L'\\' : raw[i];
        return TRUE;
    }
    if (n + 1 > cap)
        return FALSE;
    memcpy(out, raw, (n + 1) * sizeof(WCHAR));
    return TRUE;
}

uint32_t game_state(uint32_t words[STATE_WORDS]) {
    struct {
        uint32_t level, cutscene, menu, paused, first_seed, nu_seed;
        struct {
            uint32_t flags, action, health;
            float position[3];
        } player[2];
    } state = {
        .level = (uint32_t)-1,
        .cutscene = *(DWORD *)0x32a02e8,
        .menu = *(DWORD *)0x77b248,
        .paused = *(DWORD *)0x78b348,
        .first_seed = *(DWORD *)0x76b024,
        .nu_seed = *(DWORD *)0x2c1b588,
    };
    _Static_assert(sizeof(state) == STATE_WORDS * 4, "The hash must not include padding");
    BYTE *level = *(BYTE **)0x7731fc;
    if (level)
        state.level = *(DWORD *)(level + 0x198);
    for (unsigned i = 0; i < 2; ++i) {
        BYTE *player = ((BYTE **)0x78b2b4)[i];
        if (level && player) {
            state.player[i].flags = *(DWORD *)(player + 0x204);
            state.player[i].action = *(DWORD *)(player + 0xf14);
            state.player[i].health = 0x10000u | *(WORD *)(player + 0x1070);
            memcpy(state.player[i].position, player + 0x68, sizeof(state.player[i].position));
        }
    }
    memcpy(words, &state, sizeof(state));
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < sizeof(state); ++i)
        hash = (hash ^ ((const BYTE *)&state)[i]) * 16777619u; // FNV-1a.
    return mods_hash(hash);
}

// --- The file ------------------------------------------------------------------------------------

typedef struct {
    uint32_t frame, hash;
    const uint8_t *words; // The state it's the hash of, or NULL.
} Check;
typedef struct {
    StateHead head;
    const uint8_t *data;
} State;

static uint8_t *file_data; // Kept, as states and rooms point into it.
static uint16_t (*pads)[2];
static Check *checks;
static State *states;
static const uint8_t **rooms;
static uint32_t frame_count, check_count, state_count, room_count;
static uint32_t pads_room, checks_room, states_room, rooms_room;
static uint32_t desyncs[MAX_DESYNCS][DESYNC_WORDS];
static unsigned desync_count;
static char note[200]; // Ends every line about the result.

static BOOL grow(void *array, uint32_t *room, uint32_t need, size_t size) {
    if (need <= *room)
        return TRUE;
    uint32_t next = *room ? *room : 256;
    while (next < need)
        next *= 2;
    void *mem = realloc(*(void **)array, next * size);
    if (!mem)
        return FALSE;
    *(void **)array = mem;
    *room = next;
    return TRUE;
}

static BOOL load_frames(const PodpChunk *c) {
    if (c->size < 8)
        return FALSE;
    uint32_t first = get_u32(c->data), frames = get_u16(c->data + 4), hashes = get_u16(c->data + 6);
    if (c->size != 8 + frames * 4 + hashes * 8 || first != frame_count + 1 ||
        !grow(&pads, &pads_room, frame_count + frames, sizeof(*pads)) ||
        !grow(&checks, &checks_room, check_count + hashes, sizeof(*checks)))
        return FALSE;
    const uint8_t *p = c->data + 8;
    for (uint32_t i = 0; i < frames; ++i, p += 4) {
        uint16_t *pad = pads[frame_count + i];
        pad[0] = get_u16(p);
        pad[1] = get_u16(p + 2);
        if (!pad_valid(pad[0]) || !pad_valid(pad[1]))
            return FALSE;
    }
    frame_count += frames;
    for (uint32_t i = 0; i < hashes; ++i, p += 8) {
        uint32_t frame = get_u32(p);
        if (frame >= first && frame <= frame_count &&
            (!check_count || frame > checks[check_count - 1].frame))
            checks[check_count++] = (Check){frame, get_u32(p + 4), NULL};
    }
    return TRUE;
}

static void load_summary(const PodpChunk *c) {
    static uint32_t at; // Both come in order, a summary after its frames or before.
    for (uint32_t i = 0; i + SUMMARY_BYTES <= c->size; i += SUMMARY_BYTES) {
        uint32_t frame = get_u32(c->data + i);
        while (at < check_count && checks[at].frame < frame)
            ++at;
        if (at < check_count && checks[at].frame == frame)
            checks[at].words = c->data + i + 8;
    }
}

enum { WHOLE, STOPS_EARLY, DAMAGED };

// Reads up to the footer, or to where the file stops making sense.
static int load_chunks(PodpReader *r) {
    PodpChunk c;
    while (podp_next(r, &c)) {
        StateHead head;
        if (c.tag == PODP_FOOTER)
            return c.size >= 4 && get_u32(c.data) == frame_count ? WHOLE : DAMAGED;
        if (c.tag == PODP_FRAMES) {
            if (!load_frames(&c))
                return DAMAGED;
        } else if (c.tag == PODP_SUMMARY) {
            load_summary(&c);
        } else if (c.tag == PODP_DESYNC && c.size >= DESYNC_WORDS * 4 && desync_count < MAX_DESYNCS) {
            for (unsigned i = 0; i < DESYNC_WORDS; ++i)
                desyncs[desync_count][i] = get_u32(c.data + i * 4);
            ++desync_count;
        } else if (c.tag == PODP_ROOM && c.size >= ROOM_WORDS * 4) {
            if (!grow(&rooms, &rooms_room, room_count + 1, sizeof(*rooms)))
                return STOPS_EARLY;
            rooms[room_count++] = c.data;
        } else if (podp_state(&c, &head)) {
            if (!grow(&states, &states_room, state_count + 1, sizeof(*states)))
                return STOPS_EARLY;
            states[state_count++] = (State){head, c.data};
        }
    }
    return r->damaged ? DAMAGED : STOPS_EARLY;
}

// The guest's file still holds the pads and hashes of the steps that its repair replaced. Its game
// is the host's from the first state after that.
static void settle_repairs(void) {
    for (unsigned i = 0; i < desync_count; ++i) {
        uint32_t *d = desyncs[i];
        for (uint32_t s = 0; d[0] == REPLAY_REPAIRED && s < state_count; ++s)
            if (states[s].head.reason == STATE_REPAIR && states[s].head.frame > d[4]) {
                if (states[s].head.frame - d[4] < 60)
                    d[4] = states[s].head.frame - 1;
                break;
            }
    }
}

// Whether the recording took the host's state here. A file can call any state a repair, but one that
// names the repair can't end as a clean run.
static BOOL repaired_at(uint32_t frame) {
    for (unsigned i = 0; i < desync_count; ++i) {
        const uint32_t *d = desyncs[i];
        if (d[0] == REPLAY_REPAIRED && d[1] == 1 && frame >= d[3] && frame <= d[4] + 1)
            return TRUE;
    }
    return FALSE;
}

static BOOL replaced(uint32_t frame) {
    for (unsigned i = 0; i < desync_count; ++i) {
        const uint32_t *d = desyncs[i];
        if (d[0] == REPLAY_REPAIRED && d[1] == 1 && frame >= d[2] && frame <= d[4])
            return TRUE;
    }
    return FALSE;
}

static void describe(const PodpReader *r, int end) {
    unsigned found = 0, repaired = 0;
    for (unsigned i = 0; i < desync_count; ++i) {
        const uint32_t *d = desyncs[i];
        found += d[0] == REPLAY_DESYNC;
        repaired += d[0] == REPLAY_REPAIRED;
        say("replay %s frame=%u at=%u through=%u cause=%08x",
            d[0] == REPLAY_DESYNC     ? "desync found"
            : d[0] == REPLAY_REPAIRED ? "desync repaired"
                                      : "desync not repaired",
            d[2], d[3], d[4], d[5]);
    }
    if (desync_count || r->version == 3)
        snprintf(note, sizeof(note), "; NOT A CLEAN RUN: the games desynced %u time%s, %u repaired",
                 found, found == 1 ? "" : "s", repaired);
    size_t used = strlen(note);
    if (end == STOPS_EARLY)
        snprintf(note + used, sizeof(note) - used, "; the recording stops early");
    if (end == DAMAGED)
        snprintf(note + used, sizeof(note) - used,
                 "; the file is damaged, so nothing after %u:%02u could be checked",
                 frame_count / 3600, frame_count / 60 % 60);
}

// --- Playing it ----------------------------------------------------------------------------------

static BOOL playing, fast, strict;
// A state writes to the game's memory, addresses and all, so a file made for it could take over the
// PC. The launcher says when the player trusts who made it.
static BOOL trusted;
static uint32_t frame, next_check, next_state, next_base, next_room;
static uint32_t checked, skipped, differences, corrections;
static BOOL apart; // The game isn't where the file says.
static uint32_t first_apart;
static char first_what[200];
static int *step_flag;

static DWORD WINAPI playback_commands(void *unused) {
    (void)unused;
    char buffer[256], chunk[256];
    DWORD size;
    unsigned used = 0;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), chunk, sizeof(chunk), &size, NULL) && size) {
        for (DWORD i = 0; i < size; ++i) {
            if (chunk[i] == '\r')
                continue;
            if (chunk[i] != '\n') {
                if (used < sizeof(buffer) - 1)
                    buffer[used++] = chunk[i];
                continue;
            }
            buffer[used] = 0;
            char quote;
            if (sscanf(buffer, "lk { \"stop\" : %c", &quote) == 1 && quote == '"') {
                tell_launcher("ended", "stopped");
                TerminateProcess(GetCurrentProcess(), 0);
            }
            used = 0;
        }
    }
    return 0;
}

static BOOL refuse(HANDLE file, const char *why) {
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    say("%s", why);
    tell_launcher("ended", "%s", why);
    return FALSE;
}

static BOOL init_playback(const WCHAR *path) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return refuse(file, "Could not open the replay file");
    LARGE_INTEGER size;
    DWORD got = 0;
    if (!GetFileSizeEx(file, &size) || size.QuadPart < PODP_HEADER_SIZE || size.QuadPart > 1 << 30 ||
        !(file_data = malloc((size_t)size.QuadPart)) ||
        !ReadFile(file, file_data, (DWORD)size.QuadPart, &got, NULL) || got != size.QuadPart)
        return refuse(file, "Replay file is invalid or empty");
    PodpReader r;
    if (!memcmp(file_data, "PODR", 4))
        return refuse(file, "This is a GameCube replay, not a PC replay");
    if (!podp_open(&r, file_data, got))
        return refuse(file, r.version > PODP_VERSION ? "This replay needs a newer Podrace"
                                                     : "Unsupported PC replay format");
    CloseHandle(file);
    int end = load_chunks(&r);
    if (!frame_count)
        return refuse(INVALID_HANDLE_VALUE, "Replay contains no frames");
    settle_repairs();
    describe(&r, end);

    fast = GetEnvironmentVariableW(L"PODRACE_PC_REPLAY_FAST", NULL, 0) != 0;
    strict = GetEnvironmentVariableW(L"PODRACE_PC_REPLAY_STRICT", NULL, 0) != 0;
    trusted = GetEnvironmentVariableW(L"PODRACE_PC_REPLAY_STATES", NULL, 0) != 0;
    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE) {
        HANDLE t = CreateThread(NULL, 64 * 1024, playback_commands, NULL, 0, NULL);
        if (t)
            CloseHandle(t);
    }
    playing = TRUE;
    repair_alone();
    tour_init();
    say("playing replay (%u frames, %u hashes, %u states%s)", frame_count, check_count, state_count,
        trusted ? "" : ", not to be used");
    return TRUE;
}

static void finish(void) {
    int result = apart ? FAILED : corrections || !checked ? CORRECTED : VERIFIED;
    say("replay %s frames=%u hashes=%u mismatches=%u corrections=%u skipped=%u%s",
        apart         ? "failed"
        : corrections ? "corrected"
        : checked     ? "complete"
                      : "unchecked",
        frame_count, checked, differences, corrections, skipped, note);
    if (apart)
        tell_launcher("ended", "Failed: different from frame %u on (%s)%s", first_apart, first_what, note);
    else if (corrections)
        tell_launcher("ended", "Played with %u correction%s%s", corrections, corrections == 1 ? "" : "s", note);
    else if (!checked)
        tell_launcher("ended", "Played, but the file has nothing to check it with%s", note);
    else
        tell_launcher("ended", "Verified%s", note);
    TerminateProcess(GetCurrentProcess(), result);
}

void replay_ended(void) {
    if (playing && frame == frame_count)
        finish();
}

static void differs(uint32_t expected, uint32_t actual, const char *what) {
    apart = TRUE;
    first_apart = frame;
    ++differences;
    snprintf(first_what, sizeof(first_what), "%s", what);
    say("replay mismatch frame=%u expected=%08x actual=%08x (%s)", frame, expected, actual, what);
    tell_launcher("mismatch", "Different at frame %u (%s)", frame, what);
    if (strict)
        finish();
}

static void check(const uint32_t words[STATE_WORDS], uint32_t actual) {
    while (next_check < check_count && checks[next_check].frame < frame)
        ++next_check;
    if (next_check == check_count || checks[next_check].frame != frame)
        return;
    const Check *c = &checks[next_check];
    if (replaced(frame)) {
        ++skipped;
        return;
    }
    ++checked;
    if (actual == c->hash || apart)
        return;
    uint32_t mask = 0;
    for (unsigned i = 0; c->words && i < STATE_WORDS; ++i)
        mask |= (uint32_t)(get_u32(c->words + i * 4) != words[i]) << i;
    char what[200] = "no details in this file";
    if (c->words && !mask && mods_shared_size())
        snprintf(what, sizeof(what), "mods"); // The hash covers their memory too.
    if (mask)
        repair_cause_text(mask, what, sizeof(what));
    differs(c->hash, actual, what);
}

// The states of the file that belong to this step.
static void use_states(const uint32_t now[STATE_WORDS], uint32_t actual) {
    for (; next_state < state_count && states[next_state].head.frame <= frame; ++next_state) {
        const State *s = &states[next_state];
        const StateHead *h = &s->head;
        if (h->frame != frame || (actual == h->hash && !apart))
            continue;
        // The recording did the same.
        BOOL quiet = h->reason == STATE_REPAIR && !apart && repaired_at(frame);
        if (!apart && !quiet)
            differs(h->hash, actual, "its saved state");
        const char *why = NULL;
        BOOL tried = FALSE;
        uint32_t words[STATE_WORDS];
        if (!trusted)
            why = "the file isn't trusted";
        else if (!snapshot_allowed(step_flag))
            why = "the game is loading";
        else if (now[WORD_LEVEL] != h->level)
            why = "the game is in another level";
        else if (state_base() != h->base)
            why = "its room began differently";
        else if (!snapshot_save(frame, *step_flag))
            why = "out of memory";
        else if (tried = TRUE, !state_apply(h, s->data + sizeof(*h), &why))
            why = why ? why : "it doesn't fit this game";
        else {
            *step_flag = (int)h->flag;
            snapshot_save(frame, *step_flag);
            actual = game_state(words);
            if (actual != h->hash)
                why = "the game still differs";
        }
        if (why) {
            if (tried)
                snapshot_load(frame, step_flag); // Half a state is worse than none.
            say("replay state at frame %u not used: %s", frame, why);
            if (quiet)
                differs(h->hash, actual, "after a repair");
            continue;
        }
        say("replay %s at frame %u", quiet ? "followed a repair" : "corrected", frame);
        if (quiet)
            continue;
        ++corrections;
        apart = FALSE;
        tell_launcher("corrected", "Put right at frame %u", frame);
    }
}

// States are changes since the start of their room, so remember the game as it was there.
static void begin_room(void) {
    while (next_base < state_count && states[next_base].head.base < frame)
        ++next_base;
    if (next_base < state_count && states[next_base].head.base == frame && snapshot_allowed(step_flag)) {
        snapshot_reset();
        snapshot_save(frame, *step_flag);
    }
}

// PODRACE_PC_TEST_APART=FRAME moves player 1 there, so that the playback has something to correct.
static void test_apart(void) {
    static int at = -1;
    if (at < 0) {
        char text[16] = {0};
        GetEnvironmentVariableA("PODRACE_PC_TEST_APART", text, sizeof(text));
        at = atoi(text);
    }
    BYTE *player = *(BYTE **)0x78b2b4;
    if (at && frame >= (unsigned)at && player) {
        *(float *)(player + 0x68) += 0.5f;
        at = 0;
    }
}

void replay_play_frame(WORD out[2]) {
    if (!playing)
        return;
    if (++frame > frame_count)
        finish();
    test_apart();
    uint32_t words[STATE_WORDS], actual = game_state(words);
    check(words, actual);
    use_states(words, actual);
    begin_room();
    tour_step(frame);
    if (frame == 1 || frame % 60 == 0)
        tell_launcher("playing", "%u/%u", frame, frame_count);
    out[0] = pads[frame - 1][0];
    out[1] = pads[frame - 1][1];
}

// A room is built from the seeds as they are then.
static void play_room(void) {
    while (next_room < room_count && get_u32(rooms[next_room]) < frame)
        ++next_room;
    if (next_room == room_count || get_u32(rooms[next_room]) != frame)
        return;
    const uint8_t *room = rooms[next_room++];
    // What repair_reseed() sets, if the games had come apart.
    BOOL same = TRUE, reseeded = desync_count && get_u32(room + 8) & ROOM_RESEEDED;
    for (unsigned i = 0; i < ROOM_SEEDS; ++i) {
        uint32_t *seed = (uint32_t *)replay_seeds[i], value = get_u32(room + 12 + i * 4);
        same = same && *seed == value;
        reseeded = reseeded && value == repair_seed(frame, i);
        *seed = value;
    }
    if (same || apart || reseeded)
        return;
    differs(0, 0, "random seeds as a room is built");
    apart = FALSE; // They were all that differed.
    ++corrections;
    tell_launcher("corrected", "Put right at frame %u", frame);
}

// --- Public entry points -------------------------------------------------------------------------

BOOL replay_init(BOOL linked) {
    WCHAR path[4096];
    const DWORD room = sizeof(path) / sizeof(path[0]);
    if (resolve_env_path(L"PODRACE_PC_REPLAY", path, room)) {
        if (linked) {
            say("cannot link and play a replay at the same time");
            return FALSE;
        }
        return init_playback(path);
    }
    // The run matters more than its recording, so the game goes on without one.
    if (resolve_env_path(L"PODRACE_PC_RECORD", path, room)) {
        if (!replay_record(path, !linked))
            say("playing on without a replay");
        else if (!linked)
            repair_alone();
    }
    return TRUE;
}

void replay_step(int *flag) {
    step_flag = flag;
    replay_record_flag(flag);
}

void replay_leaving(void) { replay_record_leave(); }

void replay_room_built(unsigned at, BOOL reseeded) {
    if (playing)
        play_room();
    else
        replay_room(at, reseeded);
}

unsigned replay_current(void) { return playing ? frame : replay_recorded(); }
BOOL replay_playing(void) { return playing; }
BOOL replay_fast(void) { return playing && fast; }
