// SPDX-License-Identifier: GPL-2.0-or-later
// `podrace-pc.exe --pads`: tells the launcher's controls page which controllers the game can read
// and what is held on them, through the same XInput (and on Linux the same Wine) as the game.
//
//   pad 1 045e 0b13 00001000   a controller's slot, vendor, product and held codes (pads.h)
//   gone 1
//   others<TAB>name<TAB>name   controllers Windows sees but XInput, so the game, does not
//   ready                      every slot has been looked at once
#include "pads.h"
#include <hidsdi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The launcher holds the other end of stdin, so this ends with it even if it crashes.
static DWORD WINAPI launcher_gone(void *unused) {
    (void)unused;
    char byte;
    DWORD size;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), &byte, 1, &size, NULL) && size) {
    }
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

typedef struct {
    XINPUT_CAPABILITIES base;
    WORD vendor, product, version, reserved;
    DWORD more[2];
} CapabilitiesEx;
typedef DWORD(WINAPI *GetCapabilitiesEx)(DWORD, DWORD, DWORD, CapabilitiesEx *);

// XInput's public API doesn't say what a controller is. The newer library has it by number only.
static void identify(DWORD slot, WORD *vendor, WORD *product) {
    static GetCapabilitiesEx get;
    static BOOL looked;
    if (!looked) {
        looked = TRUE;
        HMODULE library = LoadLibraryExW(L"xinput1_4.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (library)
            get = (GetCapabilitiesEx)(void *)GetProcAddress(library, MAKEINTRESOURCEA(108));
    }
    CapabilitiesEx found;
    memset(&found, 0, sizeof(found));
    if (get && get(1, slot, 0, &found) == ERROR_SUCCESS) {
        *vendor = found.vendor;
        *product = found.product;
    }
}

static void add_other(RAWINPUTDEVICELIST device, char *line, size_t size) {
    RID_DEVICE_INFO info = {.cbSize = sizeof(info)};
    UINT length = sizeof(info);
    if (device.dwType != RIM_TYPEHID ||
        GetRawInputDeviceInfoW(device.hDevice, RIDI_DEVICEINFO, &info, &length) == (UINT)-1 ||
        info.hid.usUsagePage != 1 || (info.hid.usUsage != 4 && info.hid.usUsage != 5))
        return;
    WCHAR path[512], name[127] = L"";
    length = ARRAYSIZE(path);
    // Windows marks the HID side of an XInput controller with IG_.
    if (GetRawInputDeviceInfoW(device.hDevice, RIDI_DEVICENAME, path, &length) == (UINT)-1 ||
        wcsstr(path, L"IG_") || wcsstr(path, L"ig_"))
        return;
    HANDLE file = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        if (!HidD_GetProductString(file, name, sizeof(name)))
            name[0] = 0;
        CloseHandle(file);
    }
    name[ARRAYSIZE(name) - 1] = 0;
    for (WCHAR *c = name; *c; ++c)
        if (*c < L' ')
            *c = L' ';
    char text[400];
    if (!WideCharToMultiByte(CP_UTF8, 0, name[0] ? name : L"Controller", -1, text, sizeof(text), NULL, NULL))
        return;
    if (strlen(line) + strlen(text) + 2 < size) {
        strcat(line, "\t");
        strcat(line, text);
    }
}

static void list_others(void) {
    static char last[4096] = "others";
    char line[4096] = "others";
    RAWINPUTDEVICELIST devices[128];
    UINT count = ARRAYSIZE(devices);
    UINT found = GetRawInputDeviceList(devices, &count, sizeof(devices[0]));
    if (found == (UINT)-1)
        return;
    for (UINT i = 0; i < found; ++i)
        add_other(devices[i], line, sizeof(line));
    if (strcmp(line, last)) {
        strcpy(last, line);
        puts(line);
    }
}

int watch_pads(void) {
    HANDLE thread = CreateThread(NULL, 0, launcher_gone, NULL, 0, NULL);
    if (!thread)
        return 1;
    CloseHandle(thread);
    BOOL connected[XUSER_MAX_COUNT] = {0};
    DWORD held[XUSER_MAX_COUNT] = {0};
    WORD vendor[XUSER_MAX_COUNT] = {0}, product[XUSER_MAX_COUNT] = {0};
    for (DWORD tick = 0;; ++tick) {
        for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
            // Looking for a controller that isn't there is slow: one empty slot at a time.
            if (tick && !connected[slot] && tick % 128 != slot * 32)
                continue;
            XINPUT_STATE state;
            BOOL here = XInputGetState(slot, &state) == ERROR_SUCCESS;
            DWORD bits = here ? buttons(state.Gamepad) : 0;
            if (here && !connected[slot]) {
                vendor[slot] = product[slot] = 0;
                identify(slot, &vendor[slot], &product[slot]);
            }
            if (here && (!connected[slot] || bits != held[slot]))
                printf("pad %lu %04x %04x %08lx\n", slot + 1, vendor[slot], product[slot], bits);
            else if (!here && connected[slot])
                printf("gone %lu\n", slot + 1);
            connected[slot] = here;
            held[slot] = bits;
        }
        if (tick % 256 == 0)
            list_others();
        if (!tick)
            puts("ready");
        if (fflush(stdout))
            return 0;
        Sleep(8);
    }
}
