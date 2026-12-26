// SPDX-License-Identifier: GPL-2.0-or-later
// Plays a PC replay back with fast unseen seeking, cross-room jumps, local checkpoints, speed
// control, single-frame stepping, and strict hash verification when played unseeked.
#include "replay.h"
#include "crash.h"
#include "mods.h"
#include "pacing.h"
#include "pad-word.h"
#include "present.h"
#include "repair.h"
#include "replay-ui.h"
#include "snapshot.h"
#include "tour.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    DESYNC_WORDS = 6,
    MAX_DESYNCS = 64,
    LOCAL_CHECKPOINT_EVERY = 600, // 10 s in-room checkpoints (in RAM, ~76 KB each)
    MAX_LOCAL_STATES = 1536,      // ~115 MiB worst-case RAM cap
    STEP_PRECAPTURE = 16,         // Keep last 16 frames in snapshot ring for instant ',' step-back
    SPEED_COUNT = 6,
    DEFAULT_SPEED_INDEX = 2,      // 1.0x
};
enum { VERIFIED = 0, FAILED = 5, CORRECTED = 6 }; // Process exit codes.
enum { REPLAY_SEEK_MAGIC = 0x50000000u };         // Handled by runner.c to restart at an earlier room.

static const double replay_speeds[SPEED_COUNT] = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0};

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

static BOOL env_flag(const WCHAR *var) {
    WCHAR buf[8] = {0};
    DWORD n = GetEnvironmentVariableW(var, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    return n > 0 && buf[0] != L'\0' && buf[0] != L'0';
}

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

const char *replay_level_name(int32_t level) {
    if (level >= 0 && level <= 6) return "Negotiations";
    if (level >= 7 && level <= 13) return "Invasion of Naboo";
    if (level >= 14 && level <= 22) return "Escape from Naboo";
    if (level >= 23 && level <= 32) return "Mos Espa Podrace";
    if (level >= 33 && level <= 43) return "Retake Theed Palace";
    if (level >= 44 && level <= 50) return "Darth Maul";
    if (level == 51) return "Episode I Ending";
    if (level >= 52 && level <= 61) return "Discovery on Kamino";
    if (level >= 62 && level <= 71) return "Droid Factory";
    if (level >= 72 && level <= 75) return "Jedi Battle";
    if (level >= 76 && level <= 78) return "Gunship Cavalry";
    if (level >= 79 && level <= 83) return "Count Dooku";
    if (level == 84 || level == 85) return "Episode II Ending";
    if (level >= 86 && level <= 87) return "Battle over Coruscant";
    if (level >= 88 && level <= 97) return "Chancellor in Peril";
    if (level >= 98 && level <= 99) return "General Grievous";
    if (level >= 100 && level <= 104) return "Defense of Kashyyyk";
    if (level >= 105 && level <= 110) return "Ruin of the Jedi";
    if (level >= 111 && level <= 115) return "Darth Vader";
    if (level >= 116 && level <= 118) return "Episode III Ending";
    if (level >= 119 && level <= 122) return "Bonus";
    if (level == 123) return "Dexter's Diner";
    if (level == 124) return "Title";
    if (level == 125) return "Credits";
    return NULL;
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
    const uint8_t *data; // Points into file_data (or malloc'd for local states).
    BOOL owned;
} State;

static uint8_t *file_data;
static PadWord (*pads)[2];
static Check *checks;
static State *states;
static const uint8_t **rooms;
static ReplayMarker *markers;
static ReplayRoom *room_splits;
static uint32_t frame_count, check_count, state_count, room_count, marker_count, room_split_count;
static uint32_t pads_room, checks_room, states_room, rooms_room, markers_room, room_splits_room;
static uint32_t desyncs[MAX_DESYNCS][DESYNC_WORDS];
static unsigned desync_count;
static char note[200];

// Local in-memory states built on THIS PC while watching (safe for any file, including untrusted
// external files, giving fast in-room seeking in both directions).
static State *local_states;
static uint32_t local_state_count, local_states_room;
static uint32_t max_cached_frame;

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

static uint32_t *marker_index;
static uint32_t marker_index_cap;

static uint32_t marker_hash(uint32_t frame_at, uint8_t kind, int32_t value) {
    uint32_t h = frame_at * 2654435761u ^ ((uint32_t)kind * 40503u) ^ ((uint32_t)value * 2246822519u);
    return h ^ (h >> 16);
}

static BOOL marker_index_grow(uint32_t need) {
    uint32_t cap = marker_index_cap ? marker_index_cap : 256;
    while (cap < need)
        cap *= 2;
    uint32_t *next = calloc(cap, sizeof(*next));
    if (!next)
        return FALSE;
    uint32_t mask = cap - 1;
    for (uint32_t i = 0; i < marker_count; ++i) {
        uint32_t slot = marker_hash(markers[i].frame, markers[i].kind, markers[i].value) & mask;
        while (next[slot])
            slot = (slot + 1) & mask;
        next[slot] = i + 1;
    }
    free(marker_index);
    marker_index = next;
    marker_index_cap = cap;
    return TRUE;
}

static void add_marker(uint32_t frame_at, uint8_t kind, int32_t value) {
    if ((marker_count + 1) * 2 > marker_index_cap && !marker_index_grow((marker_count + 1) * 2))
        return;
    uint32_t mask = marker_index_cap - 1;
    uint32_t slot = marker_hash(frame_at, kind, value) & mask;
    while (marker_index[slot]) {
        const ReplayMarker *m = &markers[marker_index[slot] - 1];
        if (m->frame == frame_at && m->kind == kind && m->value == value)
            return;
        slot = (slot + 1) & mask;
    }
    if (!grow(&markers, &markers_room, marker_count + 1, sizeof(*markers)))
        return;
    markers[marker_count++] = (ReplayMarker){frame_at, kind, value};
    marker_index[slot] = marker_count;
}

static int compare_markers(const void *a, const void *b) {
    const ReplayMarker *ma = a, *mb = b;
    if (ma->frame != mb->frame)
        return ma->frame < mb->frame ? -1 : 1;
    if (ma->kind != mb->kind)
        return (int)ma->kind - (int)mb->kind;
    return ma->value < mb->value ? -1 : ma->value > mb->value ? 1 : 0;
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
        PadWord *pad = pads[frame_count + i];
        pad[0] = get_u16(p);
        pad[1] = get_u16(p + 2);
        if (!pad_valid(pad[0]) || !pad_valid(pad[1]))
            return FALSE;
    }
    frame_count += frames;
    for (uint32_t i = 0; i < hashes; ++i, p += 8) {
        uint32_t f = get_u32(p);
        if (f >= first && f <= frame_count &&
            (!check_count || f > checks[check_count - 1].frame))
            checks[check_count++] = (Check){f, get_u32(p + 4), NULL};
    }
    return TRUE;
}

static BOOL load_switches(const PodpChunk *c) {
    for (uint32_t i = 0; i + 5 <= c->size; i += 5) {
        uint32_t f = get_u32(c->data + i), held = c->data[i + 4];
        if (!f || f > frame_count || held > 15)
            return FALSE;
        pads[f - 1][0] |= (held & 3) << 16;
        pads[f - 1][1] |= held >> 2 << 16;
    }
    return TRUE;
}

static void load_summary(const PodpChunk *c) {
    static uint32_t at;
    static uint32_t last_level = (uint32_t)-1;
    static BOOL last_paused = FALSE;
    for (uint32_t i = 0; i + SUMMARY_BYTES <= c->size; i += SUMMARY_BYTES) {
        uint32_t f = get_u32(c->data + i);
        uint32_t lvl = get_u32(c->data + i + 8);
        BOOL paused = get_u32(c->data + i + 20) != 0;
        if (lvl != (uint32_t)-1 && lvl != last_level) {
            last_level = lvl;
            add_marker(f, REPLAY_MARKER_LEVEL, (int32_t)lvl);
        }
        if (paused && !last_paused)
            add_marker(f, REPLAY_MARKER_PAUSE, 0);
        last_paused = paused;
        while (at < check_count && checks[at].frame < f)
            ++at;
        if (at < check_count && checks[at].frame == f)
            checks[at].words = c->data + i + 8;
    }
}

enum { WHOLE, STOPS_EARLY, DAMAGED };

static int load_chunks(PodpReader *r) {
    PodpChunk c;
    while (podp_next(r, &c)) {
        StateHead head;
        if (c.tag == PODP_FOOTER)
            return c.size >= 4 && get_u32(c.data) == frame_count ? WHOLE : DAMAGED;
        if (c.tag == PODP_FRAMES) {
            if (!load_frames(&c))
                return DAMAGED;
        } else if (c.tag == PODP_SWITCHES) {
            if (!load_switches(&c))
                return DAMAGED;
        } else if (c.tag == PODP_SUMMARY) {
            load_summary(&c);
        } else if (c.tag == PODP_EVENT && c.size >= EVENT_WORDS * 4) {
            uint32_t kind = get_u32(c.data);
            uint32_t f = get_u32(c.data + 4);
            if (kind == EVENT_LOAD)
                add_marker(f, REPLAY_MARKER_LOAD, 0);
        } else if (c.tag == PODP_DESYNC && c.size >= DESYNC_WORDS * 4 && desync_count < MAX_DESYNCS) {
            for (unsigned i = 0; i < DESYNC_WORDS; ++i)
                desyncs[desync_count][i] = get_u32(c.data + i * 4);
            if (desyncs[desync_count][0] == REPLAY_DESYNC || desyncs[desync_count][0] == REPLAY_GAVE_UP)
                add_marker(desyncs[desync_count][2], REPLAY_MARKER_DESYNC, 0);
            ++desync_count;
        } else if (c.tag == PODP_ROOM && c.size >= ROOM_WORDS * 4) {
            if (!grow(&rooms, &rooms_room, room_count + 1, sizeof(*rooms)))
                return STOPS_EARLY;
            rooms[room_count++] = c.data;
        } else if (c.tag == PODP_ROOMS) {
            for (uint32_t off = 0; off + 16 <= c.size;) {
                uint8_t nlen = c.data[off + 14];
                if (off + 16 + nlen > c.size)
                    break;
                if (!grow(&room_splits, &room_splits_room, room_split_count + 1, sizeof(*room_splits)))
                    break;
                ReplayRoom *rr = &room_splits[room_split_count++];
                memset(rr, 0, sizeof(*rr));
                rr->start_frame = get_u32(c.data + off);
                rr->end_frame = get_u32(c.data + off + 4);
                rr->level = (int32_t)get_u32(c.data + off + 8);
                rr->kind = c.data[off + 12];
                rr->flags = c.data[off + 13];
                uint8_t copy = nlen < 63 ? nlen : 63;
                if (copy)
                    memcpy(rr->name, c.data + off + 16, copy);
                rr->name[copy] = '\0';
                off += 16 + nlen;
            }
        } else if (podp_state(&c, &head)) {
            if (!grow(&states, &states_room, state_count + 1, sizeof(*states)))
                return STOPS_EARLY;
            states[state_count++] = (State){head, c.data, FALSE};
        }
    }
    return r->damaged ? DAMAGED : STOPS_EARLY;
}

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

static BOOL repaired_at(uint32_t f) {
    for (unsigned i = 0; i < desync_count; ++i) {
        const uint32_t *d = desyncs[i];
        if (d[0] == REPLAY_REPAIRED && d[1] == 1 && f >= d[3] && f <= d[4] + 1)
            return TRUE;
    }
    return FALSE;
}

static BOOL replaced(uint32_t f) {
    for (unsigned i = 0; i < desync_count; ++i) {
        const uint32_t *d = desyncs[i];
        if (d[0] == REPLAY_REPAIRED && d[1] == 1 && f >= d[2] && f <= d[4])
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

// --- Playback, seeking, local checkpoints & cross-room jumps -------------------------------------

static BOOL playing, fast, strict, trusted;
static uint32_t frame, next_check, next_state, next_base, next_room;
static uint32_t checked, skipped, differences, corrections;
static BOOL apart;
static uint32_t first_apart;
static char first_what[200];
static int *step_flag;

// Interactive playback & seek state.
static volatile LONG req_seek;       // 0 = none, else target frame (1..frame_count)
static volatile LONG req_step_fwd;   // >0 = advance N single frames while paused
static volatile LONG paused_flag;
static volatile LONG speed_idx = DEFAULT_SPEED_INDEX;
static BOOL seeked;                  // TRUE if any seek/jump or non-1 starting frame happened
static uint32_t seek_target;         // 0 when not actively seeking
static uint32_t seek_begin;
static int seek_percent;
static double next_preview_ms;
static double next_pump_ms;
static BOOL show_preview_frame;
static BOOL skip_render;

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
    free(marker_index);
    marker_index = NULL;
    marker_index_cap = 0;
    if (!frame_count)
        return refuse(INVALID_HANDLE_VALUE, "Replay contains no frames");
    if (marker_count > 1)
        qsort(markers, marker_count, sizeof(*markers), compare_markers);
    settle_repairs();
    describe(&r, end);

    fast = env_flag(L"PODRACE_PC_REPLAY_FAST");
    strict = env_flag(L"PODRACE_PC_REPLAY_STRICT");
    trusted = env_flag(L"PODRACE_PC_REPLAY_STATES");
    if (env_flag(L"PODRACE_PC_REPLAY_SEEKED"))
        seeked = TRUE;
    if (env_flag(L"PODRACE_PC_REPLAY_PAUSED"))
        InterlockedExchange(&paused_flag, 1);
    char spd_buf[16] = {0};
    if (GetEnvironmentVariableA("PODRACE_PC_REPLAY_SPEED", spd_buf, sizeof(spd_buf)) && spd_buf[0]) {
        long si = strtol(spd_buf, NULL, 10);
        if (si >= 0 && si < SPEED_COUNT)
            InterlockedExchange(&speed_idx, (LONG)si);
    }
    char from_buf[32] = {0};
    if (GetEnvironmentVariableA("PODRACE_PC_REPLAY_FROM", from_buf, sizeof(from_buf))) {
        unsigned long from_val = strtoul(from_buf, NULL, 10);
        if (from_val > 1) {
            if (from_val > frame_count)
                from_val = frame_count;
            seek_target = (uint32_t)from_val;
            seek_begin = 1;
            seeked = TRUE;
        }
    }
    if (trusted && state_count > 0)
        max_cached_frame = states[state_count - 1].head.frame;

    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE) {
        HANDLE t = CreateThread(NULL, 64 * 1024, playback_commands, NULL, 0, NULL);
        if (t)
            CloseHandle(t);
    }
    playing = TRUE;
    repair_alone();
    tour_init();
    say("playing replay (%u frames, %u hashes, %u states%s%s)", frame_count, check_count,
        state_count, trusted ? "" : ", file states untrusted",
        seek_target ? ", starting with seek" : "");
    return TRUE;
}

static void finish(void) {
    int result = apart ? FAILED : (corrections || !checked || seeked) ? CORRECTED : VERIFIED;
    say("replay %s frames=%u hashes=%u mismatches=%u corrections=%u skipped=%u seeked=%d%s",
        apart         ? "failed"
        : seeked      ? "seeked"
        : corrections ? "corrected"
        : checked     ? "complete"
                      : "unchecked",
        frame_count, checked, differences, corrections, skipped, seeked ? 1 : 0, note);
    if (apart)
        tell_launcher("ended", "Failed: different from frame %u on (%s)%s", first_apart, first_what, note);
    else if (seeked)
        tell_launcher("ended", "Played (seeked, not verified)%s", note);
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
    if (seeked)
        return; // Verified strictly means unseeked playback from start to end.
    apart = TRUE;
    first_apart = frame;
    ++differences;
    snprintf(first_what, sizeof(first_what), "%s", what);
    say("replay mismatch frame=%u expected=%08x actual=%08x (%s)", frame, expected, actual, what);
    tell_launcher("mismatch", "Different at frame %u (%s)", frame, what);
    if (strict)
        finish();
}

static void reset_cursors_to(uint32_t f) {
    next_check = 0;
    while (next_check < check_count && checks[next_check].frame < f)
        ++next_check;
    next_state = 0;
    while (next_state < state_count && states[next_state].head.frame < f)
        ++next_state;
    next_base = 0;
    while (next_base < state_count && states[next_base].head.base < f)
        ++next_base;
    next_room = 0;
    while (next_room < room_count && get_u32(rooms[next_room]) < f)
        ++next_room;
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

static void use_states(const uint32_t now[STATE_WORDS], uint32_t actual) {
    if (seeked)
        return;
    for (; next_state < state_count && states[next_state].head.frame <= frame; ++next_state) {
        const State *s = &states[next_state];
        const StateHead *h = &s->head;
        if (h->frame != frame || (actual == h->hash && !apart))
            continue;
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
                snapshot_load(frame, step_flag);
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

// Local checkpoint capture (runs for EVERY replay, trusted or untrusted, so every room visited
// becomes instantly seekable in both directions). `local_states` stays sorted by `head.frame`.
static uint32_t local_state_lower_bound(uint32_t f) {
    uint32_t lo = 0, hi = local_state_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (local_states[mid].head.frame < f)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static BOOL has_local_state(uint32_t f) {
    if (!local_state_count || f > local_states[local_state_count - 1].head.frame)
        return FALSE;
    uint32_t pos = local_state_lower_bound(f);
    return pos < local_state_count && local_states[pos].head.frame == f;
}

static void capture_local_checkpoints(const uint32_t words[STATE_WORDS], uint32_t actual) {
    if (fast || strict || !snapshot_allowed(step_flag))
        return;
    uint32_t base = state_base();
    if (!base) {
        snapshot_reset();
        if (snapshot_save(frame, *step_flag))
            base = state_base();
    }
    if (!base)
        return;

    // Keep snapshot ring populated on the last STEP_PRECAPTURE frames of a paused seek, or when
    // stepping, or right before building a local state checkpoint.
    BOOL need_step_snap = (paused_flag && (!seek_target || (frame <= seek_target && seek_target - frame < STEP_PRECAPTURE)));
    BOOL want_state = frame > base && local_state_count < MAX_LOCAL_STATES &&
                      (frame == base + 1 || frame % LOCAL_CHECKPOINT_EVERY == 0) &&
                      !has_local_state(frame);
    if ((need_step_snap || want_state) && !snapshot_has(frame))
        snapshot_save(frame, *step_flag);
    if (want_state && snapshot_has(frame)) {
        uint8_t *data = NULL;
        uint32_t size = 0;
        if (state_build(frame, STATE_PLAY, words[WORD_LEVEL], actual, &data, &size)) {
            if (grow(&local_states, &local_states_room, local_state_count + 1, sizeof(*local_states))) {
                StateHead h;
                memcpy(&h, data, sizeof(h));
                uint32_t pos = local_state_count;
                if (pos && local_states[pos - 1].head.frame > h.frame) {
                    pos = local_state_lower_bound(h.frame);
                    memmove(&local_states[pos + 1], &local_states[pos],
                            (local_state_count - pos) * sizeof(*local_states));
                }
                local_states[pos] = (State){h, data, TRUE};
                ++local_state_count;
                if (frame > max_cached_frame)
                    max_cached_frame = frame;
            } else {
                free(data);
            }
        }
    }
}

static void begin_room(void) {
    if (!snapshot_allowed(step_flag)) {
        if (state_base())
            snapshot_reset();
        return;
    }
    while (next_base < state_count && states[next_base].head.base < frame)
        ++next_base;
    if (next_base < state_count && states[next_base].head.base == frame) {
        snapshot_reset();
        snapshot_save(frame, *step_flag);
    }
}

// Find the best available State (local or trusted-file) for `room_base` at frame <= `target`.
static const State *find_best_state(uint32_t room_base, uint32_t target) {
    const State *best = NULL;
    for (uint32_t i = 0; i < local_state_count; ++i) {
        const State *s = &local_states[i];
        if (s->head.base == room_base && s->head.frame <= target &&
            (!best || s->head.frame > best->head.frame))
            best = s;
    }
    if (trusted) {
        for (uint32_t i = 0; i < state_count; ++i) {
            const State *s = &states[i];
            if (s->head.base == room_base && s->head.frame <= target &&
                (!best || s->head.frame > best->head.frame))
                best = s;
        }
    }
    return best;
}

static BOOL apply_state_now(const State *s) {
    if (!s || !snapshot_allowed(step_flag))
        return FALSE;
    const char *why = NULL;
    if (!snapshot_save(frame, *step_flag))
        return FALSE;
    if (!state_apply(&s->head, s->data + sizeof(s->head), &why)) {
        say("replay seek state at frame %u failed: %s", s->head.frame, why ? why : "unknown");
        return FALSE;
    }
    *step_flag = (int)s->head.flag;
    mods_load(s->head.frame); // The state has only what mods that change the game keep.
    snapshot_save(s->head.frame, *step_flag);
    frame = s->head.frame;
    reset_cursors_to(frame);
    return TRUE;
}

// Handle a pending seek request cleanly on the simulation thread. Returns TRUE if the game state
// is already restored to the start of `frame == target` (so replay_play_frame must not ++frame).
static BOOL handle_seek_request(uint32_t target) {
    if (target < 1)
        target = 1;
    if (target > frame_count)
        target = frame_count;
    seeked = TRUE;
    apart = FALSE;
    seek_target = target;
    seek_begin = frame;
    seek_percent = 0;

    // 1. Instant hit in snapshot.c's 17-frame undo ring (makes ',' single-frame step-back <0.2 ms!).
    if (target < frame && snapshot_has(target) && snapshot_allowed(step_flag)) {
        snapshot_load(target, step_flag);
        frame = target;
        reset_cursors_to(frame);
        seek_target = 0;
        return TRUE;
    }

    uint32_t cur_base = state_base();

    // 2. Same-room seek (either backward, or forward past a cached checkpoint in this room).
    if (cur_base && target >= cur_base) {
        const State *st = find_best_state(cur_base, target);
        if (st && (target < frame || st->head.frame > frame + 30)) {
            if (apply_state_now(st)) {
                seek_begin = frame;
                if (frame == target) {
                    seek_target = 0;
                    return TRUE;
                }
                return FALSE;
            }
        }
        if (target >= frame) {
            if (target == frame) {
                seek_target = 0;
                return TRUE;
            }
            return FALSE;
        }
    }

    // 3. Forward seek past current room: fast-forward unseen at ~15x realtime (teleporting across
    // intermediate rooms using trusted file states along the way!).
    if (target >= frame) {
        if (target == frame) {
            seek_target = 0;
            return TRUE;
        }
        return FALSE;
    }

    // 4. Backward seek to an earlier room: ask runner.c to seamlessly relaunch LegoStarwars.exe
    // with PODRACE_PC_REPLAY_FROM=target, preserving pause state and playback speed.
    DWORD was_paused = InterlockedCompareExchange(&paused_flag, 0, 0) ? 1u : 0u;
    DWORD spd = (DWORD)InterlockedCompareExchange(&speed_idx, 0, 0) & 7u;
    DWORD code = REPLAY_SEEK_MAGIC | (spd << 25) | (was_paused << 24) | (target & 0x00ffffffu);
    say("replay seeking backward across rooms to frame %u (seamless restart)", target);
    tell_launcher("seeking", "%u/%u/%u", frame, 1u, target);
    TerminateProcess(GetCurrentProcess(), code);
    return FALSE;
}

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

void replay_play_frame(PadWord out[2]) {
    if (!playing)
        return;

    // Poll any new seek request immediately (even in the middle of an existing seek!).
    LONG pending_seek = InterlockedExchange(&req_seek, 0);
    BOOL landed_exact = pending_seek > 0 && handle_seek_request((uint32_t)pending_seek);

    if (!landed_exact && ++frame > frame_count)
        finish();
    test_apart();
    uint32_t words[STATE_WORDS], actual = game_state(words);
    check(words, actual);
    use_states(words, actual);
    begin_room();
    // While fast-forwarding across rooms toward seek_target, leap straight to any trusted file
    // state in the newly entered room (skipping up to minutes of in-room steps in ~3 ms!).
    if (seek_target > frame + 30 && state_base() == frame && snapshot_allowed(step_flag)) {
        const State *st = find_best_state(frame, seek_target);
        if (st && st->head.frame > frame + 30 && apply_state_now(st)) {
            if (frame >= seek_target)
                seek_target = 0;
        }
    }
    capture_local_checkpoints(words, actual);
    tour_step(frame);
    // Update seek & render-skip state.
    BOOL is_seeking = seek_target > 0 && frame < seek_target;
    if (seek_target > 0 && frame >= seek_target) {
        seek_target = 0;
        is_seeking = FALSE;
    }
    if (is_seeking) {
        if (seek_target > seek_begin) {
            seek_percent = (int)(100LL * (long long)(frame > seek_begin ? frame - seek_begin : 0) /
                                 (long long)(seek_target - seek_begin));
            if (seek_percent < 0) seek_percent = 0;
            if (seek_percent > 100) seek_percent = 100;
        }
        double now = pacing_now_ms();
        if (now >= next_preview_ms || replay_ui_take_dirty()) {
            show_preview_frame = TRUE;
            next_preview_ms = now + 100.0;
        } else {
            show_preview_frame = FALSE;
        }
        skip_render = !show_preview_frame;
        if (frame % 60 == 0)
            tell_launcher("seeking", "%u/%u/%u", seek_begin, frame, seek_target);
    } else {
        show_preview_frame = FALSE;
        int si = (int)InterlockedCompareExchange(&speed_idx, 0, 0);
        if (si < 0) si = 0;
        if (si >= SPEED_COUNT) si = SPEED_COUNT - 1;
        double spd = replay_speeds[si];
        pacing_set_speed(spd);
        // Above 1x, skip presenting intermediate frames so VSync never caps fast playback.
        if (fast) {
            skip_render = TRUE;
        } else if (spd > 1.0 && !paused_flag) {
            unsigned stride = (unsigned)(spd + 0.5);
            skip_render = (frame % stride) != 0;
        } else {
            skip_render = FALSE;
        }
        if (frame == 1 || frame % 60 == 0)
            tell_launcher("playing", "%u/%u", frame, frame_count);
    }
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
    BOOL same = TRUE, reseeded = desync_count && get_u32(room + 8) & ROOM_RESEEDED;
    for (unsigned i = 0; i < ROOM_SEEDS; ++i) {
        uint32_t *seed = (uint32_t *)replay_seeds[i], value = get_u32(room + 12 + i * 4);
        same = same && *seed == value;
        reseeded = reseeded && value == repair_seed(frame, i);
        *seed = value;
    }
    if (same || apart || reseeded || seeked)
        return;
    differs(0, 0, "random seeds as a room is built");
    apart = FALSE;
    ++corrections;
    tell_launcher("corrected", "Put right at frame %u", frame);
}

void replay_pump_seek(void) {
    if (!playing)
        return;
    double now = pacing_now_ms();
    if (now < next_pump_ms)
        return;
    next_pump_ms = now + 25.0;
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    replay_ui_poll_pad();
}

void replay_pause_loop(void) {
    if (!playing)
        return;
    // Check if stepping forward one frame.
    if (InterlockedCompareExchange(&req_step_fwd, 0, 0) > 0) {
        InterlockedDecrement(&req_step_fwd);
        return;
    }
    if (!InterlockedCompareExchange(&paused_flag, 0, 0))
        return;
    if (seek_target > 0 || InterlockedCompareExchange(&req_seek, 0, 0) > 0)
        return;

    tell_launcher("paused", "%u/%u", frame, frame_count);
    present_replay_redraw();
    double last_draw = pacing_now_ms();
    double last_beat = last_draw;
    while (InterlockedCompareExchange(&paused_flag, 0, 0) &&
           InterlockedCompareExchange(&req_seek, 0, 0) == 0 &&
           InterlockedCompareExchange(&req_step_fwd, 0, 0) == 0) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                tell_launcher("ended", "stopped");
                TerminateProcess(GetCurrentProcess(), 0);
            }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        replay_ui_poll_pad();
        double now = pacing_now_ms();
        if (now - last_beat >= 1000.0) {
            crash_frame(FALSE);
            last_beat = now;
        }
        if (replay_ui_take_dirty() && now - last_draw >= 16.0) {
            present_replay_redraw();
            last_draw = now;
        }
        Sleep(5);
    }
    if (InterlockedCompareExchange(&req_step_fwd, 0, 0) > 0)
        InterlockedDecrement(&req_step_fwd);
}

// --- UI state & interactive controls -------------------------------------------------------------

void replay_ui_snapshot(ReplayUiState *out) {
    out->frame = frame;
    out->total = frame_count;
    out->target = seek_target;
    out->seek_percent = seek_percent;
    out->max_cached = max_cached_frame;
    out->paused = InterlockedCompareExchange(&paused_flag, 0, 0) != 0;
    out->seeking = seek_target > 0 && frame < seek_target;
    out->seeked = seeked;
    out->speed_index = (int)InterlockedCompareExchange(&speed_idx, 0, 0);
    out->markers = markers;
    out->marker_count = marker_count;
    out->rooms = room_splits;
    out->room_count = room_split_count;
}

void replay_toggle_pause(void) {
    LONG cur = InterlockedCompareExchange(&paused_flag, 0, 0);
    InterlockedExchange(&paused_flag, cur ? 0 : 1);
    replay_ui_touch();
}

void replay_request_seek(uint32_t target) {
    if (!frame_count)
        return;
    if (target < 1)
        target = 1;
    if (target > frame_count)
        target = frame_count;
    InterlockedExchange(&req_step_fwd, 0);
    InterlockedExchange(&req_seek, (LONG)target);
    replay_ui_touch();
}

void replay_request_relative(int delta_frames) {
    LONG pending = InterlockedCompareExchange(&req_seek, 0, 0);
    int64_t base = pending > 0 ? pending : (seek_target > 0 ? (int64_t)seek_target : (int64_t)frame);
    int64_t next = base + delta_frames;
    if (next < 1)
        next = 1;
    if (next > (int64_t)frame_count)
        next = frame_count;
    replay_request_seek((uint32_t)next);
}

void replay_step_frame(int delta) {
    InterlockedExchange(&paused_flag, 1);
    if (delta > 0) {
        InterlockedIncrement(&req_step_fwd);
        replay_ui_touch();
    } else if (delta < 0 && frame > 1) {
        replay_request_seek(frame - 1);
    }
}

void replay_adjust_speed(int delta) {
    int cur = (int)InterlockedCompareExchange(&speed_idx, 0, 0);
    int next = cur + delta;
    if (next < 0) next = 0;
    if (next >= SPEED_COUNT) next = SPEED_COUNT - 1;
    InterlockedExchange(&speed_idx, next);
    replay_ui_touch();
}

void replay_cycle_speed(void) {
    int cur = (int)InterlockedCompareExchange(&speed_idx, 0, 0);
    InterlockedExchange(&speed_idx, (cur + 1) % SPEED_COUNT);
    replay_ui_touch();
}

void replay_reset_speed(void) {
    InterlockedExchange(&speed_idx, DEFAULT_SPEED_INDEX);
    replay_ui_touch();
}

void replay_jump_level(int direction) {
    uint32_t target = 0;
    if (direction < 0) {
        uint32_t cutoff = frame > 90 ? frame - 90 : 1;
        for (uint32_t i = 0; i < marker_count; ++i) {
            if (markers[i].kind == REPLAY_MARKER_LEVEL && markers[i].frame < cutoff)
                target = markers[i].frame;
        }
        if (!target)
            target = 1;
    } else {
        for (uint32_t i = 0; i < marker_count; ++i) {
            if (markers[i].kind == REPLAY_MARKER_LEVEL && markers[i].frame > frame + 10) {
                target = markers[i].frame;
                break;
            }
        }
    }
    if (target)
        replay_request_seek(target);
}

void replay_stop_now(void) {
    tell_launcher("ended", "stopped");
    TerminateProcess(GetCurrentProcess(), 0);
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
BOOL replay_fast(void) { return playing && (fast || skip_render || seek_target > 0); }
BOOL replay_skip_render(void) { return playing && skip_render; }
BOOL replay_paused(void) { return playing && InterlockedCompareExchange(&paused_flag, 0, 0) != 0; }
