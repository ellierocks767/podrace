// SPDX-License-Identifier: GPL-2.0-or-later
#include <windows.h>
#include <stdio.h>
#include <mmsystem.h>
#include <d3d9.h>

static IDirect3D9 *(WINAPI *factory)(UINT);
static HRESULT(WINAPI *create_device)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                      D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
static HRESULT(WINAPI *reset_device)(IDirect3DDevice9 *, D3DPRESENT_PARAMETERS *);

static HRESULT(WINAPI *present_device)(IDirect3DDevice9 *, const RECT *, const RECT *, HWND,
                                        const RGNDATA *);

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

static HWND window;
static BOOL use_window, borderless, trace;
static UINT width, height;

#include "link.h"
static BOOL linked;
#include "input.h"

// JP 1.0 samples QueryPerformanceCounter at these four simulation call sites.
// The first argument is the game's nominal step (1/60), the second a stall cap.
// Keep real time for presentation, sound and the network.
static float fixed_step(float nominal, float cap) {
    (void)cap;
    return nominal;
}

// The intro Binks poll the physical keyboard outside ReadPads and use a
// wall clock. Take the normal missing-movie path on both seats.
static int skip_movie(const char *name) {
    (void)name;
    return 0;
}

// JP posts four kinds of asset load to one named BGWorkToDo event.
// Another copy can steal that wakeup, and the frame when a character
// appears changes both RNG streams. All four jobs ignore the job pointer
// and have no payload. Finish them and their callbacks on this frame.
static void skip_worker(void) {
}

typedef void (*Load)(void);
static void load_now(Load load, Load done, void *data, DWORD size) {
    (void)data;
    (void)size;
    load();
    if (done)
        done();
}

// ReadPads and the in-level drop-out loop both call ReadPad once per port.
static int linked_pad(int port) {
    if (!port && !sampled)
        sample_frame();
    return ((int (*)(int))0x456590)(port);
}

static void configure(D3DPRESENT_PARAMETERS *display) {
    if (width && height) {
        display->BackBufferWidth = width;
        display->BackBufferHeight = height;
        display->FullScreen_RefreshRateInHz = 0;
    }
    if (!use_window && !borderless)
        return;
    display->Windowed = TRUE;
    display->FullScreen_RefreshRateInHz = 0;
    display->BackBufferFormat = D3DFMT_UNKNOWN;
    display->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    // Wine may leave an exclusive mode at the top left of a larger desktop.
    // Keep the requested render size and let D3D scale it to the monitor.
    if (borderless) {
        MONITORINFO info = {.cbSize = sizeof(info)};
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &info);
        RECT r = info.rcMonitor;
        SetWindowLongW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        return;
    }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT bounds = {0, 0, display->BackBufferWidth, display->BackBufferHeight};
    AdjustWindowRect(&bounds, style, FALSE);
    SetWindowLongW(window, GWL_STYLE, style | WS_VISIBLE);
    SetWindowPos(window, HWND_NOTOPMOST, 80, 80, bounds.right - bounds.left,
                 bounds.bottom - bounds.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

static HRESULT WINAPI fit_frame(IDirect3DDevice9 *device, const RECT *source, const RECT *dest,
                                HWND target, const RGNDATA *dirty) {
    RECT client;
    if (!dest && !source && !target && GetClientRect(window, &client)) {
        LONG w = client.right, h = client.bottom;
        if (w > 0 && h > 0) {
            LONG scaled_w = min(w, MulDiv(h, width, height));
            LONG scaled_h = min(h, MulDiv(w, height, width));
            client.left = (w - scaled_w) / 2;
            client.top = (h - scaled_h) / 2;
            client.right = client.left + scaled_w;
            client.bottom = client.top + scaled_h;
            dest = &client;
        }
    }
    return present_device(device, source, dest, target, dirty);
}

static void log_display(IDirect3DDevice9 *device) {
    if (!trace)
        return;
    IDirect3DSurface9 *buffer;
    if (SUCCEEDED(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &buffer))) {
        D3DSURFACE_DESC desc;
        if (SUCCEEDED(buffer->lpVtbl->GetDesc(buffer, &desc)))
            fprintf(stderr, "Podrace PC: back buffer %ux%u\n", desc.Width, desc.Height);
        buffer->lpVtbl->Release(buffer);
    }
}

static HRESULT WINAPI reset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *display) {
    configure(display);
    HRESULT result = reset_device(device, display);
    if (SUCCEEDED(result))
        log_display(device);
    return result;
}

static HRESULT WINAPI create(IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, HWND focus,
                             DWORD flags, D3DPRESENT_PARAMETERS *display, IDirect3DDevice9 **out) {
    window = display->hDeviceWindow ? display->hDeviceWindow : focus;
    D3DPRESENT_PARAMETERS original = *display;
    configure(display);
    HRESULT result = create_device(api, adapter, type, focus, flags, display, out);
    if (FAILED(result) && width && !use_window) {
        fprintf(stderr, "Podrace PC: fullscreen %ux%u failed, trying game default\n", width, height);
        width = height = 0;
        borderless = FALSE;
        *display = original;
        result = create_device(api, adapter, type, focus, flags, display, out);
    }
    if (SUCCEEDED(result)) {
        log_display(*out);
        if (borderless)
            replace((void **)&(*out)->lpVtbl->Present, fit_frame, (void **)&present_device);
        replace((void **)&(*out)->lpVtbl->Reset, reset, (void **)&reset_device);
    }
    return result;
}

static IDirect3D9 *WINAPI direct3d(UINT version) {
    IDirect3D9 *api = factory(version);
    if (api)
        replace((void **)&api->lpVtbl->CreateDevice, create, (void **)&create_device);
    return api;
}

static BOOL hook_display(void) {
    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *nt = (void *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR *imports =
        (void *)(base +
                 nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; imports->Name; ++imports) {
        if (_stricmp((char *)(base + imports->Name), "d3d9.dll"))
            continue;
        void **slot = (void **)(base + imports->FirstThunk);
        void *entry = (void *)GetProcAddress(GetModuleHandleW(L"d3d9.dll"), "Direct3DCreate9");
        for (; *slot; ++slot)
            if (*slot == entry)
                return replace(slot, direct3d, (void **)&factory);
    }
    return FALSE;
}

static LONGLONG ticks, deadline;

static LONGLONG now(void) {
    LARGE_INTEGER time;
    QueryPerformanceCounter(&time);
    return time.QuadPart;
}

__attribute__((used)) static void pace(void) {
    sampled = FALSE;
    if (!deadline)
        timeBeginPeriod(1);
    LONGLONG current = now();
    while (current < deadline) {
        if (deadline - current > ticks / 500)
            Sleep(1);
        else
            YieldProcessor();
        current = now();
    }
    // A stall must never build up a backlog of frames to run uncapped.
    deadline = current + (ticks + 59) / 60;
    if (trace) {
        static unsigned frames;
        static LONGLONG start;
        if (!frames)
            start = current;
        if (++frames == 121) {
            fprintf(stderr, "Podrace PC: %.2f fps\n", 120.0 * ticks / (current - start));
            frames = 0;
        }
    }
}

// Preserve the original caller's stack and forward both arguments unchanged.
__attribute__((naked)) static void present(void) {
    __asm__("call _pace\n movl $0x51f160, %eax\n jmp *%eax");
}

static BOOL redirect(BYTE *site, DWORD target, void *hook) {
    DWORD displacement, protection;
    memcpy(&displacement, site + 1, 4);
    if (*site != 0xe8 || (DWORD)(site + 5) + displacement != target ||
        !VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &protection))
        return FALSE;
    displacement = (DWORD)hook - (DWORD)(site + 5);
    memcpy(site + 1, &displacement, 4);
    VirtualProtect(site, 5, protection, &protection);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    return TRUE;
}

// WM_ACTIVATE normally suppresses drawing and the swap in the background.
// Drawing also consumes game RNG, and the swap clears the input latch.
// Keep the active flag set. Local keyboard focus is still checked by sample().
static BOOL keep_active(void) {
    BYTE *site = (BYTE *)0x5283a5;
    const BYTE expected[] = {0x0f, 0x95, 0xc0, 0xa3, 0xa0, 0x5a, 0x77, 0x00};
    const BYTE active[] = {0xb0, 0x01, 0x90}; // setnz al -> mov al, 1; nop
    DWORD old;
    if (memcmp(site, expected, sizeof(expected)) ||
        !VirtualProtect(site, sizeof(active), PAGE_EXECUTE_READWRITE, &old))
        return FALSE;
    memcpy(site, active, sizeof(active));
    VirtualProtect(site, sizeof(active), old, &old);
    return FlushInstructionCache(GetCurrentProcess(), site, sizeof(active));
}

BOOL WINAPI DllMain(HINSTANCE dll, DWORD event, LPVOID reserved) {
    (void)reserved;
    if (event != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(dll);
    if ((uintptr_t)GetModuleHandleW(NULL) != 0x400000)
        return FALSE;
    // JP 1.0 calls the renderer here after preparing the frame. Refuse any
    // build where the call no longer targets 0x51f160.
    BYTE *site = (BYTE *)0x4b55bc;
    const BYTE expected[] = {0xe8, 0x9f, 0x9b, 0x06, 0x00};
    if (memcmp(site, expected, sizeof(expected)))
        return FALSE;
    use_window = GetEnvironmentVariableW(L"PODRACE_WINDOWED", NULL, 0) != 0;
    char size[16];
    DWORD length = GetEnvironmentVariableA("PODRACE_PC_RESOLUTION", size, sizeof(size));
    if (length && (length >= sizeof(size) || sscanf(size, "%4ux%4u", &width, &height) != 2 ||
                   width < 640 || width > 3840 || height < 480 || height > 2160))
        return FALSE;
    borderless = width && !use_window &&
                 GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != NULL;
    if ((use_window || width) && !hook_display())
        return FALSE;
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    ticks = frequency.QuadPart;
    trace = GetEnvironmentVariableW(L"PODRACE_PC_TRACE", NULL, 0) != 0;
    char input[41];
    DWORD n = GetEnvironmentVariableA("PODRACE_PC_INPUT", input, sizeof(input));
    if (n && (n >= sizeof(input) || !parse_input(input)))
        return FALSE;
    char mode[2];
    linked = GetEnvironmentVariableA("PODRACE_PC_LINK", mode, sizeof(mode)) == 1 && mode[0] == '1';
    if (linked && (!n || !keep_active() || !redirect((BYTE *)0x456834, 0x456590, linked_pad) ||
                   !redirect((BYTE *)0x456b27, 0x456590, linked_pad) ||
                   !redirect((BYTE *)0x53cee1, 0x53e4d0, skip_movie) ||
                   !redirect((BYTE *)0x457fb2, 0x401190, skip_worker) ||
                   !redirect((BYTE *)0x4188c5, 0x401010, load_now) ||
                   !redirect((BYTE *)0x41df4a, 0x401010, load_now) ||
                   !redirect((BYTE *)0x451c63, 0x401010, load_now) ||
                   !redirect((BYTE *)0x45382d, 0x401010, load_now) ||
                   !redirect((BYTE *)0x453be6, 0x51f430, fixed_step) ||
                   !redirect((BYTE *)0x454f8b, 0x51f430, fixed_step) ||
                   !redirect((BYTE *)0x4587ff, 0x51f430, fixed_step) ||
                   !redirect((BYTE *)0x48ebd1, 0x51f430, fixed_step)))
        return FALSE;
    if (n && (!redirect((BYTE *)0x45665a, 0x4faaa0, read_pad) ||
              !redirect((BYTE *)0x4b48f3, 0x4faaa0, read_pad)))
        return FALSE;
    return redirect(site, 0x51f160, present) && (!linked || link_start());
}
