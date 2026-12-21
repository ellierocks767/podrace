// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
#include "hooks.c"

int main(void) {
    assert(!parse_input("00"));
    assert(!parse_input("00414457534a4b4c491b05101112130c0e0d0f04"));
    assert(!parse_input("00414457534a4b4c491b01141112130c0e0d0f04"));
    assert(parse_input("00414457534a4b4c491b01101112130c0e0d0f04"));

    BYTE keys[256] = {0};
    keys['D'] = keys['K'] = 0x80;
    XINPUT_GAMEPAD pad = {.wButtons = XINPUT_GAMEPAD_X, .sThumbLX = 30000};
    WORD expected = (1 << RIGHT) | (1 << ATTACK);
    assert(actions(&players[0], 0, keys) == expected);
    assert(actions(&players[1], buttons(pad), keys) == expected);
    assert(actions(&players[1], 0, keys) == 0);

    keys['A'] = 0x80;
    pad.sThumbLX = XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE;
    assert(actions(&players[0], buttons(pad), keys) == (1 << ATTACK));
    assert(actions(&players[1], buttons(pad), keys) == (1 << ATTACK));
    return 0;
}
