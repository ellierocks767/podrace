// SPDX-License-Identifier: GPL-2.0-or-later
// Plays a PC replay back with fast unseen seeking, cross-room jumps, local checkpoints, speed
// control, single-frame stepping, and hash verification when played unseeked.
#include "replay.h"
#include "crash.h"
#include "mods.h"
#include "movie.h"
#include "pacing.h"
#include "pad-word.h"
#include "present.h"
#include "repair.h"
#include "replay-ui.h"
#include "replay-cache.h"
#include "replay-graphics.h"
#include "replay-audio.h"
#include "replayed.h"
#include "snapshot.h"
#include "soft-sound.h"
#include "tour.h"
#include "video.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    DESYNC_WORDS = 6,
    MAX_DESYNCS = 64,
    DRAG_STEPS = 120,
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

#include "replay-file.h"

// --- Playback, seeking, local checkpoints & cross-room jumps -------------------------------------

static BOOL playing, fast, preparing, trusted;
// Every step from here on is drawn, though unpaced: pair.py compares the pictures with those after a jump.
static uint32_t drawn_from = UINT32_MAX;
static uint32_t frame, next_check, next_state, next_base, next_room;
static uint32_t checked, skipped, differences, corrections;
// Simulation and verification always use local frame numbers. Only the controls
// and the launcher's position reports use the whole run's clock.
static uint32_t run_total;
// One attempt of several in the run, if only that is shown: its first frame and its last.
static uint32_t view_first = 1, view_last;
static BOOL apart;
static BOOL strayed; // The same after a jump, which the result leaves out.
static uint32_t first_apart;
static uint32_t matched; // The last step that was checked before that, and was as recorded.
static char first_what[200];
static int *step_flag, *room_flag; // The same one, except that the first is NULL outside Update.
ReplayText replay_text;

// Interactive playback & seek state.
static volatile LONG req_seek;       // 0 = none, else target frame (1..frame_count)
static volatile LONG req_step_fwd;   // >0 = advance N single frames while paused
static volatile LONG paused_flag;
static volatile LONG speed_idx = DEFAULT_SPEED_INDEX;
static BOOL seeked;                  // TRUE if any seek/jump or non-1 starting frame happened
static uint32_t seek_target;         // 0 when not actively seeking
// On the way there, the steps that freeze pictures which no moment has. After them only the last one is shown.
static struct { uint32_t first, last; } making;
static unsigned req_part, seek_part; // Whose frames those are.
static BOOL advancing;               // To the next part, as this one has ended.
static double next_progress_ms;
static double next_pump_ms;
static double seek_started;
static uint32_t seek_from; // Where the way there began, once it has.
// A jump that takes longer than this shows pictures of the way there, this often. The game gets through 10 seconds of
// the run or more between two of them, so they would flicker if there were any more.
enum { LONG_SEEK_MS = 400, ON_THE_WAY_MS = 200 };
static uint32_t on_the_way; // The step that the next of them shows, or 0.
static double next_on_the_way_ms;
static double landed_ms; // When the place was asked for that the next picture shows, or 0.
static BOOL landed;
static uint32_t undo_start, undo_end;
static struct {
    ReplayAudio audio;
    BYTE *rest;
} undo_more[2 * WINDOW + 1]; // What snapshot.c doesn't have of each step.
static BOOL new_history = TRUE;
static BOOL skip_render;
static uint32_t step_hash; // Of the state that this step began with.
static uint32_t put_right; // The last step that needed what the recording has of it.
static uint32_t missed; // One that this game couldn't put right, until a moment from then on is there.
static BOOL spoiled; // This game isn't as the last moment left it, so a jump has to start from one again.
static struct {
    uint32_t frame, hash;
} again; // A step to come to once more, as the device was lost there. Its hash, so that this isn't taken for a jump.
// How many steps it takes until nothing shows of the exposure that the podrace's rooms had before (replay-graphics.c).
enum { ADAPTED = 720 };
// A long recording's video is made by several games at once, each with a part of it: the steps from
// `video_first` to before `video_end`. A game plays what comes before its part without drawing it, but for
// this many steps, so that its first picture has what the ones before it leave on the screen. The sound
// needs none of them (replayed.c).
enum { VIDEO_LEAD = 60 };
static uint32_t video_first = 1, video_end = UINT32_MAX;
// The steps before then at which the game froze what the part shows, such as the picture behind a menu. 0 for none.
static uint32_t video_froze[8];
static BOOL video_waits;     // It may still go to a moment before that.
static unsigned own_part; // The one this game started with.
static BOOL started; // Past its first screens, to where playback can go.
static uint32_t start_end; // The frame that was at.
static struct {
    BOOL on;
    unsigned part, frame; // Frame 0: the game before has closed, and this one shows nothing yet.
    double ms;            // On the run's clock.
} opening; // A part's first screens, being shown in place of this game's picture.
static char test_seeks[8192], *test_next;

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
            if (sscanf(buffer, "lk { \"over\" : %c", &quote) == 1 && quote == 't')
                InterlockedExchange(&live.closed, 1);
            used = 0;
        }
    }
    // Podrace has gone, and nothing more of the run comes without it.
    if (live.on)
        replay_stop_now();
    return 0;
}

// The last frame that is shown. A live run's moves on.
static uint32_t view_end(void) { return view_last ? view_last : run_total; }

static BOOL refuse(const char *why) {
    say("%s", why);
    tell_launcher("ended", "Could not play: %s", why);
    return FALSE;
}

#include "replay-run.h"

static BOOL init_playback(const WCHAR *path) {
    if (!video_init())
        return refuse("Could not start the video");
    static WCHAR other[4096];
    unsigned part = 0;
    if (resolve_env_path(L"PODRACE_PC_REPLAY_TIMELINE", other, ARRAYSIZE(other))) {
        char number[16] = {0};
        FILE *file = _wfopen(other, L"rb");
        BOOL good = file && load_timeline(file);
        if (file)
            fclose(file);
        GetEnvironmentVariableA("PODRACE_PC_REPLAY_PART", number, sizeof(number));
        part = strtoul(number, NULL, 10);
        if (!good || part >= part_count)
            return refuse("Could not read the run's timeline");
        index_markers();
        find_empty_parts();
    } else {
        BOOL cached = resolve_env_path(L"PODRACE_PC_REPLAY_CACHE", other, ARRAYSIZE(other));
        if (!add_part(_wcsdup(path), cached ? _wcsdup(other) : NULL, 0, 0))
            return refuse("Out of memory");
    }
    own_part = part;
    rec = &parts[part];
    live.on = part_count == 1 && env_flag(L"PODRACE_PC_REPLAY_LIVE");
    // A run watched live always has the launcher's pipe, which Proton's Wine calls a character device.
    if (live.on || GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE) {
        HANDLE t = CreateThread(NULL, 64 * 1024, playback_commands, NULL, 0, NULL);
        if (t)
            CloseHandle(t);
    }
    const char *why = live.on ? live_open() : load_recording();
    if (why)
        return refuse(why);
    if (part_count == 1) {
        run_total = rec->frame_count;
        index_markers();
    }

    preparing = env_flag(L"PODRACE_PC_REPLAY_PREPARE");
    // A video needs every picture drawn.
    fast = preparing || (env_flag(L"PODRACE_PC_REPLAY_FAST") && !video_on());
    static char shots[8192]; // In order.
    if (fast && !preparing && GetEnvironmentVariableA("PODRACE_PC_TEST_SHOTS", shots, sizeof(shots)))
        drawn_from = (uint32_t)max(strtol(shots, NULL, 10) - 600, 1);
    trusted = env_flag(L"PODRACE_PC_REPLAY_STATES");
    if (env_flag(L"PODRACE_PC_REPLAY_SEEKED"))
        seeked = TRUE;
    if (env_flag(L"PODRACE_PC_REPLAY_PAUSED"))
        InterlockedExchange(&paused_flag, 1);
    if (env_flag(L"PODRACE_PC_REPLAY_HIDDEN"))
        replay_ui_hide(TRUE);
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
            if (from_val > rec->frame_count)
                from_val = rec->frame_count;
            seek_target = (uint32_t)from_val;
            seeked = TRUE;
        }
    }
    if (video_on()) {
        char text[16] = {0};
        if (GetEnvironmentVariableA("PODRACE_PC_VIDEO_FROM", text, sizeof(text)))
            video_first = min(max(strtoul(text, NULL, 10), 1ul), (unsigned long)rec->frame_count);
        if (GetEnvironmentVariableA("PODRACE_PC_VIDEO_TO", text, sizeof(text)) && strtoul(text, NULL, 10) > video_first)
            video_end = strtoul(text, NULL, 10);
        for (uint32_t i = 0; i < marker_count; ++i)
            if (markers[i].kind == REPLAY_MARKER_PAUSE && markers[i].frame > rec->offset &&
                markers[i].frame < rec->offset + video_first)
                video_froze[0] = markers[i].frame - rec->offset;
        video_from(replay_time(rec->offset + video_first));
        video_waits = parts[part].cache && *parts[part].cache;
    }
    DWORD length = GetEnvironmentVariableA("PODRACE_PC_TEST_SEEKS", test_seeks, sizeof(test_seeks));
    if (!fast && length && length < sizeof(test_seeks) && !env_flag(L"PODRACE_PC_REPLAY_SEEKED"))
        test_next = test_seeks;
    if (live.on) {
        if (!fast && !replay_audio_install())
            return refuse("Could not install the sound");
    } else if (preparing || !fast) {
        BOOL good = TRUE;
        for (unsigned i = 0; good && i < part_count; ++i)
            good = replay_cache_add(parts[i].cache, parts[i].frame_count);
        // The game that prepares is never heard, but keeps what would be.
        if (!good || (preparing && !soft_sound_install()) ||
            !replay_cache_install(part, preparing ? CACHE_PREPARE : video_on() ? CACHE_FILM : CACHE_WATCH) ||
            !replay_audio_install())
            return refuse("Could not install replay checkpoints");
    }
    if (preparing || video_on())
        SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    playing = TRUE;
    repair_alone();
    tour_init();
    say("playing replay (%u frames, %u hashes, %u states%s%s)", rec->frame_count, rec->check_count,
        rec->state_count, trusted ? "" : ", file states untrusted",
        seek_target ? ", starting with seek" : "");
    return TRUE;
}

// When this frame's picture gives way to the next. The recording's last has a sixtieth of a second: what comes
// after it is from another game, which may have been started much later.
static uint32_t frame_until(uint32_t at) {
    uint32_t next = replay_time(rec->offset + at + 1);
    return at < rec->frame_count ? next : min(next, replay_time(rec->offset + at) + 17);
}

static void finish(void) {
    video_finish(frame > rec->frame_count ? frame_until(rec->frame_count) : replay_time(rec->offset + frame), !apart);
    if (preparing)
        replay_cache_finish();
    if (part_count > 1)
        tell_launcher("transport", "%u", (unsigned)speed_idx);
    int result = apart ? FAILED : (corrections || !checked || seeked) ? CORRECTED : VERIFIED;
    say("replay %s frames=%u hashes=%u mismatches=%u corrections=%u skipped=%u seeked=%d%s",
        apart         ? "failed"
        : seeked      ? "seeked"
        : corrections ? "corrected"
        : checked     ? "complete"
                      : "unchecked",
        rec->frame_count, checked, differences, corrections, skipped, seeked ? 1 : 0, rec->note);
    if (apart)
        tell_launcher("ended", "Failed: different from frame %u on (%s)%s", first_apart, first_what, rec->note);
    else if (seeked)
        tell_launcher("ended", "Played (seeked, not verified)%s", rec->note);
    else if (corrections)
        tell_launcher("ended", "Played with %u correction%s%s", corrections, corrections == 1 ? "" : "s", rec->note);
    else if (!checked)
        tell_launcher("ended", "Played, but the file has nothing to check it with%s", rec->note);
    else
        tell_launcher("ended", "Verified%s", rec->note);
    TerminateProcess(GetCurrentProcess(), result);
}

void replay_ended(void) {
    if (playing && (!live.on || live.over) && frame == rec->frame_count)
        finish();
}

static void differs(uint32_t expected, uint32_t actual, const char *what) {
    if (seeked) {
        strayed = TRUE;
        if (!differences++)
            say("replay after seek differs at frame %u expected=%08x actual=%08x (%s)",
                frame, expected, actual, what);
        return;
    }
    apart = TRUE;
    first_apart = frame;
    ++differences;
    snprintf(first_what, sizeof(first_what), "%s", what);
    say("replay mismatch frame=%u expected=%08x actual=%08x (%s)", frame, expected, actual, what);
    tell_launcher("mismatch", "Different at frame %u (%s)", frame, what);
}

static void reset_cursors_to(uint32_t f) {
    matched = 0;
    next_check = 0;
    while (next_check < rec->check_count && rec->checks[next_check].frame < f)
        ++next_check;
    next_state = 0;
    while (next_state < rec->state_count && rec->states[next_state].head.frame < f)
        ++next_state;
    next_base = 0;
    while (next_base < rec->state_count && rec->states[next_base].head.base < f)
        ++next_base;
    next_room = 0;
    while (next_room < rec->room_count && get_u32(rec->rooms[next_room]) < f)
        ++next_room;
}

static void check(const uint32_t words[STATE_WORDS], uint32_t actual) {
    while (next_check < rec->check_count && rec->checks[next_check].frame < frame)
        ++next_check;
    if (next_check == rec->check_count || rec->checks[next_check].frame != frame || again.frame)
        return;
    const Check *c = &rec->checks[next_check];
    if (replaced(frame)) {
        ++skipped;
        return;
    }
    ++checked;
    if (apart || strayed)
        return;
    if (actual == c->hash) {
        matched = frame;
        return;
    }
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

// The undo ring and file deltas have a single room as their base. Local images
// own their pages and graphics references independently of that history.
static void leave_history(void) {
    snapshot_reset();
    new_history = TRUE;
    undo_start = undo_end = 0;
}

static BOOL load_moment(uint32_t at, int *flag) {
    if (!replay_cache_load(at, flag))
        return FALSE;
    leave_history();
    missed = 0;
    spoiled = FALSE;
    strayed = seeked && !replay_cache_hash(at);
    return TRUE;
}

// The game that prepares puts the same things right, and has a moment from then. Unlike what the recording has, that
// also fits a game that came from the middle of a room.
static BOOL use_moment(uint32_t expected, uint32_t *actual) {
    uint32_t words[STATE_WORDS];
    if (!trusted || replay_cache_hash(frame) != expected || !snapshot_allowed(step_flag))
        return FALSE;
    replay_audio_silence(); // It comes back as the picture is shown.
    if (load_moment(frame, step_flag))
        *actual = game_state(words);
    return *actual == expected;
}

// Returns the state's hash after it.
static uint32_t use_states(const uint32_t now[STATE_WORDS], uint32_t actual) {
    for (; next_state < rec->state_count && rec->states[next_state].head.frame <= frame; ++next_state) {
        const State *s = &rec->states[next_state];
        const StateHead *h = &s->head;
        if (h->frame != frame || (actual == h->hash && (seeked || !apart)))
            continue;
        BOOL quiet = h->reason == STATE_REPAIR && !apart && repaired_at(frame);
        if (!apart && !quiet && !seeked)
            differs(h->hash, actual, "its saved state");
        const char *why = NULL;
        if (!trusted)
            why = "the file isn't trusted";
        else if (!snapshot_allowed(step_flag))
            why = "the game is loading";
        else if (now[WORD_LEVEL] != h->level)
            why = "the game is in another level";
        // A state only has what changed since then.
        else if (state_base() != h->base || ((apart || strayed) && matched < h->base))
            why = "its room began differently";
        else if (!snapshot_save(frame, *step_flag))
            why = "out of memory";
        else if (!state_apply(h, s->data + sizeof(*h), &why))
            snapshot_load(frame, step_flag);
        else {
            actual = h->hash;
            *step_flag = (int)h->flag;
            snapshot_save(frame, *step_flag);
            undo_start = undo_end = 0; // The steps before lead to what this replaced.
        }
        if (why && use_moment(h->hash, &actual))
            why = NULL;
        if (why) {
            say("replay state at frame %u not used: %s", frame, why);
            strayed = seeked;
            if (seeked && trusted && replay_cache_nearest(frame) != frame)
                missed = frame; // The game that prepares isn't there yet.
            else if (quiet)
                differs(h->hash, actual, "after a repair");
            continue;
        }
        say("replay %s at frame %u", quiet ? "followed a repair" : "corrected", frame);
        put_right = frame;
        strayed = FALSE;
        if (quiet || seeked)
            continue;
        ++corrections;
        apart = FALSE;
        tell_launcher("corrected", "Put right at frame %u", frame);
    }
    return actual;
}

// Comes to this step again from the last moment, or starts again with a jump. A moment has what a lost device takes
// along, such as the picture behind a pause menu, and the game gets to recover the device even if the replay is paused.
static BOOL come_again(void) {
    uint32_t to = seek_target ? seek_target : frame;
    if (fast || live.on || video_on() || opening.on || (seek_target && &parts[seek_part] != rec) ||
        !replay_cache_nearest(to))
        return FALSE;
    if (!InterlockedCompareExchange(&req_seek, (LONG)to, 0)) {
        req_part = rec - parts;
        if (!seek_target) {
            again.frame = frame;
            again.hash = step_hash;
        }
    }
    return TRUE;
}

// Whether everything that this step starts from is in a moment.
static BOOL movable(void) { return replay_text.on ? room_flag != NULL : snapshot_allowed(step_flag); }

// The game recovers a lost device between two steps, and nothing else does while the replay is paused.
static void recover(void) {
    if (come_again())
        return;
    if (movable())
        ((void (*)(void))0x521700)();
    else if (frame < rec->frame_count && !movie_on() && ((HRESULT (*)(void))0x527750)() == D3DERR_DEVICENOTRESET)
        InterlockedCompareExchange(&req_step_fwd, 1, 0); // With no moment to come from, it takes a step.
}

// What this game has isn't right any more.
static void start_from_moment(void) {
    leave_history();
    spoiled = TRUE;
    come_again();
}
void replay_device_reset(void) { start_from_moment(); }

// Once the game that prepares has got past something that this one couldn't put right, this one can go on from there,
// unless that one couldn't either.
static void fetch_missed(void) {
    if (!missed || replay_cache_alone())
        return;
    replay_cache_poll();
    uint32_t at = replay_cache_nearest(max(frame, seek_target));
    if (at < missed)
        return;
    if (replay_cache_hash(at))
        start_from_moment();
    else
        missed = 0;
}

static void begin_room(void) {
    if (live.on) {
        started = started || snapshot_allowed(step_flag);
        return; // Nobody goes back in it.
    }
    if (!snapshot_allowed(step_flag)) {
        if (!new_history)
            leave_history();
        return;
    }
    while (next_base < rec->state_count && rec->states[next_base].head.base < frame)
        ++next_base;
    if (new_history || (next_base < rec->state_count && rec->states[next_base].head.base == frame)) {
        leave_history();
        new_history = !snapshot_save(frame, *step_flag);
        if (!started && !new_history) {
            started = TRUE;
            start_end = frame;
        }
    }
}

static void capture_local_checkpoints(void) {
    // A video's game never goes back, so it keeps neither moments nor the steps to undo.
    if ((fast && !preparing) || live.on || (video_on() && !video_waits) || !movable() ||
        (new_history && !replay_text.on))
        return;
    // A text counts how long it has been going.
    BOOL needed = replay_text.on ? !*(const float *)0x792e4c : frame == state_base() || frame == put_right;
    if (!missed) // No one should come back to what isn't right.
        replay_cache_step(frame, *room_flag, apart || strayed ? 0 : step_hash, needed);
    if (preparing && replay_cache_complete())
        finish();
    if (preparing || replay_text.on || video_on())
        return;
    if (seek_target && (!paused_flag || seek_target - frame >= STEP_PRECAPTURE))
        return;
    unsigned slot = frame % ARRAYSIZE(undo_more);
    BYTE *rest = undo_more[slot].rest;
    if (!rest && !(rest = undo_more[slot].rest = malloc(replay_cache_rest(NULL, FALSE))))
        return;
    if (snapshot_save(frame, *step_flag)) {
        if (!undo_start || (undo_end != frame && undo_end + 1 != frame))
            undo_start = frame;
        undo_end = frame;
        undo_more[slot].audio = replay_audio;
        replay_cache_rest(rest, FALSE);
    }
}

static BOOL can_undo(uint32_t target) {
    return undo_start && target >= undo_start && target <= undo_end && snapshot_has(target);
}

// How many of the steps before one that is shown have to be drawn. Shiny characters reflect the last step's picture,
// where they reflect the one before it. Further back than this it's too small to see.
static unsigned reflections(unsigned at) {
    BOOL before, after;
    replay_cache_shiny(at, &before, &after);
    return before || after || replay_graphics_shiny(at) ? REPLAY_REFLECTED : 1;
}

enum { MAX_PAST_END = 3600 };
static unsigned steps_past_end;

// The launcher starts another game there, as that part has no moments yet.
static void leave_for(unsigned part, uint32_t target) {
    tell_launcher("jump", "%u/%u/%u", parts[part].offset + target, (unsigned)speed_idx, (unsigned)paused_flag);
    TerminateProcess(GetCurrentProcess(), 0);
}

static void start_again(unsigned part, uint32_t target) {
    DWORD was_paused = InterlockedCompareExchange(&paused_flag, 0, 0) ? 1u : 0u;
    DWORD spd = (DWORD)InterlockedCompareExchange(&speed_idx, 0, 0) & 7u;
    DWORD code = REPLAY_SEEK_MAGIC | (spd << 25) | (was_paused << 24) | (replay_ui_hidden() ? 1u << 23 : 0) |
                 (target & 0x007fffffu);
    if (part_count > 1)
        leave_for(part, target); // The runner would go back to the part it was started with.
    say("starting again at frame %u", target);
    TerminateProcess(GetCurrentProcess(), code);
}

void replay_start_again(void) {
    if (preparing)
        replay_stop_now();
    start_again(seek_target ? seek_part : (unsigned)(rec - parts), seek_target ? seek_target : frame);
}

static BOOL enter_part(unsigned part) {
    if (!replay_cache_has(part))
        return FALSE;
    Recording *was = rec;
    rec = &parts[part];
    const char *why = load_recording();
    if (why || !replay_cache_part(part)) {
        say("can't go on to part %u: %s", part + 1, why ? why : "it isn't ready");
        rec = was;
        return FALSE;
    }
    tell_launcher("part", "%u", part);
    return TRUE;
}

// The first frame that playback can go to in a part, or 0 if that isn't known. What comes before is the game
// starting, which looks the same each time, so it ends as this game's own did until the part's moments are ready.
static uint32_t opening_end(unsigned part) {
    const Recording *own = &parts[own_part], *it = &parts[part];
    if (it->empty)
        return it->frame_count + 1;
    uint32_t end = replay_cache_nearest_in(part, 1);
    if (end || !start_end)
        return end;
    end = start_end;
    if (own->movie && end >= own->movie_end)
        end -= own->movie_end - own->movie;
    if (it->movie)
        end += it->movie_end - it->movie;
    return min(end, it->frame_count);
}

static BOOL in_opening(unsigned part, uint32_t target) {
    return started && present_has_start() && target < opening_end(part);
}

// The picture for a frame of a part's start. All of it is as in this game's own start, but for when the Nvidia
// movie was skipped.
static void show_start(const Recording *part, unsigned at) {
    const Recording *own = &parts[own_part];
    if (part->movie && at >= part->movie && at < part->movie_end) {
        present_start_movie((at - part->movie) * 1000.0 / 60, replay_at_normal_speed());
        return;
    }
    movie_quiet();
    if (part->movie && at >= part->movie_end)
        at -= part->movie_end - part->movie;
    if (own->movie && at >= own->movie)
        at += own->movie_end - own->movie;
    present_start(at);
}

// Shows a part's start from this frame on, over the time it took when it was recorded, as games that are closed and
// opened again count in a run. `after_last`: from the end of the part before. Then sets where to go on.
static void show_opening(unsigned *part, uint32_t *target, BOOL after_last) {
    enum { MOST_CLOSED_MS = 15000 }; // A run that was saved can go on another day.
    uint32_t base = parts[*part].offset, end = opening_end(*part);
    uint32_t until = replay_time(base + end - (end > parts[*part].frame_count));
    if (end > parts[*part].frame_count)
        until += 1000 / 60;
    opening.on = TRUE;
    opening.part = *part;
    opening.frame = after_last ? 0 : *target;
    opening.ms = replay_time(base + opening.frame);
    if (after_last)
        opening.ms = max(opening.ms, (double)replay_time(base + 1) - MOST_CLOSED_MS);
    seek_target = 0;
    unsigned shown = UINT_MAX;
    double before = pacing_now_ms(), next_draw = before;
    while (opening.ms < until && !req_seek) {
        replay_pump_seek();
        double now = pacing_now_ms();
        if (InterlockedCompareExchange(&req_step_fwd, 0, 0) > 0) {
            InterlockedDecrement(&req_step_fwd);
            ++opening.frame;
            opening.ms = opening.frame < end ? replay_time(base + opening.frame) : until;
        } else if (!paused_flag && !replay_ui_dragging()) {
            opening.ms += (now - before) * replay_speeds[InterlockedCompareExchange(&speed_idx, 0, 0)];
            while (opening.frame + 1 < end && replay_time(base + opening.frame + 1) <= opening.ms)
                ++opening.frame;
        }
        before = now;
        replay_cache_poll();
        if (opening.frame != shown || now >= next_draw) {
            if (opening.frame != shown)
                show_start(&parts[*part], shown = opening.frame);
            if (!present_replay_redraw()) {
                recover();
                shown = UINT_MAX;
            }
            crash_other_picture();
            next_draw = now + 1000.0 / 60;
        }
        MsgWaitForMultipleObjects(0, NULL, FALSE, replay_cache_ahead(2) ? 0 : 2, QS_ALLINPUT);
    }
    opening.on = FALSE;
    movie_close();
    LONG asked = InterlockedExchange(&req_seek, 0);
    if (asked) {
        seeked = TRUE;
        advancing = FALSE;
        *part = req_part;
        *target = (uint32_t)asked;
    } else if (end > parts[*part].frame_count) {
        *part = next_part(*part);
        *target = 1;
    } else {
        *target = end;
    }
}

// A saved state precedes its numbered input. A scan from the current picture
// instead starts with the next input.
static BOOL handle_seek_request(unsigned part, uint32_t target) {
    making.first = making.last = 0;
    if (target != seek_target || part != seek_part) {
        seek_started = pacing_now_ms();
        seek_from = on_the_way = 0;
    }
    seeked = seeked || !(advancing || (target == again.frame && &parts[part] == rec));
    seek_target = target;
    seek_part = part;
    pacing_reanchor();
    BOOL here = &parts[part] == rec;
    // The first step after a jump has none before it here to reflect, but the moment does. It also has what the first
    // one with something shiny reflects, which is a picture from long before.
    uint32_t before = min(reflections(target), target);
    BOOL shiny, later;
    replay_cache_shiny(target, &shiny, &later);
    BOOL reflects = before == 1 || (shiny && can_undo(target - before)) || !replay_cache_nearest(target);
    if (here && target <= frame && !new_history && snapshot_allowed(step_flag) && can_undo(target) && reflects) {
        uint32_t from = target - before;
        while (!can_undo(from))
            ++from;
        snapshot_load(from, step_flag);
        replay_cache_undone();
        replay_graphics_restored(FALSE);
        replay_audio = undo_more[from % ARRAYSIZE(undo_more)].audio;
        replay_cache_rest(undo_more[from % ARRAYSIZE(undo_more)].rest, TRUE);
        undo_end = frame = from;
        reset_cursors_to(frame);
        return TRUE;
    }
    replay_cache_poll();
    if (in_opening(part, target) && !movable() && (frame < rec->frame_count || ++steps_past_end < MAX_PAST_END)) {
        if (!InterlockedCompareExchange(&req_seek, (LONG)target, 0))
            req_part = part;
        return FALSE;
    }
    for (BOOL after_last = advancing; in_opening(part, target);) {
        unsigned was = part;
        show_opening(&part, &target, after_last);
        after_last = advancing && part != was;
        if (part == part_count) {
            // The run ends with the game's start.
            finish();
        }
        here = &parts[part] == rec;
        seek_target = target;
        seek_part = part;
        seek_started = pacing_now_ms();
        pacing_reanchor();
        replay_cache_poll();
    }
    unsigned best = here ? replay_cache_nearest(target) : replay_cache_nearest_in(part, target);
    // Before the first of them are only the game's own loading screens.
    if (here && !best && target <= frame)
        best = replay_cache_first();
    if (best > target)
        seek_target = target = best;
    // What the game froze is in no moment that shows it. So it first goes to where it froze that, and then on from there.
    // To draw that, it may need what it had frozen before. It can freeze something at each of several steps.
    uint32_t first = 0, last = 0;
    for (uint32_t froze, at = target; (froze = replay_cache_lacks(part, at)); at = first = froze)
        if (!first || first - froze > 30 || replay_cache_starts(part, froze, first))
            last = froze;
    if (first)
        best = replay_cache_nearest_in(part, first);
    BOOL jump = best && (!here || target <= frame || spoiled || best > frame + 30 || (first && first <= frame) ||
                         replay_cache_starts(part, frame, best));
    if (jump && !movable() && (frame < rec->frame_count || ++steps_past_end < MAX_PAST_END)) {
        // Loading screens sample input outside Update. Finish that loop unseen, past the recording's end if
        // it stops there.
        if (!InterlockedCompareExchange(&req_seek, (LONG)target, 0))
            req_part = part;
        return FALSE;
    }
    if (!here && !best && replay_cache_waiting(part) && frame < rec->frame_count) {
        if (!InterlockedCompareExchange(&req_seek, (LONG)target, 0))
            req_part = part;
        return FALSE;
    }
    steps_past_end = 0;
    if (jump && movable() && (here || enter_part(part)) && load_moment(best, room_flag)) {
        step_flag = replay_text.on ? NULL : room_flag;
        advancing = FALSE;
        making.first = first;
        making.last = last;
        frame = best;
        reset_cursors_to(frame);
        return TRUE;
    }
    if (!here)
        leave_for(part, target);
    if (target > frame) {
        making.first = first;
        making.last = last;
        return FALSE;
    }

    // Outside the live history, restart from recorded inputs
    // with PODRACE_PC_REPLAY_FROM=target, preserving pause state and playback speed.
    start_again(part, target);
    return FALSE;
}

// Whether the picture of step `at` needs this step's.
static BOOL leads_to(uint32_t at) {
    return frame <= at && frame + (replay_graphics_adapts() ? ADAPTED : VIDEO_LEAD) >= at;
}

static BOOL leads_to_video(void) {
    for (unsigned i = 0; i < ARRAYSIZE(video_froze); ++i)
        if (leads_to(video_froze[i]))
            return TRUE;
    return leads_to(video_first);
}

// Where the steps that step `at` needs begin. Moments have the pictures from before, but of the size that the replay
// is watched at.
static uint32_t lead_to(uint32_t at) {
    const uint32_t lead = replay_graphics_adapts() ? ADAPTED : VIDEO_LEAD, first = replay_cache_first();
    return max(at > lead ? at - lead : 1, first);
}

// The game that makes a part of a video goes to the last moment before it, as soon as it knows the file to fit.
static BOOL skip_to_video(void) {
    if (!video_waits || !movable() || !replay_cache_first())
        return FALSE;
    video_waits = FALSE;
    uint32_t at = 0, best = replay_cache_nearest(lead_to(video_first));
    // What is there tells whether it needs more.
    while (best != at && (at || best > frame + 30) && replay_cache_whole(best) && load_moment(best, room_flag)) {
        at = best;
        uint32_t from = lead_to(video_first);
        // What the game froze before that and shows in the video is made again, in the video's size. So is what it froze
        // earlier and that is in one of those.
        memset(video_froze, 0, sizeof(video_froze));
        uint32_t until = min(video_end, rec->frame_count);
        for (unsigned i = 0; i < ARRAYSIZE(video_froze) && (video_froze[i] = replay_cache_shows(from, until)); ++i) {
            until = video_froze[i];
            from = min(from, lead_to(until));
        }
        best = min(best, replay_cache_nearest(from));
    }
    GraphicsContent sound;
    if (!at)
        return FALSE;
    if (!replay_cache_sound(&sound) || !replay_audio_go_on(sound.data, sound.size))
        say("a sound is missing at frame %u", at);
    step_flag = replay_text.on ? NULL : room_flag;
    frame = at;
    reset_cursors_to(frame);
    return TRUE;
}

static BOOL long_seek(double now) { return seek_target && seek_from && now - seek_started >= LONG_SEEK_MS; }

// Whether this step is one to show on a long way to a place. Those that its picture reflects are drawn before it.
static BOOL shown_on_the_way(double now) {
    if (on_the_way < frame)
        on_the_way = 0;
    if (!on_the_way && long_seek(now) && now >= next_on_the_way_ms && !movie_on())
        on_the_way = frame + reflections(frame);
    if (on_the_way != frame)
        return FALSE;
    next_on_the_way_ms = now + ON_THE_WAY_MS;
    return TRUE;
}

void replay_play_frame(PadWord out[2]) {
    if (!playing)
        return;

    if (seek_target && !seek_started)
        seek_started = pacing_now_ms();
    if (!fast && !video_on())
        replay_ui_poll_pad();
    fetch_missed();
    LONG pending_seek = InterlockedExchange(&req_seek, 0);
    unsigned part = req_part;
    if (live.on)
        live_step();
    if (!live.on && !pending_seek && !making.last && &parts[seek_part] == rec && seek_target > frame + 120) {
        // Another game may have got closer by now than this one has.
        replay_cache_poll();
        if (replay_cache_nearest(seek_target) > frame + 120)
            pending_seek = (LONG)seek_target, part = seek_part;
    }
    if (making.last && frame >= making.last && !pending_seek && seek_target > frame) {
        // The picture is there now, or can't be made.
        replay_cache_made(making.last, NULL);
        pending_seek = (LONG)seek_target;
        part = seek_part;
    }
    unsigned next = next_part(rec - parts);
    // A video has a game for each part.
    if (!pending_seek && !video_on() && frame == rec->frame_count && next < part_count &&
        (replay_cache_has(next) || in_opening(next, 1))) {
        // The run goes on in its next part, from when that was started.
        advancing = TRUE;
        pending_seek = 1;
        part = next;
    }
    if (!fast && (pending_seek || seek_target))
        replay_audio_silence();
    BOOL restored = pending_seek > 0 ? handle_seek_request(part, (uint32_t)pending_seek) : skip_to_video();

    if (!restored && frame == rec->frame_count && steps_past_end) {
        skip_render = TRUE;
        out[0] = out[1] = 0;
        return;
    }
    // A video's next part is another game's.
    if (!restored && (++frame > rec->frame_count || frame == video_end || rec->offset + frame > view_end()))
        finish();
    repair_diverge(frame);
    uint32_t words[STATE_WORDS], actual = game_state(words);
    check(words, actual);
    step_hash = use_states(words, actual);
    if (again.frame && !req_seek && (frame == again.frame || seek_target != again.frame)) {
        seeked = seeked || frame != again.frame || step_hash != again.hash;
        again.frame = 0;
    }
    begin_room();
    capture_local_checkpoints();
    tour_step(frame);
    // Update seek & render-skip state.
    BOOL is_seeking = seek_target > 0 && (frame < seek_target || req_seek);
    if (seek_target && !is_seeking) {
        say("replay reached frame %u in %.1f ms", frame, pacing_now_ms() - seek_started);
        landed_ms = seek_started;
        landed = TRUE;
        seek_target = 0;
        // A drag can land many times. Leave audio quiet until release.
        if (!replay_ui_dragging() && !paused_flag)
            replay_audio_resume();
        pacing_reanchor();
    }
    if (is_seeking) {
        double now = pacing_now_ms();
        if (!seek_from)
            seek_from = frame;
        skip_render = started || fast || live.on; // Its first screens are drawn even so, to keep them.
        if (!fast && skip_render && shown_on_the_way(now)) {
            skip_render = FALSE;
        } else if (!fast && now >= next_progress_ms) {
            next_progress_ms = now + 50.0;
            present_replay_redraw();
            crash_other_picture();
        }
    } else {
        int si = (int)InterlockedCompareExchange(&speed_idx, 0, 0);
        if (si < 0) si = 0;
        if (si >= SPEED_COUNT) si = SPEED_COUNT - 1;
        double spd = replay_speeds[si];
        pacing_set_speed(spd);
        // Above 1x, skip presenting intermediate frames so VSync never caps fast playback.
        if (fast) {
            skip_render = frame < drawn_from;
        } else if (spd > 1.0 && !paused_flag && frame != rec->frame_count && rec->offset + frame != view_end() &&
                   !seek_started) {
            unsigned stride = (unsigned)(spd + 0.5);
            skip_render = (frame % stride) != 0;
        } else {
            skip_render = FALSE;
        }
        seek_started = 0;
        if (preparing && frame % 600 == 0)
            crash_other_picture();
        // A movie is read a picture at a time, so it is drawn.
        if (video_on())
            skip_render = frame < video_first && !leads_to_video() && !movie_on();
        if (video_on() || preparing)
            video_step(replay_time(rec->offset + frame), frame_until(frame));
        // The picture of a place that was jumped to comes first.
        if (!fast && !live.on && !video_on() && !landed_ms)
            replay_cache_ahead(1);
        static BOOL told;
        if (!told)
            tell_launcher("playing", "%s", "");
        told = TRUE;
    }
    out[0] = rec->pads[frame - 1][0];
    out[1] = rec->pads[frame - 1][1];
}

// A room is built from the seeds as they are then.
static void play_room(void) {
    while (next_room < rec->room_count && get_u32(rec->rooms[next_room]) < frame)
        ++next_room;
    if (next_room == rec->room_count || get_u32(rec->rooms[next_room]) != frame)
        return;
    const uint8_t *room = rec->rooms[next_room++];
    BOOL same = TRUE, reseeded = rec->desync_count && get_u32(room + 8) & ROOM_RESEEDED;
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
    next_pump_ms = now + 8.0;
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            replay_stop_now();
            return;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    window_answered();
    replay_ui_poll_pad();
    replay_ui_poll_drag();
}

static BOOL at_the_end(void) {
    if (opening.on || (live.on && !live.over))
        return FALSE;
    return rec->offset + frame == view_end() || (frame == rec->frame_count && next_part(rec - parts) == part_count);
}

void replay_pause_loop(void) {
    // The device also presents during startup, before the first recorded input.
    if (!playing || !frame || video_on())
        return;
    // pair.py drives the same controls a viewer uses, after each landing.
    if (test_next && *test_next && !seek_target && !req_seek) {
        char *start = test_next;
        unsigned target = strtoul(start, &test_next, 10);
        if (start == test_next)
            test_next = NULL;
        else {
            if (*test_next == ',')
                ++test_next;
            replay_request_seek(target);
        }
    }
    // Give the last picture time to register before returning the result to the launcher.
    if (!fast && at_the_end() && !paused_flag && !req_seek) {
        double until = pacing_now_ms() + 750.0;
        while (!paused_flag && !req_seek && pacing_now_ms() < until) {
            replay_pump_seek();
            Sleep(4);
        }
    }
    // Check if stepping forward one frame.
    if (InterlockedCompareExchange(&req_step_fwd, 0, 0) > 0) {
        InterlockedDecrement(&req_step_fwd);
        return;
    }
    if (seek_target > 0 || InterlockedCompareExchange(&req_seek, 0, 0) > 0)
        return;
    if (!paused_flag && !replay_ui_dragging()) {
        replay_audio_resume(); // If the pointer was let go just as the picture landed.
        return;
    }

    movie_quiet();
    replay_audio_pause();
    present_replay_redraw();
    double last_draw = pacing_now_ms();
    double last_beat = last_draw;
    while ((paused_flag || replay_ui_dragging()) &&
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
        window_answered();
        replay_ui_poll_pad();
        replay_ui_poll_drag();
        fetch_missed();
        double now = pacing_now_ms();
        if (now - last_beat >= 1000.0) {
            // The watchdog counts shown/other pictures, never skipped simulation frames.
            if (!present_replay_redraw())
                recover();
            crash_other_picture();
            last_beat = now;
        }
        if (now - last_draw >= 12.0 && replay_ui_take_dirty()) {
            if (!present_replay_redraw())
                recover();
            last_draw = now;
        }
        MsgWaitForMultipleObjects(0, NULL, FALSE, replay_cache_ahead(2) ? 0 : 4, QS_ALLINPUT);
    }
    pacing_reanchor();
    if (InterlockedCompareExchange(&req_step_fwd, 0, 0) > 0)
        InterlockedDecrement(&req_step_fwd);
    if (!req_seek && !paused_flag)
        replay_audio_resume();
}

#include "replay-controls.h"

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
    if (flag)
        room_flag = flag;
    replay_record_flag(flag);
}

void replay_leaving(void) {
    if (playing)
        leave_history();
    else
        replay_record_leave();
}

void replay_room_built(unsigned at, BOOL reseeded) {
    if (playing)
        play_room();
    else
        replay_room(at, reseeded);
}

unsigned replay_current(void) { return playing ? frame : replay_recorded(); }
BOOL replay_playing(void) { return playing; }
BOOL replay_fast(void) { return playing && (fast || video_on() || seek_target > 0 || paused_flag); }
BOOL replay_preparing(void) { return playing && preparing; }
BOOL replay_unseen(void) { return playing && (preparing || video_on()); }
BOOL replay_skip_render(void) { return playing && skip_render; }
BOOL replay_makes_picture(void) { return playing && seek_target && frame == making.last; }
BOOL replay_reflected(void) {
    if (!playing || !skip_render)
        return FALSE;
    for (unsigned i = reflections(frame); i; --i)
        if (seek_target == frame + i || on_the_way == frame + i || replay_cache_due(frame + i))
            return TRUE;
    // A pause may begin with something shiny in view that no moment around it has.
    if (seek_target && frame < making.last && frame + REPLAY_REFLECTED >= making.first)
        return TRUE;
    // The next may be one whose picture the game keeps, and that isn't known before it.
    if (preparing && replay_graphics_mirrored() == frame)
        return TRUE;
    // A moment has the exposures of the steps before it. Past the last moment, those of so many steps are enough.
    return replay_graphics_adapts() && !video_on() &&
           (preparing || (replay_cache_last() < max(frame + 1, seek_target) && seek_target <= frame + ADAPTED));
}
BOOL replay_on_the_way(void) { return playing && seek_target && on_the_way && on_the_way == frame && !skip_render; }
BOOL replay_landed(void) {
    BOOL was = landed;
    landed = FALSE;
    return was;
}
void replay_showed(void) {
    if (landed_ms)
        say("replay showed frame %u after %.1f ms", frame, pacing_now_ms() - landed_ms);
    landed_ms = 0;
}
BOOL replay_starting(void) { return playing && !live.on && !started && !fast && !video_on() && frame && !movie_on(); }
BOOL replay_seeking(void) { return playing && seek_target; }
BOOL replay_at_normal_speed(void) {
    return !seek_target && !paused_flag && !replay_ui_dragging() && speed_idx == DEFAULT_SPEED_INDEX;
}
BOOL replay_has_movie(unsigned at) { return playing && rec->movie && rec->movie == at; }
