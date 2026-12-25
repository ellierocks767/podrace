// SPDX-License-Identifier: GPL-2.0-or-later
// High-resolution waitable-timer pacing and D3DKMT latent sync,
// ported from Cantina (Source/Retail/Vsync.cpp and Lockstep.cpp).
#include "pacing.h"

#include <mmsystem.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

// d3dkmthk.h definitions (not shipped by MinGW); exported by gdi32.dll on Windows 7+
// and by win32u.dll on Wine.
typedef UINT D3DKMT_HANDLE;

typedef struct {
    HDC hdc;
    D3DKMT_HANDLE adapter;
    LUID luid;
    UINT source;
} OpenAdapterFromHdc;

typedef struct {
    D3DKMT_HANDLE adapter;
    D3DKMT_HANDLE device;
    UINT source;
} WaitForVerticalBlank;

typedef struct {
    D3DKMT_HANDLE adapter;
} CloseAdapter;

typedef LONG(APIENTRY *OpenAdapterFn)(OpenAdapterFromHdc *);
typedef LONG(APIENTRY *WaitVblankFn)(const WaitForVerticalBlank *);
typedef LONG(APIENTRY *CloseAdapterFn)(const CloseAdapter *);

typedef HANDLE(WINAPI *CreateWaitableTimerExWFn)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);

static LONGLONG qpc_freq;
static LONGLONG qpc_origin;
static BOOL trace_enabled;

static void ensure_clock(void) {
    if (qpc_freq)
        return;
    LARGE_INTEGER freq, origin;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&origin);
    qpc_freq = freq.QuadPart;
    qpc_origin = origin.QuadPart;
}

LONGLONG pacing_ticks_per_sec(void) {
    ensure_clock();
    return qpc_freq;
}

LONGLONG pacing_now_ticks(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

double pacing_now_ms(void) {
    ensure_clock();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)(t.QuadPart - qpc_origin) * 1000.0 / (double)qpc_freq;
}

// --- High-resolution waitable timer + fallback --------------------------------

static HANDLE pace_timer;
static BOOL pace_timer_init;
static BOOL pace_period_set;
static volatile LONG timer_status_ready;
static DWORD power_error, timer_error;
static MMRESULT period_result;
static PaceWake step_wake;

// Windows 11 drops the timer resolution and clock speed of a covered or minimized window.
// The partner waits for this side, so ask it not to. Older versions refuse; that's fine.
static DWORD keep_timer_resolution(void) {
    struct {
        ULONG version, control, state;
    } power = {1, 0x1 | 0x4, 0}; // EXECUTION_SPEED | IGNORE_TIMER_RESOLUTION, both off
    typedef BOOL(WINAPI * SetProcessInformationFn)(HANDLE, int, void *, DWORD);
    SetProcessInformationFn set = (SetProcessInformationFn)(void *)GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation");
    if (!set)
        return ERROR_PROC_NOT_FOUND;
    return set(GetCurrentProcess(), 4, &power, sizeof(power)) ? ERROR_SUCCESS : GetLastError();
}

static void init_pace_timer(void) {
    if (pace_timer_init)
        return;
    pace_timer_init = TRUE;
    // The game sleeps 1 to 3 ms on its main thread, and so does the GPU wait. At Windows'
    // default resolution each can take 15.6 ms, a whole frame. Wine always sleeps 1 ms.
    power_error = keep_timer_resolution();
    period_result = timeBeginPeriod(1);
    pace_period_set = period_result == TIMERR_NOERROR;
    enum {
        MANUAL_RESET_FLAG = 0x00000001u,
        HIGH_RES_FLAG = 0x00000002u, // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Win10 1803+)
    };
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    timer_error = ERROR_PROC_NOT_FOUND;
    if (kernel32) {
        CreateWaitableTimerExWFn create_ex =
            (CreateWaitableTimerExWFn)(void *)GetProcAddress(kernel32, "CreateWaitableTimerExW");
        if (create_ex) {
            pace_timer = create_ex(NULL, NULL, MANUAL_RESET_FLAG | HIGH_RES_FLAG, TIMER_ALL_ACCESS);
            timer_error = pace_timer ? ERROR_SUCCESS : GetLastError();
        }
    }
    InterlockedExchange(&timer_status_ready, 1);
    if (pace_timer) {
        if (trace_enabled)
            fprintf(stderr, "Podrace PC: pacer: high-resolution waitable timer active\n");
    } else {
        if (trace_enabled)
            fprintf(stderr, "Podrace PC: pacer: using Sleep(1) fallback\n");
    }
}

size_t pacing_format_timer(char *text, size_t cap) {
    if (!InterlockedCompareExchange(&timer_status_ready, 0, 0))
        return 0;
    int n = snprintf(text, cap, " power_throttling=%s(%lu) timer_period_1ms=%s(%u) wait_timer=%s(%lu)",
                     power_error ? "refused" : "off", power_error,
                     period_result ? "refused" : "active", period_result,
                     timer_error ? "Sleep" : "high-res", timer_error);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

PaceWake pacing_sleep_until(double target_ms) {
    init_pace_timer();
    PaceWake wake = {0};
    double now = pacing_now_ms();
    if (now >= target_ms)
        return wake;
    if (pace_timer) {
        const double high_res_spin_ms = 0.35;
        while (target_ms - now > high_res_spin_ms) {
            double wait_ms = target_ms - now - high_res_spin_ms;
            if (wait_ms > 8.0)
                wait_ms = 8.0;
            LONGLONG ticks_100ns = (LONGLONG)(wait_ms * 10000.0);
            if (ticks_100ns < 1)
                ticks_100ns = 1;
            LARGE_INTEGER due;
            due.QuadPart = -ticks_100ns;
            SetWaitableTimer(pace_timer, &due, 0, NULL, NULL, FALSE);
            WaitForSingleObject(pace_timer, 20);
            double woke = pacing_now_ms();
            wake.wait_late_ms = fmax(wake.wait_late_ms, woke - (now + ticks_100ns / 10000.0));
            now = woke;
        }
    } else {
        const double fallback_spin_ms = 1.2;
        while (target_ms - now > fallback_spin_ms) {
            Sleep(1);
            double woke = pacing_now_ms();
            wake.wait_late_ms = fmax(wake.wait_late_ms, woke - (now + 1.0));
            now = woke;
        }
    }
    while (now < target_ms) {
        YieldProcessor();
        now = pacing_now_ms();
    }
    wake.deadline_late_ms = now - target_ms;
    return wake;
}

PaceWake pacing_step_wake(void) { return step_wake; }

// --- Vblank watcher thread and latent sync ------------------------------------

static SRWLOCK vblank_lock = SRWLOCK_INIT;
static struct {
    double anchor;
    double period;
    BOOL valid;
} vblank_clock;

static _Atomic(HWND) watched_window;
static _Atomic(HMONITOR) watched_monitor_handle;
static _Atomic(BOOL) watched_windowed;
static HANDLE vblank_thread;
static int latent_sync_enabled = -1; // -1 until read from PODRACE_PC_LATENT_SYNC

// Main thread only.
static struct {
    BOOL fullscreen_vsync;
    LeadEstimate lead;
    BOOL hold;
    BOOL locked;
    BOOL aimed;   // target is this frame's vblank
    BOOL arrived; // and steering has caught up with it
    BOOL measuring;
    BOOL skip_next;
    int multiple;
    int late_run;
    int skip_cooldown;
    double step_start;
    double present_start;
    double target;
    double last_lead;
    double refresh_hz;
    uint32_t steered;
    uint32_t late;
    uint32_t skipped;
    double lead_sum;
    double shift_sum;
} sync_state;

static PaceSchedule pace_sched;
static double pace_speed = 1.0;

void pacing_set_speed(double speed) {
    if (speed < 0.25)
        speed = 0.25;
    if (speed > 8.0)
        speed = 8.0;
    if (pace_speed != speed) {
        pace_speed = speed;
        pace_sched.has_deadline = false;
    }
}
static unsigned test_hitch_every;
static unsigned test_hitch_ms;
static unsigned test_hitch_frames;

static _Atomic(long) measured_millihz;

static void publish_clock(const VblankFit *fit) {
    atomic_store_explicit(&measured_millihz, vblank_fit_valid(fit) ? lround(1000000.0 / fit->period) : 0,
                          memory_order_relaxed);
    AcquireSRWLockExclusive(&vblank_lock);
    vblank_clock.valid = vblank_fit_valid(fit);
    vblank_clock.anchor = fit->anchor;
    vblank_clock.period = fit->period;
    ReleaseSRWLockExclusive(&vblank_lock);
}

static HMONITOR current_watched_monitor(void) {
    if (atomic_load_explicit(&watched_windowed, memory_order_relaxed)) {
        HWND wnd = atomic_load_explicit(&watched_window, memory_order_relaxed);
        if (wnd)
            return MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST);
    }
    return atomic_load_explicit(&watched_monitor_handle, memory_order_relaxed);
}

static BOOL open_monitor_adapter(OpenAdapterFn open_fn, HMONITOR monitor, OpenAdapterFromHdc *out) {
    MONITORINFOEXW info;
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, (LPMONITORINFO)&info))
        return FALSE;
    HDC dc = CreateDCW(NULL, info.szDevice, NULL, NULL);
    if (!dc)
        return FALSE;
    memset(out, 0, sizeof(*out));
    out->hdc = dc;
    LONG status = open_fn(out);
    DeleteDC(dc);
    if (status != 0) {
        if (trace_enabled)
            fprintf(stderr, "Podrace PC: latent sync: D3DKMTOpenAdapterFromHdc failed (%#lx)\n",
                    (unsigned long)status);
        return FALSE;
    }
    return TRUE;
}

// Testing only: PODRACE_PC_TEST_VBLANK_HZ=59.94 stands in for display vblanks where
// none can be watched (e.g. headless Wine), to exercise steering against an external clock.
static double test_vblank_hz(void) {
    char value[32] = {0};
    if (!GetEnvironmentVariableA("PODRACE_PC_TEST_VBLANK_HZ", value, sizeof(value)))
        return 0.0;
    double hz = atof(value);
    return (hz >= 20.0 && hz <= 500.0) ? hz : 0.0;
}

static void run_test_vblanks(double hz) {
    if (trace_enabled)
        fprintf(stderr, "Podrace PC: latent sync: test vblanks at %.4f Hz\n", hz);
    double period = 1000.0 / hz;
    double first = pacing_now_ms();
    VblankFit fit;
    vblank_fit_reset(&fit);
    for (int64_t i = 1;; ++i) {
        double vblank = first + (double)i * period;
        while (pacing_now_ms() < vblank)
            Sleep(1);
        vblank_fit_add(&fit, vblank);
        publish_clock(&fit);
    }
}

static void *find_d3dkmt_proc(HMODULE gdi, HMODULE win32u, const char *gdi_name, const char *win32u_name) {
    FARPROC fn = gdi ? GetProcAddress(gdi, gdi_name) : NULL;
    if (!fn && win32u)
        fn = GetProcAddress(win32u, win32u_name);
    return (void *)fn;
}

static BOOL timer_release;

// What the display did even when its rate is too uneven to fit.
static float vblank_gap[256];
static _Atomic(unsigned) vblank_gap_count;

static int compare_gaps(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

void pacing_vblank_gaps(double at[3]) {
    float sorted[ARRAYSIZE(vblank_gap)];
    unsigned count = min(atomic_load(&vblank_gap_count), (unsigned)ARRAYSIZE(vblank_gap));
    memcpy(sorted, vblank_gap, count * sizeof(*sorted));
    qsort(sorted, count, sizeof(*sorted), compare_gaps);
    for (int i = 0; i < 3; ++i)
        at[i] = count ? sorted[count * (i ? i == 1 ? 50 : 95 : 5) / 100] : 0.0;
}

static DWORD WINAPI vblank_worker(void *unused) {
    (void)unused;
    BOOL raised = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    fprintf(stderr, "Podrace PC: scheduling: vblank priority HIGHEST %s(%lu)\n",
            raised ? "active" : "refused", raised ? 0ul : GetLastError());
    double test_hz = test_vblank_hz();
    if (test_hz > 0.0) {
        run_test_vblanks(test_hz);
        return 0;
    }
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    if (!gdi)
        gdi = LoadLibraryW(L"gdi32.dll");
    HMODULE win32u = LoadLibraryW(L"win32u.dll");
    OpenAdapterFn open_fn =
        (OpenAdapterFn)find_d3dkmt_proc(gdi, win32u, "D3DKMTOpenAdapterFromHdc", "NtGdiDdDDIOpenAdapterFromHdc");
    WaitVblankFn wait_fn = (WaitVblankFn)find_d3dkmt_proc(gdi, win32u, "D3DKMTWaitForVerticalBlankEvent",
                                                          "NtGdiDdDDIWaitForVerticalBlankEvent");
    CloseAdapterFn close_fn =
        (CloseAdapterFn)find_d3dkmt_proc(gdi, win32u, "D3DKMTCloseAdapter", "NtGdiDdDDICloseAdapter");
    if (!open_fn || !wait_fn || !close_fn) {
        if (trace_enabled || timer_release)
            fprintf(stderr, "Podrace PC: latent sync: off, no D3DKMT vblank events here\n");
        return 0;
    }
    VblankFit fit;
    vblank_fit_reset(&fit);
    uint32_t events = 0, failures = 0;
    double last_event = 0.0;
    for (;;) {
        HMONITOR monitor = current_watched_monitor();
        OpenAdapterFromHdc adapter;
        if (!open_monitor_adapter(open_fn, monitor, &adapter)) {
            if (trace_enabled || timer_release)
                fprintf(stderr, "Podrace PC: latent sync: off, cannot open display adapter\n");
            break;
        }
        vblank_fit_reset(&fit);
        publish_clock(&fit);
        BOOL logged = FALSE;
        uint32_t since_open = 0;
        WaitForVerticalBlank req = {.adapter = adapter.adapter, .device = 0, .source = adapter.source};
        for (;;) {
            LONG status = wait_fn(&req);
            double t = pacing_now_ms();
            if (status != 0) {
                ++failures;
                if (trace_enabled || timer_release)
                    fprintf(stderr, "Podrace PC: latent sync: vblank wait failed (%#lx)\n",
                            (unsigned long)status);
                break;
            }
            if (last_event > 0.0) {
                unsigned next = atomic_load(&vblank_gap_count);
                vblank_gap[next % ARRAYSIZE(vblank_gap)] = (float)(t - last_event);
                atomic_store(&vblank_gap_count, next + 1 < 0x7fffff00u ? next + 1 : 256);
            }
            last_event = t;
            vblank_fit_add(&fit, t);
            publish_clock(&fit);
            ++events;
            ++since_open;
            if (vblank_fit_valid(&fit) && !logged) {
                logged = TRUE;
                if (trace_enabled)
                    fprintf(stderr, "Podrace PC: latent sync: display refreshes at %.4f Hz (vblank source %u)\n",
                            1000.0 / fit.period, adapter.source);
            }
            // A variable display has no steady rate while the game loads.
            if (!logged && since_open >= 600 && !timer_release) {
                if (trace_enabled)
                    fprintf(stderr, "Podrace PC: latent sync: off, %u vblank events without a steady refresh\n",
                            since_open);
                failures = 1000;
                break;
            }
            if ((since_open & 63u) == 0 && current_watched_monitor() != monitor)
                break;
        }
        CloseAdapter closing = {.adapter = adapter.adapter};
        close_fn(&closing);
        vblank_fit_reset(&fit);
        publish_clock(&fit);
        if (failures >= 8) {
            if (trace_enabled || timer_release)
                fprintf(stderr, "Podrace PC: latent sync: off after %u vblank events\n", events);
            break;
        }
        Sleep(100);
    }
    return 0;
}

static double release_at, release_wait = RELEASE_INITIAL_MS;
static UINT mode_hz;
static ScanoutObservation scanout;

void pacing_timer_release(BOOL enabled, UINT hz, BOOL fixed) {
    mode_hz = hz;
    // A mode this slow leaves variable refresh no room.
    scanout = (ScanoutObservation){.state = fixed || (hz && hz <= 65) ? 0 : -1};
    timer_release = enabled;
    release_at = 0.0;
    release_wait = RELEASE_INITIAL_MS;
}

double pacing_measured_hz(void) {
    return atomic_load_explicit(&measured_millihz, memory_order_relaxed) / 1000.0;
}

// At a high mode rate, an event every 16.67 ms at a stable phase of
// Present is consistent with VRR. The event API cannot prove scanout.
BOOL pacing_observed_fixed(void) { return timer_release && scanout.state == 0; }

void pacing_observe_release(double call_ms) {
    if (!timer_release || mode_hz <= 65)
        return;
    AcquireSRWLockShared(&vblank_lock);
    double period = vblank_clock.period;
    double anchor = vblank_clock.anchor;
    BOOL valid = vblank_clock.valid;
    ReleaseSRWLockShared(&vblank_lock);
    int previous = scanout.state;
    observe_scanout(&scanout, mode_hz, call_ms, valid ? period : 0.0, anchor);
    if (scanout.state != previous) {
        fprintf(stderr, "Podrace PC: measured %.3f Hz, vblanks %s; pacing=%s\n", 1000.0 / period,
                scanout.state ? "track Present (consistent with VRR)" : "at fixed mode rate",
                scanout.state                                          ? "QPC release"
                : refreshes_per_step(period, PACE_STEP_MS, 0.003) ? "QPC release aligned to fixed refresh"
                                                                       : "QPC release, uneven frame holds");
    }
}

static double steer_release(double start_ms) {
    if (scanout.state != 0)
        return 0.0;
    AcquireSRWLockShared(&vblank_lock);
    double period = vblank_clock.period, anchor = vblank_clock.anchor;
    BOOL valid = vblank_clock.valid;
    ReleaseSRWLockShared(&vblank_lock);
    // Without VSync the picture changes as soon as it's sent, so send it just before the vblank.
    double margin = sync_state.fullscreen_vsync ? 1.0 : 0.15;
    return valid ? release_shift(start_ms + release_wait, anchor, period, margin) : 0.0;
}

BOOL pacing_ready(double ready_ms) {
    if (!timer_release || !sync_state.measuring)
        return TRUE;
    BOOL late = release_at > 0.0 && ready_ms > release_at;
    lead_add_cpu(&sync_state.lead, ready_ms - sync_state.step_start);
    if (late)
        lead_late(&sync_state.lead);
    else
        lead_on_time(&sync_state.lead);
    if (lead_ready(&sync_state.lead))
        release_wait = release_offset(release_wait, lead_value(&sync_state.lead, RELEASE_MAX_MS));
    return !late;
}

double pacing_release_wait(void) { return release_wait; }

static double vsync_steer(double start_ms, double step_period_ms, BOOL starting_over) {
    sync_state.aimed = FALSE;
    if (latent_sync_enabled != 1)
        return 0.0;
    AcquireSRWLockShared(&vblank_lock);
    double anchor = vblank_clock.anchor;
    double period = vblank_clock.period;
    BOOL valid = vblank_clock.valid;
    ReleaseSRWLockShared(&vblank_lock);

    int multiple = valid ? refreshes_per_step(period, step_period_ms, 0.003) : 0;
    if (multiple == 0 || !lead_ready(&sync_state.lead)) {
        if (sync_state.locked) {
            sync_state.locked = FALSE;
            if (trace_enabled)
                fprintf(stderr, "Podrace PC: latent sync: released (display %.4f Hz, steps %.4f Hz)\n",
                        valid ? 1000.0 / period : 0.0, 1000.0 / step_period_ms);
        }
        return 0.0;
    }
    double lead = lead_value(&sync_state.lead, 0.8 * step_period_ms);
    double finish = start_ms + lead;
    double shift = starting_over ? vblank_snap(finish, anchor, period)
                                 : vblank_correction(finish, anchor, period, 0.3, 0.5);
    double moved = finish + shift;
    double phase = vblank_phase(moved, anchor, period);
    sync_state.target = moved - phase;
    sync_state.aimed = TRUE;
    sync_state.arrived = fabs(phase) <= VBLANK_ARRIVED_MS;
    if (!sync_state.locked || multiple != sync_state.multiple) {
        sync_state.locked = TRUE;
        sync_state.multiple = multiple;
        sync_state.refresh_hz = 1000.0 / period;
        if (trace_enabled)
            fprintf(stderr, "Podrace PC: latent sync: locked to %.4f Hz, %d refresh%s/step, lead %.2f ms%s\n",
                    sync_state.refresh_hz, multiple, multiple == 1 ? "" : "es", lead,
                    sync_state.fullscreen_vsync ? " (fullscreen VSync)" : "");
    }
    sync_state.refresh_hz = 1000.0 / period;
    sync_state.last_lead = lead;
    ++sync_state.steered;
    sync_state.lead_sum += lead;
    sync_state.shift_sum += shift;
    return shift;
}

static void vsync_step_start(double now_ms) {
    if (latent_sync_enabled != 1)
        return;
    sync_state.step_start = now_ms;
    sync_state.measuring = TRUE;
}

void pacing_init(BOOL trace) {
    trace_enabled = trace;
    ensure_clock();
    lead_reset(&sync_state.lead);
    char hitch[32] = {0};
    unsigned every = 0, ms = 0;
    if (GetEnvironmentVariableA("PODRACE_PC_TEST_HITCH", hitch, sizeof(hitch)) &&
        sscanf(hitch, "%u:%u", &every, &ms) == 2 && every > 0 && ms > 0 && ms <= 500) {
        test_hitch_every = every;
        test_hitch_ms = ms;
        if (trace_enabled)
            fprintf(stderr, "Podrace PC: pacer: test hitch %u ms every %u frames\n", ms, every);
    }
}

void pacing_test_hitch(void) {
    if (!test_hitch_every)
        return;
    if (++test_hitch_frames % test_hitch_every == 0)
        Sleep(test_hitch_ms);
}

BOOL pacing_catching_up(void) {
    return pace_sched.catching_up ? TRUE : FALSE;
}

void pacing_shift_clock(double delta_ms) {
    pace_shift_deadline(&pace_sched, delta_ms);
}

void pacing_shutdown(void) {
    InterlockedExchange(&timer_status_ready, 0);
    if (pace_timer) {
        CloseHandle(pace_timer);
        pace_timer = NULL;
    }
    if (pace_period_set) {
        timeEndPeriod(1);
        pace_period_set = FALSE;
    }
    pace_timer_init = FALSE;
}

void vsync_watch(HWND window, HMONITOR monitor, BOOL windowed, BOOL vsync, BOOL hold) {
    if (latent_sync_enabled < 0) {
        char value[8] = {0};
        GetEnvironmentVariableA("PODRACE_PC_LATENT_SYNC", value, sizeof(value));
        latent_sync_enabled = (value[0] == '0') ? 0 : 1;
        if (latent_sync_enabled == 0 && trace_enabled)
            fprintf(stderr, "Podrace PC: latent sync: off (PODRACE_PC_LATENT_SYNC=0)\n");
    }
    if (latent_sync_enabled == 0)
        return;
    atomic_store_explicit(&watched_window, window, memory_order_relaxed);
    atomic_store_explicit(&watched_monitor_handle, monitor, memory_order_relaxed);
    atomic_store_explicit(&watched_windowed, windowed, memory_order_relaxed);
    sync_state.fullscreen_vsync = !windowed && vsync;
    sync_state.hold = !windowed && !vsync && hold;
    sync_state.aimed = FALSE;
    lead_reset(&sync_state.lead);
    sync_state.measuring = FALSE;
    sync_state.skip_next = FALSE;
    sync_state.late_run = 0;
    sync_state.skip_cooldown = 0;
    if (!vblank_thread)
        vblank_thread = CreateThread(NULL, 64 * 1024, vblank_worker, NULL, 0, NULL);
}

BOOL pacing_vblank_enabled(HMONITOR monitor, UINT refresh_hz) {
    if (latent_sync_enabled != 1)
        return FALSE;
    if (test_vblank_hz() > 0.0)
        return TRUE;
    if (!timer_release && refresh_hz > 0 && !refresh_fits_steps(refresh_hz))
        return FALSE;
    HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
    HMODULE win32u = GetModuleHandleW(L"win32u.dll");
    if (!win32u)
        win32u = LoadLibraryW(L"win32u.dll");
    OpenAdapterFn open_fn = (OpenAdapterFn)find_d3dkmt_proc(
        gdi, win32u, "D3DKMTOpenAdapterFromHdc", "NtGdiDdDDIOpenAdapterFromHdc");
    WaitVblankFn wait_fn = (WaitVblankFn)find_d3dkmt_proc(
        gdi, win32u, "D3DKMTWaitForVerticalBlankEvent", "NtGdiDdDDIWaitForVerticalBlankEvent");
    CloseAdapterFn close_fn = (CloseAdapterFn)find_d3dkmt_proc(
        gdi, win32u, "D3DKMTCloseAdapter", "NtGdiDdDDICloseAdapter");
    if (!open_fn || !wait_fn || !close_fn)
        return FALSE;
    OpenAdapterFromHdc adapter;
    if (!open_monitor_adapter(open_fn, monitor, &adapter))
        return FALSE;
    CloseAdapter closing = {.adapter = adapter.adapter};
    close_fn(&closing);
    return TRUE;
}

void pacing_wait(BOOL (*pending)(void)) {
    init_pace_timer();
    step_wake = (PaceWake){0};
    double step_ms = PACE_STEP_MS / pace_speed;
    double now = pacing_now_ms();
    BOOL behind = pace_sched.has_deadline && now > pace_sched.deadline &&
                  now - pace_sched.deadline <= PACE_CATCHUP_MAX_MS;
    BOOL starting_over = !pace_sched.has_deadline || now - pace_sched.deadline > PACE_CATCHUP_MAX_MS;
    // Behind, a frame has no vblank of its own: it's shown as soon as it's ready.
    double shift = 0.0;
    if (pace_speed != 1.0)
        sync_state.aimed = FALSE;
    else if (behind)
        sync_state.aimed = FALSE;
    else if (timer_release)
        shift = steer_release(starting_over ? now : pace_sched.deadline);
    else
        shift = vsync_steer(starting_over ? now : pace_sched.deadline, step_ms, starting_over);
    double target = pace_plan_target(&pace_sched, now, step_ms, shift);
    release_at = pace_speed == 1.0 ? target + release_wait : 0.0;
    if (target > now) {
        // A known correction costs several milliseconds before the next Present.
        // Give it a head start without advancing any subsequent deadline.
        if (pending && target - now > 2.0)
            step_wake.wait_late_ms = pacing_sleep_until(target - 2.0).wait_late_ms;
        BOOL finish_wait = !pending || !pending();
        if (finish_wait) {
            PaceWake wake = pacing_sleep_until(target);
            step_wake.wait_late_ms = fmax(step_wake.wait_late_ms, wake.wait_late_ms);
        }
        now = pacing_now_ms();
        if (finish_wait)
            step_wake.deadline_late_ms = fmax(0.0, now - target);
        if (now - pace_sched.deadline > PACE_CATCHUP_MAX_MS) {
            pace_sched.deadline = now + step_ms;
            pace_sched.catching_up = false;
        } else {
            pace_sched.catching_up = (now >= pace_sched.deadline);
        }
    }
    if (!pace_sched.catching_up && pace_speed == 1.0)
        vsync_step_start(now);
}

BOOL vsync_before_present(double now_ms) {
    if (timer_release || !sync_state.measuring)
        return TRUE;
    if (sync_state.skip_next) {
        sync_state.skip_next = FALSE;
        sync_state.measuring = FALSE;
        ++sync_state.skipped;
        return FALSE;
    }
    sync_state.present_start = now_ms;
    return TRUE;
}

// The game's work varies by milliseconds from frame to frame. Shown as soon as it's drawn, a
// quick frame tears that far above the bottom of the screen. The Present itself takes a moment.
double vsync_hold_until(void) {
    if (timer_release)
        return release_at;
    return sync_state.measuring && sync_state.hold && sync_state.locked && sync_state.aimed
               ? sync_state.target - 0.15
               : 0.0;
}

void vsync_after_present(double presented_ms, double done_ms, BOOL missed) {
    if (timer_release) {
        release_at = 0.0;
        sync_state.measuring = FALSE;
        return;
    }
    if (!sync_state.measuring)
        return;
    sync_state.measuring = FALSE;
    (void)presented_ms;
    lead_add_cpu(&sync_state.lead, sync_state.present_start - sync_state.step_start);
    if (sync_state.skip_cooldown > 0)
        --sync_state.skip_cooldown;
    if (!sync_state.locked || !sync_state.aimed) {
        lead_add_gpu(&sync_state.lead, done_ms - sync_state.present_start);
        return;
    }
    // Still on the way to its vblank, a frame that misses it doesn't mean the lead is short.
    if (!sync_state.arrived) {
        if (!missed && done_ms <= sync_state.target)
            lead_add_gpu(&sync_state.lead, done_ms - sync_state.present_start);
        return;
    }
    // Late: GPU finished after the vblank this frame aimed for, so the flip waits a refresh.
    if (missed || done_ms > sync_state.target + 0.25) {
        ++sync_state.late;
        lead_late(&sync_state.lead);
        // With fullscreen VSync and one back buffer, two late frames in a row mean the flip
        // queue is a refresh behind: drop one present to empty it.
        if (sync_state.fullscreen_vsync && ++sync_state.late_run >= 2 && sync_state.skip_cooldown == 0) {
            sync_state.skip_next = TRUE;
            sync_state.skip_cooldown = 30;
            sync_state.late_run = 0;
        }
        return;
    }
    sync_state.late_run = 0;
    lead_on_time(&sync_state.lead);
    lead_add_gpu(&sync_state.lead, done_ms - sync_state.present_start);
}

void vsync_report(void) {
    if (latent_sync_enabled != 1 || sync_state.steered == 0)
        return;
    fprintf(stderr,
            "Podrace PC: latent sync: %u frames on %.4f Hz vblanks (x%d), lead mean %.2f ms "
            "(now %.2f, margin %.2f), mean shift %+.3f ms, %u late, %u skipped\n",
            sync_state.steered, sync_state.refresh_hz, sync_state.multiple,
            sync_state.lead_sum / sync_state.steered, sync_state.last_lead, sync_state.lead.margin,
            sync_state.shift_sum / sync_state.steered, sync_state.late, sync_state.skipped);
    sync_state.steered = 0;
    sync_state.late = 0;
    sync_state.skipped = 0;
    sync_state.lead_sum = 0.0;
    sync_state.shift_sum = 0.0;
}
