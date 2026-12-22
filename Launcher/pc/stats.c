// SPDX-License-Identifier: GPL-2.0-or-later
// Always-on, cheap run statistics written to stderr (pc-run.log / pc-game.log).
// Fixed-size static histograms only: no heap allocation, no per-frame I/O,
// and no state touched by snapshots or rollback replays.
#include "stats.h"
#include "stock.h"
#include "audit.h"
#include "pacing.h"

#include <cpuid.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PODRACE_BUILD_VERSION
#define PODRACE_BUILD_VERSION "dev"
#endif

#define STATS_REPORT_INTERVAL_MS 60000.0

static SRWLOCK stats_lock = SRWLOCK_INIT;
static volatile LONG stats_initialized;
static volatile LONG stats_finished;
static volatile LONG startup_logged;

static struct {
    BOOL linked;
    BOOL replay_mode;
    int seat;
    double start_ms;
    double last_report_ms;

    // Step accounting (main thread, non-replaying only).
    BOOL step_open;
    BOOL step_accounted;
    uint64_t shown;
    uint64_t caught_up;
    uint64_t dropped;
    unsigned focus_lost;

    // Present interval and input latency histograms.
    BOOL has_prev_gameplay;
    BOOL prev_gameplay;
    int previous_room;
    StatsRoom room;
    StatsHist present_ms;
    StatsSpikes spikes;
    StatsHist input_ms;
    StatsHist play_frame, play_input;
    uint64_t on_time;

    // Linked-run metrics.
    StatsHist rtt_ms;
    StatsPacketLoss loss;
    unsigned delay;
    unsigned hold;
    BOOL rollback;
    BOOL fallback;
    uint64_t rollbacks;
    uint64_t replay_steps_sum;
    unsigned replay_steps_max;
    StatsHist replay_ms;

    // Partner wait and stall tracking.
    BOOL wait_active;
    double wait_start_ms;
    double wait_total_ms;
    double current_stall_ms;
    double longest_stall_ms;
    double longest_play_wait_ms;

    uint64_t reconnects;
    BOOL desynced;
    unsigned desync_frame;
    unsigned drift[AUDIT_GROUPS]; // The first frame each part of the level differed.
} g;

// Write one complete line straight to stderr's OS handle so it never deadlocks on
// CRT stdio locks during TerminateProcess or DLL_PROCESS_DETACH and never interleaves.
static void write_log_line(const char *text, size_t len) {
    if (!len)
        return;
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err && err != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(err, text, (DWORD)len, &written, NULL);
        return;
    }
    fwrite(text, 1, len, stderr);
    fflush(stderr);
}

// Copy ASCII text, collapsing whitespace and stripping control chars and quotes.
static void sanitize_text(char *dst, size_t cap, const char *src) {
    if (!cap)
        return;
    size_t out = 0;
    BOOL prev_space = TRUE;
    for (const unsigned char *p = (const unsigned char *)(src ? src : ""); *p && out + 1 < cap;
         ++p) {
        unsigned char c = *p;
        if (c == '"' || c == '\r' || c == '\n' || c == '\t')
            c = ' ';
        if (c < 0x20 || c >= 0x7f)
            continue;
        if (c == ' ') {
            if (prev_space)
                continue;
            prev_space = TRUE;
        } else {
            prev_space = FALSE;
        }
        dst[out++] = (char)c;
    }
    while (out > 0 && dst[out - 1] == ' ')
        --out;
    if (!out && cap > 7) {
        memcpy(dst, "unknown", 8);
        return;
    }
    dst[out] = '\0';
}

static void detect_os(char *out, size_t cap) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll) {
        typedef const char *(CDECL * WineVersionFn)(void);
        WineVersionFn wine_ver = (WineVersionFn)(void *)GetProcAddress(ntdll, "wine_get_version");
        if (wine_ver) {
            const char *v = wine_ver();
            char clean[64];
            sanitize_text(clean, sizeof(clean), v);
            snprintf(out, cap, "Wine %s", clean);
            return;
        }
        typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW *);
        RtlGetVersionFn rtl_ver = (RtlGetVersionFn)(void *)GetProcAddress(ntdll, "RtlGetVersion");
        if (rtl_ver) {
            OSVERSIONINFOW info;
            memset(&info, 0, sizeof(info));
            info.dwOSVersionInfoSize = sizeof(info);
            if (rtl_ver(&info) == 0) {
                snprintf(out, cap, "Windows %lu.%lu.%lu", (unsigned long)info.dwMajorVersion,
                         (unsigned long)info.dwMinorVersion, (unsigned long)info.dwBuildNumber);
                return;
            }
        }
    }
    snprintf(out, cap, "Windows unknown");
}

static void detect_cpu(char *out, size_t cap) {
    unsigned eax = 0, ebx = 0, ecx = 0, edx = 0;
    char raw[64];
    memset(raw, 0, sizeof(raw));
    if (__get_cpuid(0x80000000u, &eax, &ebx, &ecx, &edx) && eax >= 0x80000004u) {
        unsigned *words = (unsigned *)raw;
        for (unsigned leaf = 0; leaf < 3; ++leaf) {
            __get_cpuid(0x80000002u + leaf, &words[leaf * 4 + 0], &words[leaf * 4 + 1],
                        &words[leaf * 4 + 2], &words[leaf * 4 + 3]);
        }
        raw[48] = '\0';
        sanitize_text(out, cap, raw);
        return;
    }
    if (__get_cpuid(0, &eax, &ebx, &ecx, &edx)) {
        memcpy(raw + 0, &ebx, 4);
        memcpy(raw + 4, &edx, 4);
        memcpy(raw + 8, &ecx, 4);
        raw[12] = '\0';
        sanitize_text(out, cap, raw);
        return;
    }
    snprintf(out, cap, "unknown");
}

// Read-only check of JP 1.0's static gameplay flags (same condition as link.c's playing(),
// without depending on link.c's step_flag so it works in solo runs too).
static BOOL room_ready(void) {
    return *(int *)0x772438 == -1 && *(int *)0x76b028 == -1 &&
           *(int *)0x3295bd0 == -1 && *(int *)0x769704 == -1 &&
           !*(DWORD *)0x79cb8c && *(float *)0x7732d0 < 0.0f;
}

static BOOL in_gameplay(void) {
    return room_ready() && *(DWORD *)0x78b2b4 && !*(DWORD *)0x32a02e8 &&
           !*(DWORD *)0x77b248 && !*(DWORD *)0x78b348 && !*(DWORD *)0x2f53ccc;
}

static void append_fmt(char *buf, size_t cap, size_t *pos, const char *fmt, ...) {
    if (*pos + 1 >= cap)
        return;
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buf + *pos, cap - *pos, fmt, args);
    va_end(args);
    if (n <= 0)
        return;
    if ((size_t)n >= cap - *pos)
        *pos = cap - 1;
    else
        *pos += (size_t)n;
}

// Caller holds `stats_lock` (or during best-effort detach).
static size_t format_report_locked(char *buf, size_t cap, const char *kind, const char *reason,
                                   double now_ms) {
    size_t pos = 0;
    double elapsed_s = now_ms > g.start_ms ? (now_ms - g.start_ms) / 1000.0 : 0.0;
    uint64_t steps = g.shown + g.caught_up + g.dropped;

    if (reason && reason[0])
        append_fmt(buf, cap, &pos, "Podrace PC: %s (%s)", kind, reason);
    else
        append_fmt(buf, cap, &pos, "Podrace PC: %s", kind);

    append_fmt(buf, cap, &pos, " t=%.1fs steps=%llu shown=%llu catchup=%llu drop=%llu", elapsed_s,
               (unsigned long long)steps, (unsigned long long)g.shown,
               (unsigned long long)g.caught_up, (unsigned long long)g.dropped);

    append_fmt(buf, cap, &pos, " focus_lost=%u", g.focus_lost);
    if (g.present_ms.count) {
        append_fmt(buf, cap, &pos, " present_ms=%.1f/%.1f/%.1f/%.1f",
                   stats_hist_percentile(&g.present_ms, 0.50),
                   stats_hist_percentile(&g.present_ms, 0.95),
                   stats_hist_percentile(&g.present_ms, 0.99), g.present_ms.max_val);
    } else {
        append_fmt(buf, cap, &pos, " present_ms=n/a");
    }

    append_fmt(buf, cap, &pos, " over25=play:%llu/other:%llu over50=play:%llu/other:%llu",
               (unsigned long long)g.spikes.play_gt25, (unsigned long long)g.spikes.other_gt25,
               (unsigned long long)g.spikes.play_gt50, (unsigned long long)g.spikes.other_gt50);

    if (g.play_frame.count) {
        append_fmt(buf, cap, &pos,
                   " gameplay=%llu mean=%.3f within1ms=%llu frame_ms=%.2f/%.2f/%.2f",
                   (unsigned long long)g.play_frame.count, stats_hist_mean(&g.play_frame),
                   (unsigned long long)g.on_time, stats_hist_percentile(&g.play_frame, .50),
                   stats_hist_percentile(&g.play_frame, .99), g.play_frame.max_val);
    }
    if (g.play_input.count)
        append_fmt(buf, cap, &pos, " play_input_ms=%.2f/%.2f/%.2f",
                   stats_hist_percentile(&g.play_input, .50),
                   stats_hist_percentile(&g.play_input, .99), g.play_input.max_val);
    if (g.input_ms.count) {
        append_fmt(buf, cap, &pos, " input_ms=%.1f/%.1f/%.1f",
                   stats_hist_percentile(&g.input_ms, 0.50),
                   stats_hist_percentile(&g.input_ms, 0.95), g.input_ms.max_val);
    } else {
        append_fmt(buf, cap, &pos, " input_ms=n/a");
    }

    if (g.linked) {
        if (g.rtt_ms.count) {
            append_fmt(buf, cap, &pos, " rtt_ms=%.1f/%.1f/%.1f",
                       stats_hist_percentile(&g.rtt_ms, 0.50),
                       stats_hist_percentile(&g.rtt_ms, 0.95), g.rtt_ms.max_val);
        } else {
            append_fmt(buf, cap, &pos, " rtt_ms=n/a");
        }

        append_fmt(buf, cap, &pos, " loss=%.2f%%", stats_loss_percent(&g.loss));

        if (!g.delay) {
            append_fmt(buf, cap, &pos, " delay=n/a");
        } else if (!g.rollback || g.fallback) {
            append_fmt(buf, cap, &pos, " delay=%u(lockstep)", g.delay);
        } else if (g.hold > g.delay) {
            append_fmt(buf, cap, &pos, " delay=%u(hold=%u)", g.delay, g.hold);
        } else {
            append_fmt(buf, cap, &pos, " delay=%u", g.delay);
        }

        double mean_steps = g.rollbacks ? (double)g.replay_steps_sum / (double)g.rollbacks : 0.0;
        append_fmt(buf, cap, &pos, " rollbacks=%llu replayed=%.1f/%u",
                   (unsigned long long)g.rollbacks, mean_steps, g.replay_steps_max);

        if (g.replay_ms.count) {
            append_fmt(buf, cap, &pos, " replay_ms=%.1f/%.1f",
                       stats_hist_percentile(&g.replay_ms, 0.95), g.replay_ms.max_val);
        } else {
            append_fmt(buf, cap, &pos, " replay_ms=0.0/0.0");
        }

        // Include any in-progress partner wait (e.g. if network thread times out while
        // the main thread is blocked in wait_packet).
        double wait_total = g.wait_total_ms;
        append_fmt(buf, cap, &pos, " max_play_wait_ms=%.2f", g.longest_play_wait_ms);
        double longest_stall = g.longest_stall_ms;
        if (g.wait_active && now_ms > g.wait_start_ms) {
            double extra = now_ms - g.wait_start_ms;
            wait_total += extra;
            if (g.current_stall_ms + extra > longest_stall)
                longest_stall = g.current_stall_ms + extra;
        }
        append_fmt(buf, cap, &pos, " wait_ms=%.1f max_stall_ms=%.1f reconnects=%llu", wait_total,
                   longest_stall, (unsigned long long)g.reconnects);

        if (g.desynced)
            append_fmt(buf, cap, &pos, " desync=frame:%u", g.desync_frame);
        else
            append_fmt(buf, cap, &pos, " desync=no");
        const char *separator = " drift=";
        for (unsigned i = 0; i < AUDIT_GROUPS; ++i) {
            if (!g.drift[i])
                continue;
            append_fmt(buf, cap, &pos, "%s%s:%u", separator, audit_name(i), g.drift[i]);
            separator = ",";
        }
        if (*separator == ' ')
            append_fmt(buf, cap, &pos, " drift=no");
    }

    append_fmt(buf, cap, &pos, "\n");
    return pos;
}

void stats_init(BOOL linked, BOOL replay_mode) {
    AcquireSRWLockExclusive(&stats_lock);
    memset(&g, 0, sizeof(g));
    g.linked = linked;
    g.replay_mode = replay_mode;
    g.seat = -1;
    if (linked) {
        char s[2] = {0};
        if (GetEnvironmentVariableA("PODRACE_PC_SEAT", s, sizeof(s)) == 1 &&
            (s[0] == '0' || s[0] == '1'))
            g.seat = s[0] - '0';
    }
    double now = pacing_now_ms();
    g.start_ms = now;
    g.last_report_ms = now;
    InterlockedExchange(&stats_finished, 0);
    InterlockedExchange(&startup_logged, 0);
    InterlockedExchange(&stats_initialized, 1);
    ReleaseSRWLockExclusive(&stats_lock);
}

static void(WINAPI *real_exit_process)(UINT);

static void WINAPI stats_exit_process(UINT code) {
    stats_finish("window closed");
    real_exit_process(code);
}

// Hook ExitProcess by import name so it chains cleanly with replay.c's hook when present.
void stats_hook_exit(void) {
    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *nt = (void *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    DWORD import_rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!import_rva)
        return;
    IMAGE_IMPORT_DESCRIPTOR *imports = (void *)(base + import_rva);
    for (; imports->Name; ++imports) {
        if (_stricmp((char *)(base + imports->Name), "kernel32.dll"))
            continue;
        IMAGE_THUNK_DATA *orig =
            (void *)(base + (imports->OriginalFirstThunk ? imports->OriginalFirstThunk
                                                         : imports->FirstThunk));
        void **slot = (void **)(base + imports->FirstThunk);
        for (; orig->u1.AddressOfData && *slot; ++orig, ++slot) {
            if (IMAGE_SNAP_BY_ORDINAL(orig->u1.Ordinal))
                continue;
            IMAGE_IMPORT_BY_NAME *name = (void *)(base + orig->u1.AddressOfData);
            if (strcmp((const char *)name->Name, "ExitProcess"))
                continue;
            if (*slot == (void *)stats_exit_process)
                return;
            DWORD old;
            if (VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) {
                real_exit_process = (void(WINAPI *)(UINT)) * slot;
                *slot = (void *)stats_exit_process;
                VirtualProtect(slot, sizeof(void *), old, &old);
            }
            return;
        }
    }
}

void stats_log_startup(const char *gpu, UINT width, UINT height, UINT refresh_hz, const char *mode,
                       BOOL vblank_on) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    if (InterlockedExchange(&startup_logged, 1) != 0)
        return;
    char os_name[80], cpu_name[64], gpu_name[128], refresh_str[24], run_str[32];
    detect_os(os_name, sizeof(os_name));
    detect_cpu(cpu_name, sizeof(cpu_name));
    sanitize_text(gpu_name, sizeof(gpu_name), gpu);
    if (refresh_hz)
        snprintf(refresh_str, sizeof(refresh_str), "%uHz", refresh_hz);
    else
        snprintf(refresh_str, sizeof(refresh_str), "unknown");

    AcquireSRWLockShared(&stats_lock);
    BOOL linked = g.linked;
    BOOL replay_mode = g.replay_mode;
    int seat = g.seat;
    ReleaseSRWLockShared(&stats_lock);

    if (linked && seat >= 0)
        snprintf(run_str, sizeof(run_str), "linked(seat=%d)", seat);
    else if (linked)
        snprintf(run_str, sizeof(run_str), "linked");
    else if (replay_mode)
        snprintf(run_str, sizeof(run_str), "replay");
    else
        snprintf(run_str, sizeof(run_str), "%s", stock_timing() ? "stock" : "solo");

    char line[512];
    int n = snprintf(line, sizeof(line),
                     "Podrace PC: startup build=%s run=%s os=\"%s\" cpu=\"%s\" gpu=\"%s\" "
                     "res=%ux%u refresh=%s mode=%s vblank=%s\n",
                     PODRACE_BUILD_VERSION, run_str, os_name, cpu_name, gpu_name, width, height,
                     refresh_str, mode ? mode : "unknown", vblank_on ? "on" : "off");
    if (n > 0) {
        size_t len = (size_t)n >= sizeof(line) ? sizeof(line) - 1 : (size_t)n;
        write_log_line(line, len);
    }
}

static void maybe_emit_periodic(double now_ms) {
    char line[1536];
    size_t len = 0;
    AcquireSRWLockExclusive(&stats_lock);
    if (!InterlockedCompareExchange(&stats_finished, 0, 0) &&
        now_ms - g.last_report_ms >= STATS_REPORT_INTERVAL_MS) {
        g.last_report_ms = now_ms;
        len = format_report_locked(line, sizeof(line), "stats", NULL, now_ms);
    }
    ReleaseSRWLockExclusive(&stats_lock);
    if (len)
        write_log_line(line, len);
}

void stats_step_begin(void) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    g.step_open = TRUE;
    g.step_accounted = FALSE;
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_step_end(double now_ms) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    if (g.step_open && !g.step_accounted) {
        // The renderer skipped IDirect3DDevice9::Present (e.g. device lost).
        ++g.dropped;
        g.has_prev_gameplay = FALSE;
        g.current_stall_ms = 0.0;
    }
    g.step_open = FALSE;
    g.step_accounted = FALSE;
    ReleaseSRWLockExclusive(&stats_lock);
    maybe_emit_periodic(now_ms);
}

void stats_record_present(double now_ms, double interval_ms, BOOL has_interval,
                          double sample_to_present_ms, BOOL has_sample) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    BOOL cur_gameplay = in_gameplay();
    int room = *(int *)0x772434;
    char transition[160];
    int len = 0;
    AcquireSRWLockExclusive(&stats_lock);
    ++g.shown;
    g.step_accounted = TRUE;
    g.current_stall_ms = 0.0;
    // A room can change with no intervening loading-screen Present. Keep that
    // gap in the overall distribution, never in continuous gameplay.
    if (has_interval && room != g.previous_room)
        g.has_prev_gameplay = FALSE;
    StatsRoom previous = g.room;
    if (stats_room_ready(&g.room, room, room_ready(), now_ms, g.wait_total_ms, has_interval))
        len = snprintf(transition, sizeof(transition),
                       "Podrace PC: room from=%d to=%d transition_ms=%.2f wait_ms=%.2f\n",
                       previous.room, room, now_ms - previous.last_ready_ms,
                       g.wait_total_ms - previous.wait_total_ms);
    g.previous_room = room;
    if (has_interval) {
        stats_hist_add(&g.present_ms, interval_ms);
        if (cur_gameplay && g.has_prev_gameplay && g.prev_gameplay) {
            stats_hist_add(&g.play_frame, interval_ms);
            if (fabs(interval_ms - 1000.0 / 60.0) <= 1.0)
                ++g.on_time;
            if (has_sample)
                stats_hist_add(&g.play_input, sample_to_present_ms);
        }
        stats_spikes_add(&g.spikes, interval_ms, g.has_prev_gameplay && g.prev_gameplay,
                         cur_gameplay != FALSE);
    }
    g.has_prev_gameplay = TRUE;
    g.prev_gameplay = cur_gameplay;
    if (has_sample)
        stats_hist_add(&g.input_ms, sample_to_present_ms);
    ReleaseSRWLockExclusive(&stats_lock);
    if (len > 0 && (size_t)len < sizeof(transition))
        write_log_line(transition, (size_t)len);
    maybe_emit_periodic(now_ms);
}

void stats_record_catchup(double now_ms) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    ++g.caught_up;
    g.step_accounted = TRUE;
    g.current_stall_ms = 0.0;
    ReleaseSRWLockExclusive(&stats_lock);
    maybe_emit_periodic(now_ms);
}

void stats_record_drop(double now_ms) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    ++g.dropped;
    g.step_accounted = TRUE;
    g.has_prev_gameplay = FALSE;
    g.current_stall_ms = 0.0;
    ReleaseSRWLockExclusive(&stats_lock);
    maybe_emit_periodic(now_ms);
}

// Leaving or returning to the window: the interval across it counts as `other`, not gameplay.
void stats_record_focus(BOOL active) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    g.has_prev_gameplay = FALSE;
    if (!active)
        ++g.focus_lost;
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_maybe_report(double now_ms) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    maybe_emit_periodic(now_ms);
}

void stats_record_rtt(double rtt_ms) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    stats_hist_add(&g.rtt_ms, rtt_ms);
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_record_packet(uint32_t prev_last, uint32_t cur_last, uint32_t prev_path,
                         uint32_t cur_path) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    stats_loss_add(&g.loss, prev_last, cur_last, prev_path, cur_path);
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_record_delay(unsigned delay, unsigned hold, BOOL rollback) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    g.delay = delay;
    g.hold = hold;
    g.rollback = rollback;
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_record_fallback(void) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    g.fallback = TRUE;
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_record_rollback(unsigned steps, double replay_ms) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0) || !steps)
        return;
    AcquireSRWLockExclusive(&stats_lock);
    ++g.rollbacks;
    g.replay_steps_sum += steps;
    if (steps > g.replay_steps_max)
        g.replay_steps_max = steps;
    stats_hist_add(&g.replay_ms, replay_ms);
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_wait_begin(double now_ms) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    g.wait_active = TRUE;
    g.wait_start_ms = now_ms;
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_wait_end(double now_ms) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    if (g.wait_active) {
        double waited = now_ms > g.wait_start_ms ? now_ms - g.wait_start_ms : 0.0;
        g.wait_active = FALSE;
        g.wait_total_ms += waited;
        g.current_stall_ms += waited;
        if (in_gameplay() && g.current_stall_ms > g.longest_play_wait_ms)
            g.longest_play_wait_ms = g.current_stall_ms;
        if (g.current_stall_ms > g.longest_stall_ms)
            g.longest_stall_ms = g.current_stall_ms;
    }
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_record_reconnect(void) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    AcquireSRWLockExclusive(&stats_lock);
    ++g.reconnects;
    ReleaseSRWLockExclusive(&stats_lock);
}

void stats_record_desync(unsigned frame) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    char line[1536];
    size_t len = 0;
    double now = pacing_now_ms();
    AcquireSRWLockExclusive(&stats_lock);
    if (!g.desynced) {
        g.desynced = TRUE;
        g.desync_frame = frame;
        len = format_report_locked(line, sizeof(line), "stats", "desync", now);
    }
    ReleaseSRWLockExclusive(&stats_lock);
    if (len)
        write_log_line(line, len);
}

BOOL stats_record_drift(unsigned frame) {
    AcquireSRWLockExclusive(&stats_lock);
    unsigned *first = &g.drift[frame % AUDIT_GROUPS];
    BOOL found = !*first;
    if (found)
        *first = frame;
    ReleaseSRWLockExclusive(&stats_lock);
    return found;
}

void stats_finish(const char *reason) {
    if (!InterlockedCompareExchange(&stats_initialized, 0, 0))
        return;
    if (InterlockedExchange(&stats_finished, 1) != 0)
        return;
    char line[1536];
    double now = pacing_now_ms();
    // Avoid blocking forever if another thread died holding the lock during process teardown.
    BOOL locked = TryAcquireSRWLockExclusive(&stats_lock);
    if (!locked) {
        Sleep(1);
        locked = TryAcquireSRWLockExclusive(&stats_lock);
    }
    size_t len = format_report_locked(line, sizeof(line), "summary", reason, now);
    if (locked)
        ReleaseSRWLockExclusive(&stats_lock);
    write_log_line(line, len);
}
