// SPDX-License-Identifier: GPL-2.0-or-later
// `podrace-pc.exe --pads`: tells the launcher's controls page which controllers the game can read
// and what is held on them, through the same code (and on Linux the same Wine) as the game.
//
//   pad 1 045e 0b13 00001000   a device (devices.h), its vendor, product and held codes
//   gone 1
//   adapter ready              or none, driver (it needs WinUSB) or busy
//   others<TAB>name<TAB>name   controllers Windows sees but the game can't read
//   ready                      every device has been looked for once
#include "devices.h"

#include <hidsdi.h>
#include <stdio.h>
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
        // Skip only PlayStation devices with raw Sony HID reports that devices.c reads directly.
        if (is_playstation_hid(file)) {
            CloseHandle(file);
            return;
        }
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
    BOOL connected[DEV_LAST + 1] = {0};
    DWORD held[DEV_LAST + 1] = {0};
    WORD vendor[DEV_LAST + 1] = {0}, product[DEV_LAST + 1] = {0};
    AdapterState adapter = ADAPTER_NONE;
    for (DWORD tick = 0;; ++tick) {
        for (BYTE device = DEV_XINPUT; device <= DEV_LAST; ++device) {
            // Asking XInput for a controller that isn't there is slow: one empty slot at a time.
            if (tick && device < DEV_GAMECUBE && !connected[device] &&
                tick % 128 != (DWORD)(device - DEV_XINPUT) * 32)
                continue;
            Pad pad;
            BOOL here = device_read(device, &pad);
            DWORD bits = pad_bits(&pad);
            if (here && !connected[device])
                device_identify(device, &vendor[device], &product[device]);
            if (here && (!connected[device] || bits != held[device]))
                printf("pad %u %04x %04x %08lx\n", device, vendor[device], product[device], bits);
            else if (!here && connected[device])
                printf("gone %u\n", device);
            connected[device] = here;
            held[device] = bits;
        }
        if (adapter != adapter_state()) {
            static const char *const names[] = {"none", "ready", "driver", "busy"};
            adapter = adapter_state();
            printf("adapter %s\n", names[adapter]);
        }
        if (tick % 256 == 0)
            list_others();
        // The other threads' first look takes a moment.
        if (tick == 40)
            puts("ready");
        if (fflush(stdout))
            return 0;
        Sleep(8);
    }
}
