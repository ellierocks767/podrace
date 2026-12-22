// SPDX-License-Identifier: GPL-2.0-or-later
// D3D9 display hooks, frame latency cap and latency summary measurement,
// ported from Cantina (Source/Retail/Dll.cpp).
#include "present.h"
#include "effects.h"
#include "pacing.h"
#include "stats.h"
#include "stock.h"

#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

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

static HWND display_window;
static IDirect3DDevice9 *display_device;
static DWORD main_thread_id;

static BOOL cfg_use_window;
static BOOL cfg_borderless;
static BOOL cfg_trace;
static BOOL cfg_cap_latency = TRUE;
static BOOL cfg_fullscreen_vsync = TRUE;
static UINT cfg_width;
static UINT cfg_height;
static UINT cfg_refresh;
static BOOL cfg_pick_refresh;

// Two event queries in turn: after each real Present we issue the current frame's
// query and wait for the previous frame's query so at most one frame is queued on the GPU.
static IDirect3DQuery9 *frame_done[2];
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

static void release_frame_queries(void) {
    for (int i = 0; i < 2; ++i) {
        if (frame_done[i]) {
            frame_done[i]->lpVtbl->Release(frame_done[i]);
            frame_done[i] = NULL;
        }
        frame_issued[i] = FALSE;
    }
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
    vsync_watch(target_window, monitor, windowed, vsync);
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
    for (DWORD i = 0; count < ARRAYSIZE(rates) && EnumDisplaySettingsW(info.szDevice, i, &mode); ++i)
        if (mode.dmPelsWidth == display->BackBufferWidth && mode.dmPelsHeight == display->BackBufferHeight &&
            mode.dmBitsPerPel == 32)
            rates[count++] = mode.dmDisplayFrequency;
    UINT rate = pick_refresh(rates, count, cfg_refresh);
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
    if (!cfg_use_window && !cfg_borderless) {
        if (display->Windowed || !cfg_fullscreen_vsync)
            display->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        set_refresh(display);
        return;
    }
    display->Windowed = TRUE;
    display->FullScreen_RefreshRateInHz = 0;
    display->BackBufferFormat = D3DFMT_UNKNOWN;
    display->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    // Wine may leave an exclusive mode at the top left of a larger desktop.
    // Keep the requested render size and let D3D scale it to the monitor.
    if (cfg_borderless) {
        MONITORINFO info = {.cbSize = sizeof(info)};
        GetMonitorInfoW(MonitorFromWindow(display_window, MONITOR_DEFAULTTOPRIMARY), &info);
        RECT r = info.rcMonitor;
        SetWindowLongW(display_window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(display_window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        return;
    }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT bounds = {0, 0, (LONG)display->BackBufferWidth, (LONG)display->BackBufferHeight};
    AdjustWindowRect(&bounds, style, FALSE);
    SetWindowLongW(display_window, GWL_STYLE, style | WS_VISIBLE);
    SetWindowPos(display_window, HWND_NOTOPMOST, 80, 80, bounds.right - bounds.left,
                 bounds.bottom - bounds.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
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
    RECT client;
    if (cfg_borderless && !dest && !source && !target && GetClientRect(display_window, &client)) {
        LONG w = client.right, h = client.bottom;
        if (w > 0 && h > 0 && cfg_width && cfg_height) {
            LONG scaled_w = min(w, MulDiv(h, (int)cfg_width, (int)cfg_height));
            LONG scaled_h = min(h, MulDiv(w, (int)cfg_height, (int)cfg_width));
            client.left = (w - scaled_w) / 2;
            client.top = (h - scaled_h) / 2;
            client.right = client.left + scaled_w;
            client.bottom = client.top + scaled_h;
            dest = &client;
        }
    }

    BOOL is_main = (device == display_device && GetCurrentThreadId() == main_thread_id);
    double present_start = pacing_now_ms();
    // Catch-up and rollback both skip presenting intermediate pictures. The newest
    // frame is shown at once, even if it still predicts the partner's pad.
    // Everything around Present in 0x51f160 (render target restore, frame counter,
    // and 0x4f9d50 input latch reset) still runs identically.
    if (is_main && (link_replaying() || pacing_catching_up())) {
        if (link_replaying())
            return S_OK;
        stats.has_sample = FALSE;
        ++stats.catchup_skipped;
        stats_record_catchup(present_start);
        if (!stats.has_window_start) {
            stats.has_window_start = TRUE;
            stats_reset_window(present_start);
        } else if (cfg_trace && ++stats.window_frames == 120) {
            report_latency(present_start);
        }
        return S_OK;
    }
    if (is_main && !vsync_before_present(present_start)) {
        stats_record_drop(present_start);
        return S_OK;
    }

    HRESULT result = present_device(device, source, dest, target, dirty);
    if (device != display_device)
        return result;
    if (FAILED(result)) {
        if (is_main)
            stats_record_drop(present_start);
        if (frame_done[0])
            cap_rest = CAP_REST_PRESENTS;
        release_frame_queries();
        stats_invalidate();
        return result;
    }

    double presented = pacing_now_ms();
    BOOL count_frame = FALSE;
    if (is_main) {
        if (!stats.has_window_start) {
            stats.has_window_start = TRUE;
            stats_reset_window(presented);
        } else {
            count_frame = TRUE;
        }
        metric_add(&stats.present_call, presented - present_start);
        BOOL has_interval = stats.has_present;
        double interval_ms = has_interval ? presented - stats.last_present_ms : 0.0;
        if (has_interval)
            metric_add(&stats.interval, interval_ms);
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
        stats_record_present(presented, interval_ms, has_interval, sample_to_present, has_sample);
    }

    if (cap_rest && !--cap_rest) {
        init_frame_queries(device);
        cap_probing = TRUE;
    }
    if (frame_done[0])
        wait_for_frame(is_main);

    if (is_main) {
        vsync_after_present(presented, pacing_now_ms());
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
            if (msg.message == WM_QUIT)
                ExitProcess((UINT)msg.wParam);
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

static HRESULT WINAPI hooked_reset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *display) {
    if (device == display_device) {
        release_frame_queries();
        filter_forget();
        stats_invalidate();
    }
    UINT orig_refresh = cfg_width && cfg_height ? 0 : display->FullScreen_RefreshRateInHz;
    configure(display);
    UINT orig_buffers = display->BackBufferCount;
    if (cfg_cap_latency && display->BackBufferCount > 1)
        display->BackBufferCount = 1;
    HRESULT result = reset_device(device, display);
    if (refused_refresh(result, display, orig_refresh))
        result = reset_device(device, display);
    if (FAILED(result) && cfg_cap_latency && orig_buffers > 1 && display->BackBufferCount == 1) {
        display->BackBufferCount = orig_buffers;
        result = reset_device(device, display);
    }
    if (SUCCEEDED(result) && device == display_device) {
        log_display(device, display, "Reset");
        init_frame_queries(device);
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
    D3DPRESENT_PARAMETERS wanted = *display;
    HRESULT result = create_with(create_device, api, adapter, type, focus, flags, display, out);
    IDirect3D9 *fallback = FAILED(result) && using_dxvk ? factory(D3D_SDK_VERSION) : NULL;
    if (fallback) {
        fprintf(stderr, "Podrace PC: DXVK failed to start (0x%08lx), using system Direct3D\n", result);
        *display = wanted;
        result = create_with(fallback->lpVtbl->CreateDevice, fallback, adapter, type, focus, flags, display, out);
        // The device holds its own reference.
        fallback->lpVtbl->Release(fallback);
    }
    return result;
}

static HRESULT WINAPI hooked_create(IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, HWND focus,
                                    DWORD flags, D3DPRESENT_PARAMETERS *display, IDirect3DDevice9 **out) {
    main_thread_id = GetCurrentThreadId();
    // Queries keep their device alive, and fullscreen allows only one.
    release_frame_queries();
    filter_forget();
    display_window = display->hDeviceWindow ? display->hDeviceWindow : focus;
    D3DPRESENT_PARAMETERS original = *display;
    configure(display);
    HRESULT result = create_any(api, adapter, type, focus, flags, display, out);
    UINT asked = cfg_width && cfg_height ? 0 : original.FullScreen_RefreshRateInHz;
    if (refused_refresh(result, display, asked))
        result = create_any(api, adapter, type, focus, flags, display, out);
    if (FAILED(result) && cfg_width && !cfg_use_window) {
        fprintf(stderr, "Podrace PC: fullscreen %ux%u failed, trying game default\n", cfg_width, cfg_height);
        cfg_width = cfg_height = 0;
        cfg_borderless = FALSE;
        *display = original;
        configure(display);
        result = create_any(api, adapter, type, focus, flags, display, out);
    }
    if (SUCCEEDED(result) && *out) {
        log_display(*out, display, "CreateDevice");
        replace((void **)&(*out)->lpVtbl->Present, hooked_present, (void **)&present_device);
        filter_install(*out);
        replace((void **)&(*out)->lpVtbl->Reset, hooked_reset, (void **)&reset_original);
        replace((void **)&(*out)->lpVtbl->TestCooperativeLevel, hooked_level, (void **)&device_level);
        init_frame_queries(*out);
        watch_vblanks(*out, display_window, display);
        hook_focus();
        log_startup(api, adapter, *out, display);
    }
    pin_fpu();
    return result;
}

// DXVK draws Direct3D 9 through Vulkan (stock.h says when). It ships beside this DLL under its own name and loads by
// full path, so the game folder stays untouched and the system's d3d9.dll is still there to fall
// back on: when the runner's DXVK check fails, which sets PODRACE_PC_DXVK=0, or there's no file.
static IDirect3D9 *open_dxvk(UINT version) {
    if (!dxvk_wanted())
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
    // Not dxvk.tearFree: its mailbox presents block about four refreshes on NVIDIA.
    if (cfg_cap_latency && !GetEnvironmentVariableA("DXVK_CONFIG", NULL, 0))
        SetEnvironmentVariableA("DXVK_CONFIG", "d3d9.maxFrameLatency=1");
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
                             now - stats.sample_ms, stats.has_sample);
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

BOOL present_hook_stock(void) {
    stock_mode = TRUE;
    return present_hook_display(FALSE, FALSE, 0, 0, FALSE);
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

BOOL present_hook_display(BOOL use_window, BOOL borderless, UINT width, UINT height, BOOL trace) {
    cfg_use_window = use_window;
    cfg_borderless = borderless;
    cfg_width = width;
    cfg_height = height;
    cfg_trace = trace;

    char env[16] = {0};
    if (GetEnvironmentVariableA("PODRACE_PC_MAX_FRAME_LATENCY", env, sizeof(env)) && env[0] == '0' &&
        env[1] == '\0')
        cfg_cap_latency = FALSE;
    else
        cfg_cap_latency = TRUE;

    // A rate in Hz for exclusive fullscreen, or 0 to keep the game's own choice.
    cfg_pick_refresh = !on_wine();
    if (GetEnvironmentVariableA("PODRACE_PC_REFRESH", env, sizeof(env))) {
        cfg_refresh = strtoul(env, NULL, 10);
        cfg_pick_refresh = cfg_pick_refresh && cfg_refresh;
    }
    if (GetEnvironmentVariableA("PODRACE_PC_TEST_LOSE", env, sizeof(env)))
        test_lose = strtoul(env, NULL, 10);
    if (GetEnvironmentVariableA("PODRACE_PC_VSYNC", env, sizeof(env)) && env[0] == '0' && env[1] == '\0')
        cfg_fullscreen_vsync = FALSE;
    else
        cfg_fullscreen_vsync = TRUE;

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
