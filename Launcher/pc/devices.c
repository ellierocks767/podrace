// SPDX-License-Identifier: GPL-2.0-or-later
#include "devices.h"
#include "stock.h"

#include <hidsdi.h>
#include <setupapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <winusb.h>

enum {
    A = 1 << 12,
    B = 1 << 13,
    X = 1 << 14,
    Y = 1 << 15,
    LEFT_TRIGGER = 1 << CODE_LEFT_TRIGGER,
    RIGHT_TRIGGER = 1 << CODE_RIGHT_TRIGGER,
    SLOTS = 4,
};

static DWORD stick_bits(const SHORT *axis, SHORT dead) {
    return (axis[0] < -dead ? 1u : 0) | (axis[0] > dead ? 2u : 0) | (axis[1] > dead ? 4u : 0) |
           (axis[1] < -dead ? 8u : 0);
}

DWORD pad_bits(const Pad *pad) {
    return pad->buttons |
           stick_bits(pad->axis, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) << CODE_LEFT_STICK |
           stick_bits(pad->axis + 2, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) << CODE_RIGHT_STICK;
}

static SHORT axis_from(BYTE value, int center, int range, BOOL up_is_low) {
    int delta = up_is_low ? center - value : value - center;
    int scaled = delta * 32767;
    int offset = (scaled >= 0 ? scaled + range / 2 : scaled - range / 2) / range;
    return (SHORT)(offset < -32767 ? -32767 : offset > 32767 ? 32767 : offset);
}

static SHORT axis(BYTE value, int range, BOOL up_is_low) {
    return axis_from(value, 128, range, up_is_low);
}

BOOL decode_adapter_origin(const BYTE *report, DWORD size, int port, AdapterOrigin *origin, Pad *pad) {
    if (size != ADAPTER_REPORT || report[0] != 0x21)
        return FALSE;
    const BYTE *p = report + 1 + 9 * port;
    if (!(p[0] & 0x30)) {
        if (origin)
            origin->ready = FALSE;
        return FALSE;
    }
    BYTE center[4] = {128, 128, 128, 128};
    if (origin) {
        if (!origin->ready) {
            // Capture each stick's resting center if near nominal neutral (128 +- 20),
            // so off-center GameCube pots stay symmetric without miscalibrating a held stick.
            for (int i = 0; i < 4; ++i) {
                int raw = p[3 + i];
                origin->center[i] = abs(raw - 128) <= 20 ? (BYTE)raw : 128;
            }
            origin->ready = TRUE;
        }
        memcpy(center, origin->center, sizeof(center));
    }
    static const DWORD face[8] = {A, B, X, Y, XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT,
                                  XINPUT_GAMEPAD_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_UP};
    memset(pad, 0, sizeof(*pad));
    for (int i = 0; i < 8; ++i)
        if (p[1] & 1 << i)
            pad->buttons |= face[i];
    // Start, Z, then R and L pressed all the way.
    pad->buttons |= (p[2] & 1 ? XINPUT_GAMEPAD_START : 0) |
                    (p[2] & 2 ? XINPUT_GAMEPAD_RIGHT_SHOULDER : 0) |
                    (p[2] & 4 || p[8] > 120 ? RIGHT_TRIGGER : 0) |
                    (p[2] & 8 || p[7] > 120 ? LEFT_TRIGGER : 0);
    // The stick's gate stops it well short of the full byte, the C-stick's a little shorter.
    pad->axis[0] = axis_from(p[3], center[0], 89, FALSE);
    pad->axis[1] = axis_from(p[4], center[1], 89, FALSE);
    pad->axis[2] = axis_from(p[5], center[2], 80, FALSE);
    pad->axis[3] = axis_from(p[6], center[3], 80, FALSE);
    return TRUE;
}

BOOL decode_adapter(const BYTE *report, DWORD size, int port, Pad *pad) {
    return decode_adapter_origin(report, size, port, NULL, pad);
}

static BOOL dualsense(DWORD product) {
    return product == 0x0ce6 || product == 0x0df2;
}

BOOL is_playstation(DWORD vendor, DWORD product) {
    // DualSense, DualSense Edge, both DualShock 4s and its USB adaptor.
    return vendor == 0x054c && (dualsense(product) || product == 0x05c4 || product == 0x09cc ||
                                product == 0x0ba0);
}

BOOL is_playstation_report_length(DWORD length) {
    // Sony's own reports are 64 bytes over USB and longer over Bluetooth. Wine's made-up ones, from
    // evdev or SDL, are shorter and laid out differently.
    return length >= 64;
}

BOOL is_playstation_hid(HANDLE file) {
    HIDD_ATTRIBUTES what = {.Size = sizeof(what)};
    PHIDP_PREPARSED_DATA data;
    if (!HidD_GetAttributes(file, &what) || !is_playstation(what.VendorID, what.ProductID) ||
        !HidD_GetPreparsedData(file, &data))
        return FALSE;
    HIDP_CAPS caps;
    BOOL ok = HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS && caps.UsagePage == 1 &&
              (caps.Usage == 4 || caps.Usage == 5) &&
              is_playstation_report_length(caps.InputReportByteLength);
    HidD_FreePreparsedData(data);
    return ok;
}

BOOL decode_playstation(WORD product, DWORD length, const BYTE *report, DWORD size, Pad *pad) {
    if (!is_playstation_report_length(length))
        return FALSE;
    const BYTE *stick, *held, *trigger;
    if (dualsense(product) && ((report[0] == 0x01 && length == 64) || report[0] == 0x31)) {
        // USB, or Bluetooth after something has asked for its full reports.
        stick = report + (report[0] == 0x31 ? 2 : 1);
        trigger = stick + 4;
        held = stick + 7;
    } else if (report[0] == 0x01 || (!dualsense(product) && report[0] == 0x11)) {
        stick = report + (report[0] == 0x11 ? 3 : 1);
        held = stick + 4;
        trigger = stick + 7;
    } else {
        return FALSE;
    }
    if (size < (DWORD)(held - report) + 2 || size < (DWORD)(trigger - report) + 2)
        return FALSE;
    static const DWORD hat[8] = {
        XINPUT_GAMEPAD_DPAD_UP,
        XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_DOWN,
        XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT,
        XINPUT_GAMEPAD_DPAD_LEFT,
        XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_LEFT,
    };
    // Square, cross, circle and triangle by position, then the second byte. L2 and R2 are read
    // from how far they're pulled.
    static const DWORD face[4] = {X, A, B, Y};
    static const DWORD rest[8] = {XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0,
                                  XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_LEFT_THUMB,
                                  XINPUT_GAMEPAD_RIGHT_THUMB};
    memset(pad, 0, sizeof(*pad));
    if ((held[0] & 15) < 8)
        pad->buttons |= hat[held[0] & 15];
    for (int i = 0; i < 4; ++i)
        if (held[0] & 0x10 << i)
            pad->buttons |= face[i];
    for (int i = 0; i < 8; ++i)
        if (held[1] & 1 << i)
            pad->buttons |= rest[i];
    pad->buttons |= (trigger[0] > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? LEFT_TRIGGER : 0) |
                    (trigger[1] > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? RIGHT_TRIGGER : 0);
    for (int i = 0; i < 4; ++i)
        pad->axis[i] = axis(stick[i], 127, i & 1);
    return TRUE;
}

// --- Threads -------------------------------------------------------------------------------------

void pad_latch_update(PadLatch *slot, BOOL connected, const Pad *pad) {
    if (connected) {
        DWORD prev = slot->connected ? slot->pad.buttons : 0;
        slot->latched |= pad->buttons & ~prev;
        slot->pad = *pad;
    } else {
        slot->latched = 0;
        memset(&slot->pad, 0, sizeof(slot->pad));
    }
    slot->connected = connected;
}

BOOL pad_latch_consume(PadLatch *slot, Pad *pad) {
    if (!slot->connected)
        return FALSE;
    *pad = slot->pad;
    pad->buttons |= slot->latched;
    slot->latched = 0;
    return TRUE;
}

void pad_latch_clear(PadLatch *slot) {
    slot->latched = 0;
}

// XInput slots (0..3), GameCube ports (4..7), then PlayStation controllers (8..11).
static PadLatch latest[3 * SLOTS];
static SRWLOCK latest_lock = SRWLOCK_INIT;
// A read found nothing in the GameCube (0) or PlayStation (1) family, so its thread looks again.
static volatile LONG wanted[2];

static void publish(int slot, BOOL connected, const Pad *pad) {
    AcquireSRWLockExclusive(&latest_lock);
    pad_latch_update(&latest[slot], connected, pad);
    ReleaseSRWLockExclusive(&latest_lock);
}

static BOOL consume(int slot, Pad *pad) {
    AcquireSRWLockExclusive(&latest_lock);
    BOOL connected = pad_latch_consume(&latest[slot], pad);
    ReleaseSRWLockExclusive(&latest_lock);
    return connected;
}

static BOOL slot_connected(int slot) {
    AcquireSRWLockShared(&latest_lock);
    BOOL connected = latest[slot].connected;
    ReleaseSRWLockShared(&latest_lock);
    return connected;
}

// --- XInput controllers

typedef struct {
    XINPUT_CAPABILITIES base;
    WORD vendor, product, version, reserved;
    DWORD more[2];
} CapabilitiesEx;

static INIT_ONCE xinput_api_once = INIT_ONCE_STATIC_INIT;
static DWORD(WINAPI *xinput_get_state)(DWORD, XINPUT_STATE *);
static DWORD(WINAPI *xinput_get_caps_ex)(DWORD, DWORD, DWORD, CapabilitiesEx *);

static BOOL CALLBACK load_xinput_api(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once;
    (void)param;
    (void)context;
    // Prefer the inbox Windows 8+ library over the legacy xinput9_1_0 wrapper when available.
    HMODULE library = LoadLibraryExW(L"xinput1_4.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library) {
        xinput_get_state = (void *)GetProcAddress(library, "XInputGetState");
        xinput_get_caps_ex = (void *)GetProcAddress(library, MAKEINTRESOURCEA(108));
    }
    if (!xinput_get_state)
        xinput_get_state = XInputGetState;
    return TRUE;
}

static SRWLOCK xinput_lock[SLOTS] = {SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT};
static volatile LONG xinput_wanted;
static HANDLE xinput_wake;
static INIT_ONCE xinput_thread_once = INIT_ONCE_STATIC_INIT;

static void decode_xinput(const XINPUT_STATE *state, Pad *pad) {
    const XINPUT_GAMEPAD *g = &state->Gamepad;
    pad->buttons = g->wButtons | (g->bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? LEFT_TRIGGER : 0) |
                   (g->bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? RIGHT_TRIGGER : 0);
    const SHORT axes[4] = {g->sThumbLX, g->sThumbLY, g->sThumbRX, g->sThumbRY};
    memcpy(pad->axis, axes, sizeof(axes));
}

static BOOL poll_xinput_slot(int slot, BOOL try_only) {
    if (try_only) {
        if (!TryAcquireSRWLockExclusive(&xinput_lock[slot]))
            return FALSE;
    } else {
        AcquireSRWLockExclusive(&xinput_lock[slot]);
    }
    XINPUT_STATE state;
    BOOL connected = xinput_get_state((DWORD)slot, &state) == ERROR_SUCCESS;
    if (connected) {
        Pad pad = {0};
        decode_xinput(&state, &pad);
        publish(slot, TRUE, &pad);
    } else {
        publish(slot, FALSE, NULL);
    }
    ReleaseSRWLockExclusive(&xinput_lock[slot]);
    return connected;
}

static DWORD WINAPI xinput_thread(void *unused) {
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    typedef HANDLE(WINAPI * CreateWaitableTimerExWFn)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
    enum { MANUAL_RESET = 0x1u, HIGH_RES = 0x2u };
    CreateWaitableTimerExWFn create_ex =
        (CreateWaitableTimerExWFn)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CreateWaitableTimerExW");
    HANDLE timer = create_ex ? create_ex(NULL, NULL, MANUAL_RESET | HIGH_RES, TIMER_ALL_ACCESS) : NULL;
    DWORD probed[SLOTS] = {0};
    BOOL seen[SLOTS] = {0};
    for (;;) {
        LONG mask = InterlockedCompareExchange(&xinput_wanted, 0, 0);
        BOOL any_connected = FALSE;
        DWORD now = GetTickCount();
        for (int slot = 0; slot < SLOTS; ++slot) {
            if (!(mask & (1L << slot)))
                continue;
            if (!slot_connected(slot) && seen[slot] && now - probed[slot] < 500)
                continue;
            seen[slot] = TRUE;
            probed[slot] = now;
            if (poll_xinput_slot(slot, FALSE))
                any_connected = TRUE;
        }
        if (any_connected) {
            if (timer) {
                LARGE_INTEGER due = {.QuadPart = -10000}; // 1 ms
                SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE);
                if (xinput_wake) {
                    HANDLE handles[2] = {xinput_wake, timer};
                    WaitForMultipleObjects(2, handles, FALSE, 20);
                } else {
                    WaitForSingleObject(timer, 20);
                }
            } else if (xinput_wake) {
                WaitForSingleObject(xinput_wake, 1);
            } else {
                Sleep(1);
            }
        } else if (xinput_wake) {
            WaitForSingleObject(xinput_wake, 500);
        } else {
            Sleep(500);
        }
    }
}

static BOOL CALLBACK start_xinput_thread(PINIT_ONCE once, PVOID param, PVOID *context) {
    (void)once;
    (void)param;
    (void)context;
    InitOnceExecuteOnce(&xinput_api_once, load_xinput_api, NULL, NULL);
    xinput_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE thread = CreateThread(NULL, 0, xinput_thread, NULL, 0, NULL);
    if (thread)
        CloseHandle(thread);
    return TRUE;
}

// Lists the present devices of an interface class. `use` returns FALSE to stop.
static void each_interface(const GUID *class, const WCHAR *instance, BOOL (*use)(const WCHAR *path, void *arg),
                           void *arg) {
    HDEVINFO set = SetupDiGetClassDevsW(class, instance, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return;
    SP_DEVICE_INTERFACE_DATA found = {.cbSize = sizeof(found)};
    BOOL more = TRUE;
    for (DWORD i = 0; more && SetupDiEnumDeviceInterfaces(set, NULL, class, i, &found); ++i) {
        union {
            SP_DEVICE_INTERFACE_DETAIL_DATA_W detail;
            BYTE bytes[1024];
        } data;
        data.detail.cbSize = sizeof(data.detail);
        if (SetupDiGetDeviceInterfaceDetailW(set, &found, &data.detail, sizeof(data), NULL, NULL))
            more = use(data.detail.DevicePath, arg);
    }
    SetupDiDestroyDeviceInfoList(set);
}

// --- The GameCube adapter

static volatile LONG adapter;

// Loaded when first needed: without it the game must still start.
static struct {
    __typeof__(WinUsb_Initialize) *initialize;
    __typeof__(WinUsb_Free) *free;
    __typeof__(WinUsb_QueryPipe) *query;
    __typeof__(WinUsb_SetPipePolicy) *policy;
    __typeof__(WinUsb_ReadPipe) *read;
    __typeof__(WinUsb_WritePipe) *write;
} usb;

static BOOL load_winusb(void) {
    HMODULE library = LoadLibraryExW(L"winusb.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
        return FALSE;
    usb.initialize = (void *)GetProcAddress(library, "WinUsb_Initialize");
    usb.free = (void *)GetProcAddress(library, "WinUsb_Free");
    usb.query = (void *)GetProcAddress(library, "WinUsb_QueryPipe");
    usb.policy = (void *)GetProcAddress(library, "WinUsb_SetPipePolicy");
    usb.read = (void *)GetProcAddress(library, "WinUsb_ReadPipe");
    usb.write = (void *)GetProcAddress(library, "WinUsb_WritePipe");
    return usb.initialize && usb.free && usb.query && usb.policy && usb.read && usb.write;
}

typedef struct {
    HANDLE file;
    DWORD error; // Why it didn't open. Going on with the list loses it.
} Opened;

static BOOL open_path(const WCHAR *path, void *arg) {
    Opened *opened = arg;
    opened->file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (opened->file != INVALID_HANDLE_VALUE)
        return FALSE;
    opened->error = GetLastError();
    return TRUE;
}

// The adapter's WinUSB interface. Its driver's setup chose the interface class, so ask the device.
static HANDLE open_adapter(void) {
    LONG state = ADAPTER_NONE;
    HANDLE file = INVALID_HANDLE_VALUE;
    HDEVINFO set = SetupDiGetClassDevsW(NULL, L"USB", NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
        return file;
    SP_DEVINFO_DATA device = {.cbSize = sizeof(device)};
    for (DWORD i = 0; file == INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(set, i, &device); ++i) {
        static const WCHAR ours[] = L"USB\\VID_057E&PID_0337\\";
        WCHAR id[256];
        if (!SetupDiGetDeviceInstanceIdW(set, &device, id, ARRAYSIZE(id), NULL) ||
            _wcsnicmp(id, ours, ARRAYSIZE(ours) - 1))
            continue;
        state = ADAPTER_NO_DRIVER;
        HKEY key = SetupDiOpenDevRegKey(set, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE)
            continue;
        WCHAR text[64] = L"";
        // One GUID, or a list where the first will do.
        static const WCHAR *const values[] = {L"DeviceInterfaceGUIDs", L"DeviceInterfaceGUID"};
        for (int v = 0; v < 2 && !text[0]; ++v) {
            WCHAR read[256] = L"";
            DWORD size = sizeof(read) - 2 * sizeof(WCHAR);
            if (RegQueryValueExW(key, values[v], NULL, NULL, (BYTE *)read, &size) == ERROR_SUCCESS)
                wcsncpy(text, read, ARRAYSIZE(text) - 1);
        }
        RegCloseKey(key);
        GUID class;
        if (CLSIDFromString(text, &class) != S_OK)
            continue;
        Opened opened = {.file = INVALID_HANDLE_VALUE};
        each_interface(&class, id, open_path, &opened);
        if (opened.file != INVALID_HANDLE_VALUE)
            file = opened.file;
        else if (opened.error == ERROR_ACCESS_DENIED || opened.error == ERROR_SHARING_VIOLATION)
            state = ADAPTER_BUSY;
    }
    SetupDiDestroyDeviceInfoList(set);
    if (file == INVALID_HANDLE_VALUE)
        adapter = state;
    return file;
}

static void read_adapter(HANDLE file) {
    WINUSB_INTERFACE_HANDLE device;
    if (!usb.initialize(file, &device)) {
        adapter = GetLastError() == ERROR_ACCESS_DENIED ? ADAPTER_BUSY : ADAPTER_NO_DRIVER;
        return;
    }
    UCHAR in = 0, out = 0;
    WINUSB_PIPE_INFORMATION pipe;
    for (UCHAR i = 0; usb.query(device, 0, i, &pipe); ++i) {
        if (pipe.PipeType != UsbdPipeTypeInterrupt)
            continue;
        if (USB_ENDPOINT_DIRECTION_IN(pipe.PipeId))
            in = pipe.PipeId;
        else
            out = pipe.PipeId;
    }
    ULONG timeout = 500;
    BYTE start = 0x13, report[ADAPTER_REPORT];
    DWORD size = 0;
    if (in && out && usb.policy(device, in, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout) &&
        usb.policy(device, out, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout) &&
        usb.write(device, out, &start, 1, &size, NULL)) {
        AdapterOrigin origin[SLOTS] = {0};
        // Exactly one report at a time: a bigger read can take two and overflow.
        while (usb.read(device, in, report, sizeof(report), &size, NULL)) {
            adapter = ADAPTER_READY;
            for (int port = 0; port < SLOTS; ++port) {
                Pad pad;
                BOOL here = decode_adapter_origin(report, size, port, &origin[port], &pad);
                publish(SLOTS + port, here, &pad);
            }
        }
    }
    usb.free(device);
    adapter = ADAPTER_NONE;
    for (int port = 0; port < SLOTS; ++port)
        publish(SLOTS + port, FALSE, NULL);
}

static DWORD WINAPI adapter_thread(void *unused) {
    (void)unused;
    // Direct WinUSB access is Windows-only; under Wine wineusb.sys is disabled and Linux players
    // use gc2sdl, which presents XInput controllers.
    if (on_wine())
        return 0;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    if (!load_winusb())
        return 0;
    for (;; Sleep(1000)) {
        if (!InterlockedExchange(&wanted[0], FALSE))
            continue;
        HANDLE file = open_adapter();
        if (file != INVALID_HANDLE_VALUE) {
            read_adapter(file);
            CloseHandle(file);
        }
    }
}

// --- PlayStation controllers

typedef struct {
    WCHAR path[260];
    WORD product;
    DWORD length;
} Sony;

static struct {
    Sony sony;
    HANDLE file;
    volatile LONG open;
} reading[SLOTS];

static DWORD WINAPI sony_reader(void *arg) {
    int slot = (int)(INT_PTR)arg;
    Sony *sony = &reading[slot].sony;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    // Cap the HID input queue (Windows defaults to 32 reports) and drop startup backlog.
    HidD_SetNumInputBuffers(reading[slot].file, 4);
    HidD_FlushQueue(reading[slot].file);
    BYTE report[1024];
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    while (event) {
        OVERLAPPED wait = {.hEvent = event};
        DWORD size = 0;
        if (!ReadFile(reading[slot].file, report, sony->length, NULL, &wait) &&
            GetLastError() != ERROR_IO_PENDING)
            break;
        if (!GetOverlappedResult(reading[slot].file, &wait, &size, TRUE))
            break;
        Pad pad;
        if (size && decode_playstation(sony->product, sony->length, report, size, &pad))
            publish(2 * SLOTS + slot, TRUE, &pad);
    }
    publish(2 * SLOTS + slot, FALSE, NULL);
    if (event)
        CloseHandle(event);
    CloseHandle(reading[slot].file);
    InterlockedExchange(&reading[slot].open, FALSE);
    return 0;
}

typedef struct {
    Sony list[16];
    int count;
} SonyList;

static BOOL add_sony(const WCHAR *path, void *arg) {
    SonyList *found = arg;
    // Windows marks the HID side of an XInput controller with IG_, which is how one made from a
    // PlayStation controller looks.
    if (wcslen(path) >= ARRAYSIZE(found->list[0].path) || wcsstr(path, L"IG_") || wcsstr(path, L"ig_"))
        return TRUE;
    HANDLE file = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return TRUE;
    HIDD_ATTRIBUTES what = {.Size = sizeof(what)};
    PHIDP_PREPARSED_DATA data;
    if (HidD_GetAttributes(file, &what) && is_playstation(what.VendorID, what.ProductID) &&
        HidD_GetPreparsedData(file, &data)) {
        HIDP_CAPS caps;
        if (HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS && caps.UsagePage == 1 &&
            (caps.Usage == 4 || caps.Usage == 5) && caps.InputReportByteLength <= 1024 &&
            is_playstation_report_length(caps.InputReportByteLength)) {
            Sony *sony = &found->list[found->count++];
            wcscpy(sony->path, path);
            sony->product = what.ProductID;
            sony->length = caps.InputReportByteLength;
        }
        HidD_FreePreparsedData(data);
    }
    CloseHandle(file);
    return found->count < (int)ARRAYSIZE(found->list);
}

static int by_path(const void *a, const void *b) {
    return _wcsicmp(((const Sony *)a)->path, ((const Sony *)b)->path);
}

// The slot a controller had, or -1.
static int remembered_slot(const WCHAR *path) {
    for (int s = 0; s < SLOTS; ++s)
        if (!_wcsicmp(reading[s].sony.path, path))
            return s;
    return -1;
}

static int free_slot(void) {
    for (int s = 0; s < SLOTS; ++s)
        if (!reading[s].open)
            return s;
    return -1;
}

static void open_sony(int slot, const Sony *sony) {
    HANDLE file = CreateFileW(sony->path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    reading[slot].sony = *sony;
    reading[slot].file = file;
    reading[slot].open = TRUE;
    HANDLE thread = CreateThread(NULL, 0, sony_reader, (void *)(INT_PTR)slot, 0, NULL);
    if (thread) {
        CloseHandle(thread);
    } else {
        CloseHandle(file);
        reading[slot].open = FALSE;
    }
}

// In path order, so the launcher and the game number the same controllers alike.
static void find_sony(void) {
    static SonyList found;
    found.count = 0;
    GUID hid;
    HidD_GetHidGuid(&hid);
    each_interface(&hid, NULL, add_sony, &found);
    qsort(found.list, (size_t)found.count, sizeof(found.list[0]), by_path);
    // Ones that come back get the slot they had, even if both dropped.
    for (int i = 0; i < found.count; ++i) {
        int slot = remembered_slot(found.list[i].path);
        if (slot >= 0 && !reading[slot].open)
            open_sony(slot, &found.list[i]);
    }
    // The rest take the first free slot, used before or not: a controller that comes back by cable
    // or on another port has a new path, and its player's binding still names the old slot.
    for (int i = 0; i < found.count; ++i) {
        int slot = remembered_slot(found.list[i].path) < 0 ? free_slot() : -1;
        if (slot >= 0)
            open_sony(slot, &found.list[i]);
    }
}

static DWORD WINAPI sony_thread(void *unused) {
    (void)unused;
    for (;; Sleep(1000))
        if (InterlockedExchange(&wanted[1], FALSE))
            find_sony();
}

// --- Reading -------------------------------------------------------------------------------------

void device_clear_latch(BYTE device) {
    if (device < DEV_XINPUT || device > DEV_LAST)
        return;
    int slot = device - DEV_XINPUT;
    AcquireSRWLockExclusive(&latest_lock);
    pad_latch_clear(&latest[slot]);
    ReleaseSRWLockExclusive(&latest_lock);
}

BOOL device_read(BYTE device, Pad *pad) {
    memset(pad, 0, sizeof(*pad));
    if (device < DEV_XINPUT || device > DEV_LAST)
        return FALSE;
    int slot = device - DEV_XINPUT;
    if (device < DEV_GAMECUBE) {
        InitOnceExecuteOnce(&xinput_thread_once, start_xinput_thread, NULL, NULL);
        LONG bit = 1L << slot;
        if (!(InterlockedOr(&xinput_wanted, bit) & bit) && xinput_wake)
            SetEvent(xinput_wake);
        // When already connected, take a non-blocking fresh read right at sample time so the
        // background tap-catching thread never adds polling delay. Disconnected slots are polled
        // only on xinput_thread so empty or unplugged XInput slots never stall the game thread.
        if (slot_connected(slot))
            poll_xinput_slot(slot, TRUE);
        return consume(slot, pad);
    }
    BOOL connected = consume(slot, pad);
    if (!connected) {
        int family = (slot - SLOTS) / SLOTS;
        static LONG started[2];
        InterlockedExchange(&wanted[family], TRUE);
        if (!InterlockedExchange(&started[family], TRUE)) {
            HANDLE thread = CreateThread(NULL, 0, family ? sony_thread : adapter_thread, NULL, 0, NULL);
            if (thread)
                CloseHandle(thread);
        }
    }
    return connected;
}

AdapterState adapter_state(void) {
    return (AdapterState)adapter;
}

void device_identify(BYTE device, WORD *vendor, WORD *product) {
    *vendor = *product = 0;
    if (device < DEV_XINPUT || device >= DEV_GAMECUBE)
        return;
    // XInput's public API doesn't say what a controller is. The newer library has it by number only.
    InitOnceExecuteOnce(&xinput_api_once, load_xinput_api, NULL, NULL);
    CapabilitiesEx found;
    memset(&found, 0, sizeof(found));
    if (xinput_get_caps_ex && xinput_get_caps_ex(1, device - DEV_XINPUT, 0, &found) == ERROR_SUCCESS) {
        *vendor = found.vendor;
        *product = found.product;
    }
}
