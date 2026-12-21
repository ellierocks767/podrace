// SPDX-License-Identifier: GPL-2.0-or-later
#include <windows.h>
#include <stdio.h>
#include <mmsystem.h>
#include <d3d9.h>

static IDirect3D9 *(WINAPI *factory)(UINT);
static HRESULT(WINAPI *create_device)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                      D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
static HRESULT(WINAPI *reset_device)(IDirect3DDevice9 *, D3DPRESENT_PARAMETERS *);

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
static void configure(D3DPRESENT_PARAMETERS *display) {
    display->Windowed = TRUE;
    display->FullScreen_RefreshRateInHz = 0;
    display->BackBufferFormat = D3DFMT_UNKNOWN;
    display->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT bounds = {0, 0, display->BackBufferWidth, display->BackBufferHeight};
    AdjustWindowRect(&bounds, style, FALSE);
    SetWindowLongW(window, GWL_STYLE, style | WS_VISIBLE);
    SetWindowPos(window, HWND_NOTOPMOST, 80, 80, bounds.right - bounds.left,
                 bounds.bottom - bounds.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

static HRESULT WINAPI reset(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *display) {
    configure(display);
    return reset_device(device, display);
}

static HRESULT WINAPI create(IDirect3D9 *api, UINT adapter, D3DDEVTYPE type, HWND focus,
                             DWORD flags, D3DPRESENT_PARAMETERS *display, IDirect3DDevice9 **out) {
    window = display->hDeviceWindow ? display->hDeviceWindow : focus;
    configure(display);
    HRESULT result = create_device(api, adapter, type, focus, flags, display, out);
    if (SUCCEEDED(result))
        replace((void **)&(*out)->lpVtbl->Reset, reset, (void **)&reset_device);
    return result;
}

static IDirect3D9 *WINAPI direct3d(UINT version) {
    IDirect3D9 *api = factory(version);
    if (api)
        replace((void **)&api->lpVtbl->CreateDevice, create, (void **)&create_device);
    return api;
}

static BOOL windowed(void) {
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
static BOOL trace;

static LONGLONG now(void) {
    LARGE_INTEGER time;
    QueryPerformanceCounter(&time);
    return time.QuadPart;
}

__attribute__((used)) static void pace(void) {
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
    if (GetEnvironmentVariableW(L"PODRACE_WINDOWED", NULL, 0) && !windowed())
        return FALSE;
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    ticks = frequency.QuadPart;
    trace = GetEnvironmentVariableW(L"PODRACE_PC_TRACE", NULL, 0) != 0;
    DWORD protection;
    if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &protection))
        return FALSE;
    DWORD displacement = (DWORD)present - (DWORD)(site + 5);
    memcpy(site + 1, &displacement, 4);
    VirtualProtect(site, 5, protection, &protection);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    return TRUE;
}
