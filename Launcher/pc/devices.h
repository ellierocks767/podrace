// SPDX-License-Identifier: GPL-2.0-or-later
// The controllers Podrace reads for the PC game: XInput's, a GameCube adapter's (Wii U mode, on
// WinUSB) and PlayStation's. The game and the launcher's controls page share them, so a button
// the launcher shows is one the game reads.
#ifndef PODRACE_DEVICES_H
#define PODRACE_DEVICES_H
#include <windows.h>
#include <xinput.h>

// Device numbers, as the launcher saves them (0 is the keyboard).
enum { DEV_XINPUT = 1, DEV_GAMECUBE = 5, DEV_PLAYSTATION = 9, DEV_LAST = 12 };

// Button codes: 0 to 15 are XInput's own bits, 16 to 19 the left stick, 20 and 21 the triggers and
// 22 to 25 the right stick (left, right, up, down).
enum { CODE_LEFT_STICK = 16, CODE_LEFT_TRIGGER = 20, CODE_RIGHT_TRIGGER, CODE_RIGHT_STICK, PAD_CODES = 26 };

typedef struct {
    DWORD buttons; // Codes 0 to 15, 20 and 21.
    SHORT axis[4]; // Left x and y, right x and y. Right and up are positive.
} Pad;

// Every code held, sticks included.
DWORD pad_bits(const Pad *pad);

// Reads a device's latest state, or returns FALSE while it isn't connected. The first read of a
// GameCube or PlayStation controller starts a thread that watches for them.
BOOL device_read(BYTE device, Pad *pad);

// What the controller is, where XInput can say.
void device_identify(BYTE device, WORD *vendor, WORD *product);
BOOL is_playstation(DWORD vendor, DWORD product);
BOOL is_playstation_report_length(WORD product, DWORD length);
BOOL is_playstation_hid(HANDLE file);

typedef enum { ADAPTER_NONE, ADAPTER_READY, ADAPTER_NO_DRIVER, ADAPTER_BUSY } AdapterState;
AdapterState adapter_state(void);

// Report decoding, separate for its tests. `length` is the size the device declares for reports.
enum { ADAPTER_REPORT = 37 };
BOOL decode_adapter(const BYTE *report, DWORD size, int port, Pad *pad);
BOOL decode_playstation(WORD product, DWORD length, const BYTE *report, DWORD size, Pad *pad);
#endif
