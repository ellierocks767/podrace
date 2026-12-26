// SPDX-License-Identifier: GPL-2.0-or-later
// D3D9 display hooks, frame latency cap and latency summary measurement,
// ported from Cantina (Source/Retail/Dll.cpp).
#include "present.h"
#include "crash.h"
#include "game-start.h"
#include "effects.h"
#include "pacing.h"
#include "replay-ui.h"
#include "replay.h"
#include "shot.h"
#include "stats.h"
#include "stock.h"

#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void measure_scene(IDirect3DDevice9 *device);

static BOOL replace(void **slot, void *hook, void **original) {
    if (*slot == hook)
        return TRUE;
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old))
        return FALSE;
    *original = *slot;
    *slot = hook;
    VirtualProtect(slot, sizeof(void *), old, &old);
    return TRUE;
}

#include "presentation.h"
#include "output.h"
#include "gpu-timing.h"

static const GUID kIID_IDirect3DDevice9Ex = {
    0xb18b10ce, 0x2649, 0x405a, {0x87, 0x0f, 0x95, 0xf7, 0x77, 0xd4, 0x31, 0x3a},
};

#define DXVK_DLL L"podrace-dxvk.dll"

static IDirect3D9 *(WINAPI *factory)(UINT);
static BOOL using_dxvk;
static HRESULT(WINAPI *create_device)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                      D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
static HRESULT(WINAPI *present_device)(IDirect3DDevice9 *, const RECT *, const RECT *, HWND,
                                       const RGNDATA *);

static IDirect3DDevice9 *display_device;
static IDirect3DSurface9 *replay_frozen;
static DWORD main_thread_id;
static BOOL dpi_aware;

static void measure_scene(IDirect3DDevice9 *device) {
    if (gpu.available && device == display_device && GetCurrentThreadId() == main_thread_id &&
        !link_replaying())
        gpu_begin();
}

static BOOL cfg_use_window;
static BOOL cfg_trace;
static BOOL fast_pair;
static BOOL cfg_shots; // pair.py --shots
static BOOL cfg_cap_latency = TRUE;
static BOOL cfg_gpu_timing;
static BOOL cfg_fullscreen_vsync;
static UINT cfg_width;
static UINT cfg_height;
static UINT cfg_refresh;
static BOOL cfg_pick_refresh;
static int vrr = -1;
static BOOL qpc_release, wine_runtime;
static BOOL slow_mode; // near 60 Hz a frame that waits in the queue never leaves it
static const char *vrr_source = "no driver report";
static volatile LONG held_frames, late_frames, skipped_frames, report_active;
static double last_report;

static LONG counted(volatile LONG *count, BOOL reset) {
    return reset ? InterlockedExchange(count, 0) : *count;
}

size_t present_format(char *line, size_t cap, BOOL reset) {
    if (!InterlockedCompareExchange(&report_active, 0, 0))
        return 0;
    double gaps[3];
    pacing_vblank_gaps(gaps);
    int size = snprintf(line, cap,
                        "Podrace PC: presentation: %ld late, %ld skipped, %ld held (%.2f ms after the step), measured %.3f Hz (0 unavailable), "
                        "vblank gaps %.2f/%.2f/%.2f ms\n",
                        counted(&late_frames, reset), counted(&skipped_frames, reset),
                        counted(&held_frames, reset), pacing_release_wait(), pacing_measured_hz(), gaps[0], gaps[1],
                        gaps[2]);
    return size > 0 && (size_t)size < cap ? (size_t)size : 0;
}

void present_report(void) {
    char line[256];
    DWORD written;
    size_t size = present_format(line, sizeof(line), TRUE);
    if (size)
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), line, (DWORD)size, &written, NULL);
}

// NV_GET_VRR_INFO_V1 from NVIDIA's public NVAPI. A requested but inactive
// display can become active only after the exclusive device is created.
static int display_vrr(HMONITOR monitor) {
    vrr_source = "no driver report";
    MONITORINFOEXA info = {.cbSize = sizeof(info)};
    if (on_wine() || !GetMonitorInfoA(monitor, (MONITORINFO *)&info))
        return -1;
    HMODULE dll = LoadLibraryExW(L"nvapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll)
        return -1;
    void *(__cdecl *query)(UINT) = (void *)GetProcAddress(dll, "nvapi_QueryInterface");
    int result = -1;
    if (query) {
        int (__cdecl *init)(void) = query(0x0150e828);
        int (__cdecl *unload)(void) = query(0xd22bdd7e);
        int (__cdecl *display_id)(const char *, UINT *) = query(0xae457190);
        int (__cdecl *get_info)(UINT, void *) = query(0xdf8fda57);
        int (__cdecl *get_adaptive)(UINT, void *) = query(0xb73d1ee9);
        UINT id, data[6] = {sizeof(data) | (1u << 16)};
        if (init && unload && display_id && get_info && init() == 0) {
            if (!display_id(info.szDevice, &id) && !get_info(id, data)) {
                UINT adaptive[10] = {sizeof(adaptive) | (1u << 16)};
                if (data[1] & 17) {
                    result = 1;
                    vrr_source = "NVAPI active";
                } else if (data[1] & 4) {
                    vrr_source = "NVAPI requested, awaiting Present";
                } else if (get_adaptive && !get_adaptive(id, adaptive) && (adaptive[2] & 1)) {
                    result = 0;
                    vrr_source = "G-Sync is off in the NVIDIA driver";
                } else {
                    vrr_source = "NVAPI inactive, engagement undetermined";
                }
            }
            unload();
        }
    }
    FreeLibrary(dll);
    return result;
}

// Two event queries in turn: after each real Present we issue the current frame's
// query and wait for the previous frame's query so at most one frame is queued on the GPU.
static IDirect3DQuery9 *frame_done[2];
static IDirect3DQuery9 *frame_drawn; // the frame about to be shown
static BOOL frame_issued[2];
static int frame_query;
// A late frame costs one capped wait, not a freeze; in co-op the partner waits it out too.
// After repeated trouble the cap rests, then asks without waiting until the GPU answers,
// so a driver that never does costs nothing more. Only a lost device brings a Reset.
#define FRAME_WAIT_MS 50.0
#define FRAME_LATE_LIMIT 3
#define CAP_REST_PRESENTS 600
static unsigned frame_late;
static unsigned cap_rest;
static BOOL cap_probing;

typedef struct {
    unsigned count;
    double mean;
    double m2;
    double max_val;
} Metric;

static void metric_reset(Metric *m) {
    m->count = 0;
    m->mean = 0.0;
    m->m2 = 0.0;
    m->max_val = 0.0;
}

static void metric_add(Metric *m, double x) {
    if (x < 0.0)
        x = 0.0;
    ++m->count;
    double delta = x - m->mean;
    m->mean += delta / (double)m->count;
    double delta2 = x - m->mean;
    m->m2 += delta * delta2;
    if (m->count == 1 || x > m->max_val)
        m->max_val = x;
}

static double metric_stddev(const Metric *m) {
    if (m->count < 2)
        return 0.0;
    double var = m->m2 / (double)m->count;
    return var > 0.0 ? sqrt(var) : 0.0;
}

static struct {
    BOOL has_sample;
    double sample_ms;
    double render_start_ms;
    BOOL has_present;
    double last_present_ms;
    BOOL has_window_start;
    unsigned window_frames;
    unsigned catchup_skipped;
    double window_start_ms;
    Metric gpu_wait;
    Metric present_call;
    Metric interval;
    Metric sample_to_present;
} stats;

static void stats_reset_window(double now_ms) {
    stats.window_frames = 0;
    stats.catchup_skipped = 0;
    stats.window_start_ms = now_ms;
    metric_reset(&stats.gpu_wait);
    metric_reset(&stats.present_call);
    metric_reset(&stats.interval);
    metric_reset(&stats.sample_to_present);
}

static void stats_invalidate(void) {
    stats.has_present = FALSE;
    stats.has_sample = FALSE;
    stats.has_window_start = FALSE;
    stats.window_frames = 0;
    stats.catchup_skipped = 0;
}

void present_note_sample(void) {
    if (!stats.has_sample) {
        stats.sample_ms = pacing_now_ms();
        stats.has_sample = TRUE;
    }
}

void present_clear_sample(void) {
    stats.has_sample = FALSE;
}

void present_begin_render(void) {
    if (!stats.has_sample)
        stats.render_start_ms = pacing_now_ms();
}

void present_end_render(void) {
    present_clear_sample();
    stats.render_start_ms = 0.0;
    gpu_cancel();
}

static void release_frame_queries(void) {
    replay_ui_lost();
    if (replay_frozen) {
        replay_frozen->lpVtbl->Release(replay_frozen);
        replay_frozen = NULL;
    }
    for (int i = 0; i < 2; ++i) {
        if (frame_done[i]) {
            frame_done[i]->lpVtbl->Release(frame_done[i]);
            frame_done[i] = NULL;
        }
        frame_issued[i] = FALSE;
    }
    if (frame_drawn)
        frame_drawn->lpVtbl->Release(frame_drawn);
    frame_drawn = NULL;
    frame_query = 0;
}

static void init_frame_queries(IDirect3DDevice9 *device) {
    release_frame_queries();
    display_device = device;
    cap_rest = 0;
    cap_probing = FALSE;
    if (!cfg_cap_latency) {
        if (cfg_trace)
            fprintf(stderr, "Podrace PC: display: frame latency cap off (PODRACE_PC_MAX_FRAME_LATENCY=0)\n");
        return;
    }
    // Keep Direct3DCreate9; some implementations also expose IDirect3DDevice9Ex.
    IDirect3DDevice9Ex *ex = NULL;
    if (SUCCEEDED(device->lpVtbl->QueryInterface(device, &kIID_IDirect3DDevice9Ex, (void **)&ex)) && ex) {
        HRESULT r = ex->lpVtbl->SetMaximumFrameLatency(ex, 1);
        if (cfg_trace)
            fprintf(stderr, "Podrace PC: display: SetMaximumFrameLatency(1) -> %#lx\n", (unsigned long)r);
        ex->lpVtbl->Release(ex);
    }
    HRESULT r = device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_EVENT, &frame_done[0]);
    if (SUCCEEDED(r))
        r = device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_EVENT, &frame_done[1]);
    if (SUCCEEDED(r))
        r = device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_EVENT, &frame_drawn);
    if (FAILED(r)) {
        if (cfg_trace)
            fprintf(stderr, "Podrace PC: display: event query unavailable (%#lx)\n", (unsigned long)r);
        release_frame_queries();
    } else if (cfg_trace) {
        fprintf(stderr, "Podrace PC: display: one-frame latency cap via D3D9 event queries\n");
    }
}

static void rest_cap(void) {
    release_frame_queries();
    frame_late = 0;
    cap_rest = CAP_REST_PRESENTS;
}

// After a rest: leave one query out, however many frames it takes, and look without waiting.
static BOOL frame_answered(void) {
    HRESULT result;
    if (!frame_issued[0]) {
        result = frame_done[0]->lpVtbl->Issue(frame_done[0], D3DISSUE_END);
        frame_issued[0] = SUCCEEDED(result);
    } else {
        result = frame_done[0]->lpVtbl->GetData(frame_done[0], NULL, 0, D3DGETDATA_FLUSH);
        if (result == S_OK) {
            frame_issued[0] = FALSE;
            cap_probing = FALSE;
            if (cfg_trace)
                fprintf(stderr, "Podrace PC: display: the GPU answers again, latency cap back on\n");
            return TRUE;
        }
    }
    if (FAILED(result))
        rest_cap();
    return FALSE;
}

// Issue an event query for the frame just presented and wait for the previous frame's
// query, so at most one frame is queued on the GPU while CPU and GPU still overlap.
static void wait_for_frame(BOOL measure) {
    if (cap_probing && !frame_answered())
        return;
    double start = pacing_now_ms();
    int current = frame_query;
    int prev = 1 - current;
    frame_query = prev;

    HRESULT result = frame_done[current]->lpVtbl->Issue(frame_done[current], D3DISSUE_END);
    BOOL waited = FALSE;
    if (SUCCEEDED(result)) {
        frame_issued[current] = TRUE;
        if (frame_issued[prev]) {
            waited = TRUE;
            DWORD flags = D3DGETDATA_FLUSH;
            int spins = 0;
            while ((result = frame_done[prev]->lpVtbl->GetData(frame_done[prev], NULL, 0, flags)) == S_FALSE) {
                flags = 0;
                double waited_ms = pacing_now_ms() - start;
                if (waited_ms >= FRAME_WAIT_MS)
                    break;
                if (++spins < 16)
                    YieldProcessor();
                else if (waited_ms >= 1.0)
                    Sleep(1);
                else
                    Sleep(0);
            }
            frame_issued[prev] = FALSE;
        }
    }
    if (measure && waited)
        metric_add(&stats.gpu_wait, pacing_now_ms() - start);
    if (result != S_FALSE && SUCCEEDED(result)) {
        frame_late = 0;
        return;
    }
    BOOL rest = FAILED(result) || ++frame_late >= FRAME_LATE_LIMIT;
    if (cfg_trace)
        fprintf(stderr, "Podrace PC: display: frame query %s (%#lx)%s\n",
                result == S_FALSE ? "timed out" : "failed", (unsigned long)result,
                rest ? ", resting the latency cap" : "");
    if (rest)
        rest_cap();
}

// Sends the frame to the GPU, waits for its moment and says when it was drawn. A frame that isn't
// drawn by then has missed it. One the GPU won't answer for goes out right away, at time 0.
static double hold_frame(double until, BOOL *missed, double *copy_end, PaceWake *wake) {
    if (!frame_drawn || FAILED(frame_drawn->lpVtbl->Issue(frame_drawn, D3DISSUE_END)))
        return 0.0;
    HRESULT result;
    double now;
    do {
        result = frame_drawn->lpVtbl->GetData(frame_drawn, NULL, 0, D3DGETDATA_FLUSH);
        now = pacing_now_ms();
        if (result == S_FALSE)
            Sleep(0);
    } while (result == S_FALSE && now < until);
    *copy_end = pacing_now_ms();
    *missed = result == S_FALSE;
    if (result != S_OK)
        return 0.0;
    *wake = pacing_sleep_until(until);
    return now;
}

static void watch_vblanks(IDirect3DDevice9 *device, HWND fallback_window, const D3DPRESENT_PARAMETERS *shown) {
    HMONITOR monitor = NULL;
    HWND target_window = shown->hDeviceWindow ? shown->hDeviceWindow : fallback_window;
    IDirect3D9 *d3d = NULL;
    D3DDEVICE_CREATION_PARAMETERS creation;
    memset(&creation, 0, sizeof(creation));
    if (SUCCEEDED(device->lpVtbl->GetCreationParameters(device, &creation)) &&
        SUCCEEDED(device->lpVtbl->GetDirect3D(device, &d3d)) && d3d) {
        monitor = d3d->lpVtbl->GetAdapterMonitor(d3d, creation.AdapterOrdinal);
        d3d->lpVtbl->Release(d3d);
        if (!target_window)
            target_window = creation.hFocusWindow;
    }
    if (!monitor && target_window)
        monitor = MonitorFromWindow(target_window, MONITOR_DEFAULTTOPRIMARY);
    BOOL windowed = shown->Windowed != FALSE;
    BOOL vsync = shown->PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE;
    // With Wine VSync off the step timer alone sets the cadence. A VRR display
    // follows our frames, so steering the timer by its vblanks would chase itself.
    qpc_release = !wine_runtime;
    UINT hz = shown->FullScreen_RefreshRateInHz;
    slow_mode = !windowed && hz && hz < 100;
    if (!wine_runtime || vsync || GetEnvironmentVariableW(L"PODRACE_PC_TEST_VBLANK_HZ", NULL, 0))
        vsync_watch(target_window, monitor, windowed, vsync, !using_dxvk);
    pacing_timer_release(qpc_release, hz, vrr == 0);
}

// Exclusive fullscreen on Windows only: a window has the desktop's rate, and Wine its own modes.
static void set_refresh(D3DPRESENT_PARAMETERS *display) {
    if (!cfg_pick_refresh || display->Windowed || !display->BackBufferWidth || !display->BackBufferHeight)
        return;
    MONITORINFOEXW info;
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    // Exclusive fullscreen always uses the first adapter, which is the primary monitor.
    if (!GetMonitorInfoW(MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY), (LPMONITORINFO)&info))
        return;
    unsigned rates[64];
    size_t count = 0;
    DEVMODEW mode;
    memset(&mode, 0, sizeof(mode));
    mode.dmSize = sizeof(mode);
    for (DWORD i = 0; EnumDisplaySettingsW(info.szDevice, i, &mode); ++i) {
        if (mode.dmPelsWidth != display->BackBufferWidth || mode.dmPelsHeight != display->BackBufferHeight ||
            mode.dmBitsPerPel != 32 || (mode.dmDisplayFlags & DM_INTERLACED))
            continue;
        size_t j = 0;
        while (j < count && rates[j] != mode.dmDisplayFrequency)
            ++j;
        if (j == count && count < ARRAYSIZE(rates))
            rates[count++] = mode.dmDisplayFrequency;
    }
    UINT rate = pick_refresh(rates, count, cfg_refresh);
    if (vrr != 0 && !cfg_refresh && !pacing_observed_fixed())
        rate = pick_variable(rates, count, vrr);
    if (rate && !refresh_fits_steps(rate) && (vrr == 0 || pacing_observed_fixed()))
        fprintf(stderr, "Podrace PC: fixed %u Hz: uneven frame holds (%s)\n",
                rate, cfg_refresh ? "player selection" : "least hold-time variance at desktop resolution");
    if (rate && rate != display->FullScreen_RefreshRateInHz) {
        fprintf(stderr, "Podrace PC: display: %ux%u at %u Hz (the game asked for %u)\n", display->BackBufferWidth,
                display->BackBufferHeight, rate, display->FullScreen_RefreshRateInHz);
        display->FullScreen_RefreshRateInHz = rate;
    }
}

static void configure(D3DPRESENT_PARAMETERS *display) {
    if (cfg_width && cfg_height) {
        display->BackBufferWidth = cfg_width;
        display->BackBufferHeight = cfg_height;
        display->FullScreen_RefreshRateInHz = 0;
    }
    if (display->BackBufferWidth && display->BackBufferHeight)
        picture_size(&display->BackBufferWidth, &display->BackBufferHeight);
    // Keep the same interval if Wine has to fall back to a borderless window.
    BOOL sync = cfg_fullscreen_vsync && !cfg_use_window && (cfg_borderless || !display->Windowed);
    display->PresentationInterval = sync ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
    if (!cfg_use_window && !cfg_borderless)
        return;
    display->Windowed = TRUE;
    display->FullScreen_RefreshRateInHz = 0;
    display->BackBufferFormat = D3DFMT_UNKNOWN;
    // The game's window class paints itself white, which shows until the first frame does.
    SetClassLongPtrW(display_window, GCLP_HBRBACKGROUND, (LONG_PTR)GetStockObject(BLACK_BRUSH));
    // Wine may leave an exclusive mode at the top left of a larger desktop.
    // Keep the requested render size and let D3D scale it to the monitor.
    if (cfg_borderless) {
        RECT r = monitor_rect();
        SetWindowLongW(display_window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(display_window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        RedrawWindow(display_window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
        return;
    }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT bounds = {0, 0, (LONG)display->BackBufferWidth, (LONG)display->BackBufferHeight};
    AdjustWindowRect(&bounds, style, FALSE);
    SetWindowLongW(display_window, GWL_STYLE, style | WS_VISIBLE);
    SetWindowPos(display_window, HWND_NOTOPMOST, 80, 80, bounds.right - bounds.left,
                 bounds.bottom - bounds.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

static BOOL wine_exclusive(void) {
    return wine_runtime && !cfg_use_window && !cfg_borderless;
}

static void use_borderless(D3DPRESENT_PARAMETERS *display, HRESULT result) {
    fprintf(stderr, "Podrace PC: display: exclusive fullscreen refused (%#lx), trying borderless\n",
            (unsigned long)result);
    cfg_borderless = cfg_fit_window = TRUE;
    configure(display);
}

// Out of fullscreen the game stops until it's back. That time is no gameplay frame.
static LRESULT CALLBACK watch_focus(int code, WPARAM sent, LPARAM data) {
    const CWPSTRUCT *msg = (const CWPSTRUCT *)data;
    if (code == HC_ACTION && msg->message == WM_ACTIVATE && msg->hwnd == display_window)
        stats_record_focus(LOWORD(msg->wParam) != WA_INACTIVE);
    return CallNextHookEx(NULL, code, sent, data);
}

static void hook_focus(void) {
    static HHOOK hook;
    if (!hook)
        hook = SetWindowsHookExW(WH_CALLWNDPROC, watch_focus, NULL, GetCurrentThreadId());
}

static void log_display(IDirect3DDevice9 *device, const D3DPRESENT_PARAMETERS *shown, const char *what) {
    if (!cfg_trace)
        return;
    fprintf(stderr, "Podrace PC: display: %s %s %ux%u at %u Hz, %u back buffers, interval %#x\n", what,
            shown->Windowed ? "windowed" : "fullscreen", shown->BackBufferWidth, shown->BackBufferHeight,
            shown->FullScreen_RefreshRateInHz, shown->BackBufferCount, shown->PresentationInterval);
    IDirect3DSurface9 *buffer = NULL;
    if (SUCCEEDED(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &buffer)) && buffer) {
        D3DSURFACE_DESC desc;
        if (SUCCEEDED(buffer->lpVtbl->GetDesc(buffer, &desc)))
            fprintf(stderr, "Podrace PC: back buffer %ux%u\n", desc.Width, desc.Height);
        buffer->lpVtbl->Release(buffer);
    }
    fflush(stderr);
}

static BOOL stock_mode;

static void log_startup(IDirect3D9 *api, UINT adapter, IDirect3DDevice9 *device,
                        const D3DPRESENT_PARAMETERS *shown) {
    // CreateDevice has returned, so the display driver's own threads are started and stay free.
    static BOOL placed;
    if (!placed) {
        placed = TRUE;
        game_affinity();
    }
    char gpu[512] = {0};
    D3DADAPTER_IDENTIFIER9 ident;
    memset(&ident, 0, sizeof(ident));
    if (SUCCEEDED(api->lpVtbl->GetAdapterIdentifier(api, adapter, 0, &ident))) {
        memcpy(gpu, ident.Description, sizeof(gpu) - 1);
        gpu[sizeof(gpu) - 1] = '\0';
    }
    UINT width = shown->BackBufferWidth;
    UINT height = shown->BackBufferHeight;
    if (!width || !height) {
        IDirect3DSurface9 *buffer = NULL;
        if (SUCCEEDED(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO,
                                                    &buffer)) &&
            buffer) {
            D3DSURFACE_DESC desc;
            if (SUCCEEDED(buffer->lpVtbl->GetDesc(buffer, &desc))) {
                width = desc.Width;
                height = desc.Height;
            }
            buffer->lpVtbl->Release(buffer);
        }
    }
    HMONITOR mon = api->lpVtbl->GetAdapterMonitor(api, adapter);
    if (!mon && display_window)
        mon = MonitorFromWindow(display_window, MONITOR_DEFAULTTOPRIMARY);
    UINT refresh_hz = shown->FullScreen_RefreshRateInHz;
    if (!refresh_hz) {
        D3DDISPLAYMODE mode;
        memset(&mode, 0, sizeof(mode));
        if (SUCCEEDED(api->lpVtbl->GetAdapterDisplayMode(api, adapter, &mode)))
            refresh_hz = mode.RefreshRate;
    }
    if (!refresh_hz && mon) {
        MONITORINFOEXW info;
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(mon, (LPMONITORINFO)&info)) {
            DEVMODEW dm;
            memset(&dm, 0, sizeof(dm));
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &dm))
                refresh_hz = dm.dmDisplayFrequency;
        }
    }
    const char *mode_name =
        cfg_borderless ? "borderless" : (shown->Windowed ? "windowed" : "exclusive");
    fprintf(stderr, "Podrace PC: display renderer=%s buffers=%u interval=%#x\n",
            using_dxvk ? "DXVK" : "system", shown->BackBufferCount, shown->PresentationInterval);
    if (!stock_mode) {
        DWORD process_class = GetPriorityClass(GetCurrentProcess());
        DWORD process_error = process_class ? 0 : GetLastError();
        int thread_priority = GetThreadPriority(GetCurrentThread());
        DWORD thread_error = thread_priority == THREAD_PRIORITY_ERROR_RETURN ? GetLastError() : 0;
        fprintf(stderr,
                "Podrace PC: scheduling: process_class=0x%lx(error=%lu) main_priority=%d(error=%lu)"
                " mmcss_request=none dpi=%s\n",
                process_class, process_error, thread_priority, thread_error,
                dpi_aware ? "system-aware" : "request refused");
        last_report = pacing_now_ms();
        InterlockedExchange(&report_active, 1);
        const char *pacing = shown->PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE
                                 ? "immediate" : "vblank steering";
        if (qpc_release)
            pacing = vrr == 0 ? "QPC fixed refresh" : "QPC release";
        fprintf(stderr, "Podrace PC: mode=%uHz measured=%.3fHz (0 unavailable) VRR=%s (%s) pacing=%s interval=%#x\n",
                refresh_hz, pacing_measured_hz(), vrr < 0 ? "unknown" : vrr ? "yes" : "no",
                vrr_source, pacing, shown->PresentationInterval);
    }
    fflush(stderr);
    stats_log_startup(gpu, width, height, refresh_hz, mode_name,
                      !stock_mode && pacing_vblank_enabled(mon, refresh_hz));
}

static void report_latency(double now_ms) {
    double elapsed_s = (now_ms - stats.window_start_ms) / 1000.0;
    double fps = elapsed_s > 0.0 ? (double)stats.window_frames / elapsed_s : 0.0;
    fprintf(stderr,
            "Podrace PC: latency summary (%.2f fps): GPU wait %.3f ms mean (max %.3f, %u), "
            "Present %.3f ms mean (max %.3f), present-to-present %.3f ms mean (max %.3f, jitter %.3f), "
            "sample-to-present %.3f ms mean (max %.3f, %u), catch-up %u\n",
            fps, stats.gpu_wait.mean, stats.gpu_wait.max_val, stats.gpu_wait.count,
            stats.present_call.mean, stats.present_call.max_val, stats.interval.mean,
            stats.interval.max_val, metric_stddev(&stats.interval), stats.sample_to_present.mean,
            stats.sample_to_present.max_val, stats.sample_to_present.count, stats.catchup_skipped);
    vsync_report();
    fflush(stderr);
    stats_reset_window(now_ms);
}

static HRESULT WINAPI hooked_present(IDirect3DDevice9 *device, const RECT *source, const RECT *dest,
                                     HWND target, const RGNDATA *dirty) {
    double present_start = pacing_now_ms();
    RECT client;
    // Without a surface of its own, the picture can only be placed by the Present.
    if (cfg_borderless && !picture && !dest && !source && !target && GetClientRect(display_window, &client) &&
        client.right > 0 && client.bottom > 0) {
        client = picture_on(client.right, client.bottom);
        dest = &client;
    }

    BOOL is_main = (device == display_device && GetCurrentThreadId() == main_thread_id);
    // Keep drawing and running the input latch on every step. Show an occasional
    // live picture so the runner can still detect a freeze during an unpaced test.
    if (is_main && fast_pair && !link_replaying()) {
        static double next_picture;
        if (present_start < next_picture)
            return S_OK;
        next_picture = present_start + 500.0;
    }
    // Rollback and catch-up skip presenting intermediate pictures. On a fast display catch-up
    // shows them, as they fit between its refreshes. The newest
    // frame is shown at once, even if it still predicts the partner's pad.
    // Everything around Present in 0x51f160 (render target restore, frame counter,
    // and 0x4f9d50 input latch reset) still runs identically.
    if (is_main && (link_replaying() || ((!qpc_release || slow_mode) && pacing_catching_up()))) {
        if (link_replaying())
            return S_OK;
        stats.has_sample = FALSE;
        ++stats.catchup_skipped;
        InterlockedIncrement(&skipped_frames);
        stats_record_catchup(present_start);
        if (!stats.has_window_start) {
            stats.has_window_start = TRUE;
            stats_reset_window(present_start);
        } else if (cfg_trace && ++stats.window_frames == 120) {
            report_latency(present_start);
        }
        return S_OK;
    }
    // Before the wait for the right moment, so the GPU has less left to do after it.
    // Loading screens and movies can present from other threads.
    if (is_main && !vsync_before_present(present_start)) {
        InterlockedIncrement(&skipped_frames);
        stats_record_drop(present_start);
        return S_OK;
    }

    BOOL drew = device != display_device || output_show(device);
    IDirect3DSurface9 *shown = NULL;
    if (is_main && cfg_shots && SUCCEEDED(stock_back_buffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &shown))) {
        shot_take(device, shown, replay_playing() ? replay_current() : link_current());
        shown->lpVtbl->Release(shown);
    }
    if (is_main && replay_playing() && drew) {
        IDirect3DSurface9 *real = real_back_buffer(device);
        if (real) {
            D3DSURFACE_DESC desc;
            if (SUCCEEDED(real->lpVtbl->GetDesc(real, &desc))) {
                // In plain windowed mode without `picture`, keep a clean copy of the frame before
                // drawing the overlay so pause redraws never double-blend.
                if (!picture) {
                    if (!replay_frozen)
                        device->lpVtbl->CreateRenderTarget(device, desc.Width, desc.Height, desc.Format,
                                                           D3DMULTISAMPLE_NONE, 0, FALSE, &replay_frozen, NULL);
                    if (replay_frozen)
                        stock.StretchRect(device, real, NULL, replay_frozen, NULL, D3DTEXF_NONE);
                }
                IDirect3DSurface9 *prev_rt = NULL;
                stock.GetRenderTarget(device, 0, &prev_rt);
                if (prev_rt != real)
                    stock.SetRenderTarget(device, 0, real);
                replay_ui_draw(device, desc.Width, desc.Height);
                if (prev_rt) {
                    if (prev_rt != real)
                        stock.SetRenderTarget(device, 0, prev_rt);
                    prev_rt->lpVtbl->Release(prev_rt);
                }
                clear_known();
            }
            real->lpVtbl->Release(real);
        }
    }
    if (!is_main && device == display_device)
        crash_other_picture();
    GpuFrame *gpu_frame = is_main ? gpu_end() : NULL;
    BOOL gpu_ready = FALSE;
    double copy_end;
    if (is_main && qpc_release) {
        // Direct3D otherwise keeps the frame's commands until the Present.
        if (frame_drawn && SUCCEEDED(frame_drawn->lpVtbl->Issue(frame_drawn, D3DISSUE_END)))
            gpu_ready = frame_drawn->lpVtbl->GetData(frame_drawn, NULL, 0, D3DGETDATA_FLUSH) == S_OK;
        copy_end = pacing_now_ms();
        if (!pacing_ready(copy_end))
            InterlockedIncrement(&late_frames);
    } else {
        copy_end = pacing_now_ms();
    }
    double hold = is_main ? vsync_hold_until() : 0.0;
    PaceWake hold_wake = {0};
    BOOL missed = FALSE;
    double drawn = 0.0;
    if (hold > 0.0) {
        if (pacing_now_ms() < hold)
            InterlockedIncrement(&held_frames);
        if (qpc_release) {
            hold_wake = pacing_sleep_until(hold);
        } else {
            drawn = hold_frame(hold, &missed, &copy_end, &hold_wake);
            if (missed || drawn > hold)
                InterlockedIncrement(&late_frames);
        }
    }
    StatsGpuRelease gpu_release = gpu_frame ? gpu_probe_release(gpu_frame, hold, copy_end, gpu_ready) : GPU_NO_TARGET;
    double call_start = pacing_now_ms();
    showing = TRUE;
    HRESULT result = present_device(device, source, dest, target, dirty);
    showing = 0;
    double presented = pacing_now_ms();
    if (device != display_device)
        return result;
    if (FAILED(result)) {
        if (is_main)
            stats_record_drop(present_start);
        // Another thread's failure leaves them to the main one, which may be asking them.
        if (is_main) {
            if (frame_done[0])
                cap_rest = CAP_REST_PRESENTS;
            release_frame_queries();
            stats_invalidate();
        }
        return result;
    }
    if (is_main && !drew) {
        stats_record_drop(present_start);
        stats_invalidate();
        return result;
    }

    BOOL count_frame = FALSE;
    if (is_main) {
        if (!stats.has_window_start) {
            stats.has_window_start = TRUE;
            stats_reset_window(presented);
        } else {
            count_frame = TRUE;
        }
        metric_add(&stats.present_call, presented - call_start);
        BOOL has_interval = stats.has_present;
        double interval_ms = has_interval ? presented - stats.last_present_ms : 0.0;
        if (has_interval)
            metric_add(&stats.interval, interval_ms);
        double game_start = stats.has_sample ? stats.sample_ms : stats.render_start_ms;
        if (game_start <= 0.0)
            game_start = present_start;
        if (has_interval)
            game_start = fmax(game_start, stats.last_present_ms);
        game_start = fmin(game_start, present_start);
        PaceWake step_wake = pacing_step_wake();
        StatsPicture picture = {
            .between_ms = has_interval ? game_start - stats.last_present_ms : 0.0,
            .game_ms = present_start - game_start,
            .copy_ms = copy_end - present_start,
            .hold_ms = call_start - copy_end,
            .present_ms = presented - call_start,
            .step_wait_late_ms = step_wake.wait_late_ms,
            .step_late_ms = step_wake.deadline_late_ms,
            .hold_wait_late_ms = hold_wake.wait_late_ms,
            .hold_late_ms = hold_wake.deadline_late_ms,
        };
        stats.last_present_ms = presented;
        stats.has_present = TRUE;
        if (link_current()) {
            stats.sample_ms = link_sample_ms(link_current());
            stats.has_sample = stats.sample_ms > 0;
        }
        BOOL has_sample = stats.has_sample;
        double sample_to_present = has_sample ? presented - stats.sample_ms : 0.0;
        if (has_sample) {
            metric_add(&stats.sample_to_present, sample_to_present);
            stats.has_sample = FALSE;
        }
        gpu_collect();
        BOOL gameplay = stats_record_present(presented, interval_ms, has_interval, sample_to_present, has_sample,
                                            &picture, gpu_frame ? &gpu_release : NULL);
        if (gameplay && gpu_frame && gpu.available)
            gpu_commit(gpu_frame, hold);
    }

    if (is_main && cap_rest && !--cap_rest) {
        init_frame_queries(device);
        cap_probing = TRUE;
    }
    if (is_main && frame_done[0] && (!qpc_release || slow_mode))
        wait_for_frame(is_main);

    if (is_main) {
        pacing_observe_release(call_start);
        vsync_after_present(presented, drawn > 0.0 ? drawn : pacing_now_ms(), missed);
        if (presented - last_report >= 60000.0) {
            last_report = presented;
            present_report();
        }
        if (cfg_trace && count_frame && ++stats.window_frames == 120)
            report_latency(presented);
    }
    return result;
}

static HRESULT(WINAPI *device_level)(IDirect3DDevice9 *);
static HRESULT(WINAPI *reset_original)(IDirect3DDevice9 *, D3DPRESENT_PARAMETERS *);
static BOOL recovering;

// Testing only: PODRACE_PC_TEST_LOSE=every loses the device every that many linked frames, as
// Windows does while the game is out of fullscreen. Each time it is lost twice more while the
// game recovers: before the Reset and during it.
static unsigned test_lose;
static BOOL test_fail_reset;

static HRESULT get_level(IDirect3DDevice9 *device) {
    static unsigned last, left;
    static BOOL lost_again;
    if (!test_lose)
        return device_level(device);
    if (left)
        return --left ? D3DERR_DEVICELOST : D3DERR_DEVICENOTRESET;
    unsigned turn = link_current() / test_lose;
    if (recovering && !lost_again) {
        lost_again = test_fail_reset = TRUE;
        left = 6;
        return D3DERR_DEVICELOST;
    }
    if (!recovering && turn != last && !link_replaying()) {
        last = turn;
        lost_again = FALSE;
        left = 6;
        return D3DERR_DEVICELOST;
    }
    return device_level(device);
}

// Returns once the device can be reset. The window needs its messages to get the focus back.
static HRESULT wait_for_device(IDirect3DDevice9 *device) {
    HRESULT level;
    while ((level = get_level(device)) == D3DERR_DEVICELOST) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                replay_close(); // Only the game's own ExitProcess is hooked.
                ExitProcess((UINT)msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    }
    return level;
}

// The game's recovery frees its surfaces before the Reset and draws without them if the
// device is lost again by then, which crashes. So it waits there instead.
static HRESULT WINAPI hooked_level(IDirect3DDevice9 *device) {
    return recovering ? wait_for_device(device) : get_level(device);
}

static HRESULT WINAPI reset_device(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *display) {
    for (;;) {
        D3DPRESENT_PARAMETERS attempt = *display;
        HRESULT result = test_fail_reset ? D3DERR_DEVICELOST : reset_original(device, &attempt);
        test_fail_reset = FALSE;
        if (!recovering || (result != D3DERR_DEVICELOST && result != D3DERR_DEVICENOTRESET)) {
            *display = attempt;
            return result;
        }
        fputs("Podrace PC: display lost again during its reset, retrying\n", stderr);
        Sleep(20);
        wait_for_device(device);
    }
}

void present_recovering(BOOL now) { recovering = now; }

// Takes back a refresh rate the driver lists but won't set.
static BOOL refused_refresh(HRESULT result, D3DPRESENT_PARAMETERS *display, UINT original) {
    if ((result != D3DERR_INVALIDCALL && result != D3DERR_NOTAVAILABLE) || !cfg_pick_refresh || display->Windowed || display->FullScreen_RefreshRateInHz == original)
        return FALSE;
    fprintf(stderr, "Podrace PC: display: %u Hz refused, using the game's choice\n",
            display->FullScreen_RefreshRateInHz);
    cfg_pick_refresh = FALSE;
    display->FullScreen_RefreshRateInHz = original;
    return TRUE;
}

// What the game reads back. With its own picture that's what it asked for.
static void tell_game(D3DPRESENT_PARAMETERS *game, const D3DPRESENT_PARAMETERS *real, BOOL output) {
    if (!output) {
        *game = *real;
        return;
    }
    game->FullScreen_RefreshRateInHz = real->FullScreen_RefreshRateInHz;
    // A window asks for the desktop's format as "unknown". The game makes its own textures with it.
    game->BackBufferFormat = real->BackBufferFormat;
}

static HRESULT reset_to(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *real) {
    UINT refresh = real->FullScreen_RefreshRateInHz;
    set_refresh(real);
    UINT buffers = real->BackBufferCount;
    if (cfg_cap_latency && buffers > 1)
        real->BackBufferCount = 1;
    HRESULT result = reset_device(device, real);
    if (refused_refresh(result, real, refresh))
        result = reset_device(device, real);
    if (FAILED(result) && cfg_cap_latency && buffers > 1 && real->BackBufferCount == 1) {
        real->BackBufferCount = buffers;
        result = reset_device(device, real);
    }
    return result;
}

static BOOL lost(HRESULT result) { return result == D3DERR_DEVICELOST || result == D3DERR_DEVICENOTRESET; }

// Resets with the picture on the desktop's mode, or in a mode of its own size if that fails.
static HRESULT reset_game(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *display) {
    // Direct3D may clear some of what it's given.
    D3DPRESENT_PARAMETERS real, wanted;
    BOOL output = output_mode(display, &wanted);
    real = wanted;
    HRESULT result = reset_to(device, &real);
    while (SUCCEEDED(result) && output) {
        result = output_open(device, display);
        // Lost again right after its reset. See wait_for_device.
        if (!recovering || !lost(result))
            break;
        wait_for_device(device);
        real = wanted;
        result = reset_to(device, &real);
    }
    if (FAILED(result) && wine_exclusive() && !lost(result)) {
        use_borderless(display, result);
        return reset_game(device, display);
    }
    if (FAILED(result) && output && !lost(result)) {
        fprintf(stderr, "Podrace PC: display: no picture on the desktop's mode (%#lx)\n", (unsigned long)result);
        cfg_output = output = FALSE;
        real = *display;
        result = reset_to(device, &real);
    }
    if (SUCCEEDED(result))
        tell_game(display, &real, output);
    return result;
}

static HRESULT WINAPI hooked_reset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *display) {
    if (device != display_device)
        return reset_original(device, display);
    release_frame_queries();
    gpu_close();
    filter_forget();
    stats_invalidate();
    output_close(device);
    configure(display);
    HRESULT result = reset_game(device, display);
    if (SUCCEEDED(result)) {
        log_display(device, display, "Reset");
        init_frame_queries(device);
        if (cfg_gpu_timing)
            gpu_open(device);
        watch_vblanks(device, display_window, display);
    }
    pin_fpu();
    return result;
}

typedef HRESULT(WINAPI *CreateDevice)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *,
                                      IDirect3DDevice9 **);

static HRESULT create_with(CreateDevice create, IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, HWND focus,
                           DWORD flags, D3DPRESENT_PARAMETERS *display, IDirect3DDevice9 **out) {
    UINT orig_buffers = display->BackBufferCount;
    if (cfg_cap_latency && orig_buffers > 1)
        display->BackBufferCount = 1;
    HRESULT result = create(api, adapter, type, focus, flags, display, out);
    if (FAILED(result) && cfg_cap_latency && orig_buffers > 1 && display->BackBufferCount == 1) {
        display->BackBufferCount = orig_buffers;
        result = create(api, adapter, type, focus, flags, display, out);
    }
    return result;
}

// A GPU DXVK accepts can still fail to make a device. The game must start anyway.
static HRESULT create_any(IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                          D3DPRESENT_PARAMETERS *display, IDirect3DDevice9 **out) {
    static IDirect3D9 *native; // after DXVK failed once, for good
    if (native)
        return create_with(native->lpVtbl->CreateDevice, native, adapter, type, focus, flags, display, out);
    D3DPRESENT_PARAMETERS wanted = *display;
    // DXVK minimizes on focus loss. On XWayland that can leave the restored picture
    // in a tiny corner even after a successful fullscreen Reset. Let the desktop
    // switch windows while keeping the game's fullscreen surface intact.
    if (using_dxvk && wine_exclusive())
        flags |= D3DCREATE_NOWINDOWCHANGES;
    HRESULT result = create_with(create_device, api, adapter, type, focus, flags, display, out);
    // Try the same renderer in a window before switching to Wine's Direct3D.
    if (wine_exclusive())
        return result;
    IDirect3D9 *fallback = FAILED(result) && using_dxvk ? factory(D3D_SDK_VERSION) : NULL;
    if (fallback) {
        fprintf(stderr, "Podrace PC: DXVK failed to start (0x%08lx), using system Direct3D\n", result);
        *display = wanted;
        result = create_with(fallback->lpVtbl->CreateDevice, fallback, adapter, type, focus, flags, display, out);
        if (SUCCEEDED(result)) {
            native = fallback;
            using_dxvk = FALSE;
        } else {
            fallback->lpVtbl->Release(fallback);
        }
    }
    return result;
}

// At the rate that suits the game, if the display takes it.
static HRESULT create_shown(IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                            D3DPRESENT_PARAMETERS *real, IDirect3DDevice9 **out) {
    *out = NULL;
    UINT refresh = real->FullScreen_RefreshRateInHz;
    set_refresh(real);
    HRESULT result = create_any(api, adapter, type, focus, flags, real, out);
    if (refused_refresh(result, real, refresh))
        result = create_any(api, adapter, type, focus, flags, real, out);
    return result;
}

static HRESULT WINAPI hooked_create(IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, HWND focus,
                                    DWORD flags, D3DPRESENT_PARAMETERS *display, IDirect3DDevice9 **out) {
    main_thread_id = GetCurrentThreadId();
    vrr = display_vrr(api->lpVtbl->GetAdapterMonitor(api, adapter));
    if (!wine_runtime)
        flags |= D3DCREATE_MULTITHREADED;
    // Queries keep their device alive, and fullscreen allows only one.
    release_frame_queries();
    gpu_close();
    filter_forget();
    display_window = display->hDeviceWindow ? display->hDeviceWindow : focus;
    output_close(NULL);
    D3DPRESENT_PARAMETERS original = *display, real;
    configure(display);
    BOOL output = output_mode(display, &real);
    HRESULT result = create_shown(api, adapter, type, focus, flags, &real, out);
    if (FAILED(result) && wine_exclusive()) {
        use_borderless(display, result);
        output = output_mode(display, &real);
        result = create_shown(api, adapter, type, focus, flags, &real, out);
    }
    if (FAILED(result) && output) {
        fprintf(stderr, "Podrace PC: display: the desktop's mode failed (%#lx)\n", (unsigned long)result);
        cfg_output = output = FALSE;
        real = *display;
        result = create_shown(api, adapter, type, focus, flags, &real, out);
    }
    if (FAILED(result) && cfg_width && !cfg_use_window) {
        fprintf(stderr, "Podrace PC: fullscreen %ux%u failed, trying game default\n", cfg_width, cfg_height);
        cfg_width = cfg_height = 0;
        cfg_borderless = cfg_fit_window = FALSE;
        *display = original;
        configure(display);
        real = *display;
        result = create_shown(api, adapter, type, focus, flags, &real, out);
    }
    if (SUCCEEDED(result) && *out) {
        replace((void **)&(*out)->lpVtbl->Present, hooked_present, (void **)&present_device);
        filter_install(*out);
        replace((void **)&(*out)->lpVtbl->Reset, hooked_reset, (void **)&reset_original);
        replace((void **)&(*out)->lpVtbl->TestCooperativeLevel, hooked_level, (void **)&device_level);
        replace((void **)&(*out)->lpVtbl->GetBackBuffer, hooked_back_buffer, (void **)&stock_back_buffer);
        HRESULT opened = output ? output_open(*out, display) : D3D_OK;
        if (SUCCEEDED(opened)) {
            tell_game(display, &real, output);
        } else {
            fprintf(stderr, "Podrace PC: display: no picture on the desktop's mode (%#lx)\n", (unsigned long)opened);
            cfg_output = FALSE;
            real = *display;
            if (SUCCEEDED(result = reset_to(*out, &real)))
                tell_game(display, &real, FALSE);
        }
    }
    if (FAILED(result) && *out) {
        (*out)->lpVtbl->Release(*out);
        *out = NULL;
    }
    if (SUCCEEDED(result) && *out) {
        log_display(*out, display, "CreateDevice");
        init_frame_queries(*out);
        if (cfg_gpu_timing)
            gpu_open(*out);
        vrr = display_vrr(api->lpVtbl->GetAdapterMonitor(api, adapter));
        watch_vblanks(*out, display_window, &real);
        hook_focus();
        if (replay_playing())
            replay_ui_attach(display_window);
        log_startup(api, adapter, *out, &real);
    }
    pin_fpu();
    return result;
}

void present_replay_redraw(void) {
    if (!replay_playing() || !display_device || GetCurrentThreadId() != main_thread_id)
        return;
    IDirect3DSurface9 *real = real_back_buffer(display_device);
    if (!real)
        return;
    D3DSURFACE_DESC desc;
    if (SUCCEEDED(real->lpVtbl->GetDesc(real, &desc))) {
        if (picture)
            output_show(display_device);
        else if (replay_frozen)
            stock.StretchRect(display_device, replay_frozen, NULL, real, NULL, D3DTEXF_NONE);
        IDirect3DSurface9 *prev_rt = NULL;
        stock.GetRenderTarget(display_device, 0, &prev_rt);
        if (prev_rt != real)
            stock.SetRenderTarget(display_device, 0, real);
        replay_ui_draw(display_device, desc.Width, desc.Height);
        if (prev_rt) {
            if (prev_rt != real)
                stock.SetRenderTarget(display_device, 0, prev_rt);
            prev_rt->lpVtbl->Release(prev_rt);
        }
        clear_known();
        showing = TRUE;
        present_device(display_device, NULL, NULL, NULL, NULL);
        showing = FALSE;
    }
    real->lpVtbl->Release(real);
}

// DXVK draws Direct3D 9 through Vulkan (stock.h says when). It ships beside this DLL under its own name and loads by
// full path, so the game folder stays untouched and the system's d3d9.dll is still there to fall
// back on: when the runner's DXVK check fails, which sets PODRACE_PC_DXVK=0, or there's no file.
static IDirect3D9 *open_dxvk(UINT version) {
    if (!on_wine() || !dxvk_wanted())
        return NULL;
    HMODULE self;
    WCHAR path[MAX_PATH];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)open_dxvk, &self))
        return NULL;
    DWORD length = GetModuleFileNameW(self, path, MAX_PATH);
    WCHAR *name = length && length < MAX_PATH ? wcsrchr(path, L'\\') : NULL;
    if (!name || name + 1 + wcslen(DXVK_DLL) >= path + MAX_PATH)
        return NULL;
    wcscpy(name + 1, DXVK_DLL);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        return NULL;
    // By default it writes its log into the game folder.
    if (!GetEnvironmentVariableA("DXVK_LOG_PATH", NULL, 0))
        SetEnvironmentVariableA("DXVK_LOG_PATH", "none");
    if (!GetEnvironmentVariableA("DXVK_LOG_LEVEL", NULL, 0))
        SetEnvironmentVariableA("DXVK_LOG_LEVEL", "warn");
    // DXVK reads the environment after dxvk.conf, last setting wins. Keep unrelated
    // options. tearFree=True rules out immediate presentation even with interval 0.
    const WCHAR *sync = cfg_fullscreen_vsync && !cfg_use_window
                            ? L"d3d9.presentInterval=1;dxvk.tearFree=Auto"
                            : L"d3d9.presentInterval=0;dxvk.tearFree=False";
    const WCHAR *cap = cfg_cap_latency ? L"d3d9.maxFrameLatency=1;" : L"";
    DWORD size = GetEnvironmentVariableW(L"DXVK_CONFIG", NULL, 0);
    WCHAR *config = calloc(size + wcslen(sync) + wcslen(cap) + 1, sizeof(WCHAR));
    if (config) {
        if (size && GetEnvironmentVariableW(L"DXVK_CONFIG", config, size))
            wcscat(config, L";");
        wcscat(config, cap);
        wcscat(config, sync);
        SetEnvironmentVariableW(L"DXVK_CONFIG", config);
        free(config);
    }
    HMODULE dxvk = LoadLibraryW(path);
    IDirect3D9 *(WINAPI *create)(UINT) = dxvk ? (void *)GetProcAddress(dxvk, "Direct3DCreate9") : NULL;
    IDirect3D9 *api = create ? create(version) : NULL;
    if (api && api->lpVtbl->GetAdapterCount(api))
        return api;
    fprintf(stderr, "Podrace PC: DXVK can't run here (%s %lu)\n", dxvk ? "no usable Vulkan GPU," : "load error",
            GetLastError());
    if (api)
        api->lpVtbl->Release(api);
    return NULL;
}

// Stock observation never configures the device, caps the queue or pins the FPU.
static HRESULT WINAPI stock_present(IDirect3DDevice9 *device, const RECT *source, const RECT *dest,
                                    HWND target, const RGNDATA *dirty) {
    HRESULT result = present_device(device, source, dest, target, dirty);
    if (device != display_device || GetCurrentThreadId() != main_thread_id)
        return result;
    double now = pacing_now_ms();
    if (SUCCEEDED(result)) {
        stats_record_present(now, now - stats.last_present_ms, stats.has_present,
                             now - stats.sample_ms, stats.has_sample, NULL, NULL);
        stats.last_present_ms = now;
    } else {
        stats_record_drop(now);
    }
    stats.has_present = SUCCEEDED(result);
    present_clear_sample();
    return result;
}

static HRESULT WINAPI stock_reset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *display) {
    if (device == display_device)
        stats_invalidate();
    return reset_original(device, display);
}

static HRESULT WINAPI stock_create(IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, HWND focus,
                                   DWORD flags, D3DPRESENT_PARAMETERS *display, IDirect3DDevice9 **out) {
    HRESULT result = create_device(api, adapter, type, focus, flags, display, out);
    if (SUCCEEDED(result) && *out) {
        stats_invalidate();
        display_window = display->hDeviceWindow ? display->hDeviceWindow : focus;
        display_device = *out;
        main_thread_id = GetCurrentThreadId();
        hook_focus();
        if (!replace((void **)&(*out)->lpVtbl->Present, stock_present, (void **)&present_device) ||
            !replace((void **)&(*out)->lpVtbl->Reset, stock_reset, (void **)&reset_original))
            fprintf(stderr, "Podrace PC: stock timing unavailable on this device\n");
        log_startup(api, adapter, *out, display);
    }
    return result;
}

// The game stops with "failed to find suitable refresh rate" when the display has no mode of the
// saved resolution below 95 Hz. Only its own fullscreen needs one.
void *__attribute__((thiscall)) present_find_mode(void *device, UINT width, UINT height) {
    if (!cfg_output && !cfg_borderless && !cfg_use_window)
        return ((void *(__attribute__((thiscall)) *)(void *, UINT, UINT))0x539f30)(device, width, height);
    // Already the size configure picks, for the paths that make textures without a Reset.
    if (cfg_width && cfg_height) {
        width = cfg_width;
        height = cfg_height;
    }
    picture_size(&width, &height);
    static D3DDISPLAYMODE mode;
    mode = (D3DDISPLAYMODE){width, height, 60, D3DFMT_X8R8G8B8};
    return &mode;
}

BOOL present_hook_stock(void) {
    stock_mode = TRUE;
    return present_hook_display(FALSE, 0, 0, FALSE);
}

static IDirect3D9 *WINAPI hooked_direct3d(UINT version) {
    if (stock_mode) {
        IDirect3D9 *api = factory(version);
        if (api)
            replace((void **)&api->lpVtbl->CreateDevice, stock_create, (void **)&create_device);
        return api;
    }
    IDirect3D9 *api = open_dxvk(version);
    D3DADAPTER_IDENTIFIER9 gpu = {0};
    using_dxvk = api != NULL;
    if (!api)
        api = factory(version);
    if (api) {
        api->lpVtbl->GetAdapterIdentifier(api, D3DADAPTER_DEFAULT, 0, &gpu);
        replace((void **)&api->lpVtbl->CreateDevice, hooked_create, (void **)&create_device);
    }
    fprintf(stderr, "Podrace PC: renderer %s on %.127s\n", using_dxvk ? "DXVK" : "system Direct3D", gpu.Description);
    pin_fpu();
    return api;
}

BOOL present_fast_pair(void) { return fast_pair; }

BOOL present_hook_display(BOOL use_window, UINT width, UINT height, BOOL trace) {
    wine_runtime = on_wine();
    cfg_use_window = use_window;
    cfg_fit_window = use_window && wine_runtime;
    cfg_width = width;
    cfg_height = height;
    cfg_trace = trace;
    char mode[2];
    fast_pair = !stock_mode && GetEnvironmentVariableA("PODRACE_PC_SCRIPT", NULL, 0) &&
                GetEnvironmentVariableA("PODRACE_PC_LINK", mode, sizeof(mode)) == 1 && mode[0] == '1' &&
                GetEnvironmentVariableA("PODRACE_PC_TEST_FAST", mode, sizeof(mode)) == 1 && mode[0] == '1';
    cfg_shots = GetEnvironmentVariableA("PODRACE_PC_TEST_SHOTS", NULL, 0) != 0;
    // Otherwise Windows scales the window with the desktop, and blurs it.
    if (!stock_mode)
        dpi_aware = SetProcessDPIAware();

    char env[16] = {0};
    // An opt-out for measuring the cost of driver timestamp queries on the same presentation path.
    cfg_gpu_timing = !wine_runtime &&
                     !(GetEnvironmentVariableA("PODRACE_PC_GPU_TIMING", env, sizeof(env)) == 1 && env[0] == '0');
    if (GetEnvironmentVariableA("PODRACE_PC_MAX_FRAME_LATENCY", env, sizeof(env)) && env[0] == '0' &&
        env[1] == '\0')
        cfg_cap_latency = FALSE;
    else
        cfg_cap_latency = TRUE;

    // 0 lets the game change the display's resolution, as it did.
    cfg_output = !(GetEnvironmentVariableA("PODRACE_PC_DESKTOP_MODE", env, sizeof(env)) && env[0] == '0' &&
                   env[1] == '\0');
    // A rate in Hz for exclusive fullscreen, or 0 to keep the desktop's.
    cfg_pick_refresh = !wine_runtime;
    if (GetEnvironmentVariableA("PODRACE_PC_REFRESH", env, sizeof(env))) {
        cfg_refresh = strtoul(env, NULL, 10);
        cfg_pick_refresh = cfg_pick_refresh && cfg_refresh;
    }
    if (GetEnvironmentVariableA("PODRACE_PC_TEST_LOSE", env, sizeof(env)))
        test_lose = strtoul(env, NULL, 10);
    cfg_fullscreen_vsync = !wine_runtime;
    if (GetEnvironmentVariableA("PODRACE_PC_VSYNC", env, sizeof(env)))
        cfg_fullscreen_vsync = env[0] != '0';

    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *nt = (void *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR *imports =
        (void *)(base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; imports->Name; ++imports) {
        if (_stricmp((char *)(base + imports->Name), "d3d9.dll"))
            continue;
        void **slot = (void **)(base + imports->FirstThunk);
        void *entry = (void *)GetProcAddress(GetModuleHandleW(L"d3d9.dll"), "Direct3DCreate9");
        for (; *slot; ++slot)
            if (*slot == entry)
                return replace(slot, hooked_direct3d, (void **)&factory);
    }
    return FALSE;
}
