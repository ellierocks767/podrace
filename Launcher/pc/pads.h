// SPDX-License-Identifier: GPL-2.0-or-later
// How a controller's state becomes button codes. The game and the launcher's controls page share
// it, so a button the launcher shows is one the game reads.
#ifndef PODRACE_PADS_H
#define PODRACE_PADS_H
#include <windows.h>
#include <xinput.h>

// 0 to 15 are XInput's own button bits, 16 to 19 the left stick, 20 and 21 the triggers and
// 22 to 25 the right stick (left, right, up, down).
enum { PAD_CODES = 26 };

static DWORD stick_bits(SHORT x, SHORT y, SHORT dead) {
    return (x < -dead ? 1u : 0) | (x > dead ? 2u : 0) | (y > dead ? 4u : 0) | (y < -dead ? 8u : 0);
}

static DWORD buttons(XINPUT_GAMEPAD pad) {
    return pad.wButtons |
           stick_bits(pad.sThumbLX, pad.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) << 16 |
           (pad.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? 1u << 20 : 0) |
           (pad.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? 1u << 21 : 0) |
           stick_bits(pad.sThumbRX, pad.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) << 22;
}
#endif
