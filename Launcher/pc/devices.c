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

static SHORT axis(BYTE value, int range, BOOL up_is_low) {
    int offset = (up_is_low ? 128 - value : value - 128) * 32767 / range;
    return (SHORT)(offset < -32767 ? -32767 : offset > 32767 ? 32767 : offset);
}

BOOL decode_adapter(const BYTE *report, DWORD size, int port, Pad *pad) {
    if (size != ADAPTER_REPORT || report[0] != 0x21)
        return FALSE;
    const BYTE *p = report + 1 + 9 * port;
    if (!(p[0] & 0x30))
        return FALSE;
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
    pad->axis[0] = axis(p[3], 89, FALSE);
    pad->axis[1] = axis(p[4], 89, FALSE);
    pad->axis[2] = axis(p[5], 80, FALSE);
    pad->axis[3] = axis(p[6], 80, FALSE);
    return TRUE;
}

static BOOL dualsense(DWORD product) {
    return product == 0x0ce6 || product == 0x0df2;
}

BOOL is_playstation(DWORD vendor, DWORD product) {
    // DualSense, DualSense Edge, both DualShock 4s and its USB adaptor.
    return vendor == 0x054c && (dualsense(product) || product == 0x05c4 || product == 0x09cc ||
                                product == 0x0ba0);
}

BOOL is_playstation_report_length(WORD product, DWORD length) {
    // Raw Sony HID descriptors: 64 bytes on USB/dongle, 78 on Bluetooth, and 547 on DS4 Bluetooth.
    // Rejects Wine's shorter synthetic evdev/SDL HID reports so they aren't parsed as raw Sony bytes.
    return length == 64 || length == 78 || (!dualsense(product) && length == 547);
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
              is_playstation_report_length(what.ProductID, caps.InputReportByteLength);
    HidD_FreePreparsedData(data);
    return ok;
}

BOOL decode_playstation(WORD product, DWORD length, const BYTE *report, DWORD size, Pad *pad) {
    if (!is_playstation_report_length(product, length))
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

// The GameCube ports, then the PlayStation controllers.
static struct {
    BOOL connected;
    Pad pad;
} latest[2 * SLOTS];
static SRWLOCK latest_lock = SRWLOCK_INIT;
// A read found nothing in this family, so its thread should look again.
static volatile LONG wanted[2];

static void publish(int slot, BOOL connected, const Pad *pad) {
    AcquireSRWLockExclusive(&latest_lock);
    latest[slot].connected = connected;
    if (connected)
        latest[slot].pad = *pad;
    ReleaseSRWLockExclusive(&latest_lock);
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

static BOOL open_path(const WCHAR *path, void *file) {
    *(HANDLE *)file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                  OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    return *(HANDLE *)file == INVALID_HANDLE_VALUE;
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
        HANDLE opened = INVALID_HANDLE_VALUE;
        each_interface(&class, id, open_path, &opened);
        DWORD error = GetLastError();
        if (opened != INVALID_HANDLE_VALUE)
            file = opened;
        else if (error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION)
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
        // Exactly one report at a time: a bigger read can take two and overflow.
        while (usb.read(device, in, report, sizeof(report), &size, NULL)) {
            adapter = ADAPTER_READY;
            for (int port = 0; port < SLOTS; ++port) {
                Pad pad;
                BOOL here = decode_adapter(report, size, port, &pad);
                publish(port, here, &pad);
            }
        }
    }
    usb.free(device);
    adapter = ADAPTER_NONE;
    for (int port = 0; port < SLOTS; ++port)
        publish(port, FALSE, NULL);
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
    BYTE report[1024];
    OVERLAPPED wait = {.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL)};
    DWORD size;
    while (wait.hEvent &&
           (ReadFile(reading[slot].file, report, sony->length, NULL, &wait) || GetLastError() == ERROR_IO_PENDING) &&
           GetOverlappedResult(reading[slot].file, &wait, &size, TRUE)) {
        Pad pad;
        if (size && decode_playstation(sony->product, sony->length, report, size, &pad))
            publish(SLOTS + slot, TRUE, &pad);
    }
    publish(SLOTS + slot, FALSE, NULL);
    if (wait.hEvent)
        CloseHandle(wait.hEvent);
    CloseHandle(reading[slot].file);
    reading[slot].open = FALSE;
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
            is_playstation_report_length(what.ProductID, caps.InputReportByteLength)) {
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

// In path order, so the launcher and the game number the same controllers alike.
static void find_sony(void) {
    static SonyList found;
    found.count = 0;
    GUID hid;
    HidD_GetHidGuid(&hid);
    each_interface(&hid, NULL, add_sony, &found);
    qsort(found.list, (size_t)found.count, sizeof(found.list[0]), by_path);
    for (int i = 0; i < found.count; ++i) {
        int slot = -1;
        for (int s = SLOTS - 1; s >= 0; --s) {
            if (!reading[s].open)
                slot = s;
            else if (!_wcsicmp(reading[s].sony.path, found.list[i].path)) {
                slot = -1;
                break;
            }
        }
        if (slot < 0)
            continue;
        HANDLE file = CreateFileW(found.list[i].path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                  OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (file == INVALID_HANDLE_VALUE)
            continue;
        reading[slot].sony = found.list[i];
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
}

static DWORD WINAPI sony_thread(void *unused) {
    (void)unused;
    for (;; Sleep(1000))
        if (InterlockedExchange(&wanted[1], FALSE))
            find_sony();
}

// --- Reading -------------------------------------------------------------------------------------

BOOL device_read(BYTE device, Pad *pad) {
    memset(pad, 0, sizeof(*pad));
    if (device < DEV_XINPUT || device > DEV_LAST)
        return FALSE;
    if (device < DEV_GAMECUBE) {
        XINPUT_STATE state;
        if (XInputGetState(device - DEV_XINPUT, &state) != ERROR_SUCCESS)
            return FALSE;
        const XINPUT_GAMEPAD *g = &state.Gamepad;
        pad->buttons = g->wButtons | (g->bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? LEFT_TRIGGER : 0) |
                       (g->bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? RIGHT_TRIGGER : 0);
        const SHORT axes[4] = {g->sThumbLX, g->sThumbLY, g->sThumbRX, g->sThumbRY};
        memcpy(pad->axis, axes, sizeof(axes));
        return TRUE;
    }
    int slot = device - DEV_GAMECUBE, family = slot / SLOTS;
    AcquireSRWLockShared(&latest_lock);
    BOOL connected = latest[slot].connected;
    if (connected)
        *pad = latest[slot].pad;
    ReleaseSRWLockShared(&latest_lock);
    if (!connected) {
        static LONG started[2];
        wanted[family] = TRUE;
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

typedef struct {
    XINPUT_CAPABILITIES base;
    WORD vendor, product, version, reserved;
    DWORD more[2];
} CapabilitiesEx;

void device_identify(BYTE device, WORD *vendor, WORD *product) {
    *vendor = *product = 0;
    if (device < DEV_XINPUT || device >= DEV_GAMECUBE)
        return;
    // XInput's public API doesn't say what a controller is. The newer library has it by number only.
    static DWORD(WINAPI * get)(DWORD, DWORD, DWORD, CapabilitiesEx *);
    static BOOL looked;
    if (!looked) {
        looked = TRUE;
        HMODULE library = LoadLibraryExW(L"xinput1_4.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (library)
            get = (void *)GetProcAddress(library, MAKEINTRESOURCEA(108));
    }
    CapabilitiesEx found;
    memset(&found, 0, sizeof(found));
    if (get && get(1, device - DEV_XINPUT, 0, &found) == ERROR_SUCCESS) {
        *vendor = found.vendor;
        *product = found.product;
    }
}
