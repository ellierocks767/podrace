// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
#include "hooks.c"

static void test_math(void) {
    WORD control = 0x0b7f;
    DWORD sse = 0xdfc0;
    __asm__ volatile("fldcw %0" : : "m"(control));
    __asm__ volatile("ldmxcsr %0" : : "m"(sse));
    pin_fpu();
    __asm__ volatile("fnstcw %0" : "=m"(control));
    __asm__ volatile("stmxcsr %0" : "=m"(sse));
    assert((control & 0x0f3f) == 0x003f && (sse & 0xffc0) == 0x1f80);

    static float table[32768];
    fill_table(table);
    // FNV over the words of sin(double(float(i * float(pi / 16384)))),
    // rounded to float. Includes the sign and low bits at every quadrant.
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < ARRAYSIZE(table); ++i) {
        uint32_t bits;
        memcpy(&bits, table + i, sizeof(bits));
        hash = (hash ^ bits) * 16777619u;
    }
    assert(hash == 0xa75b310b);
    float matrix[16];
    double tangent = perspective(matrix, 1.0f, 0.75f, 1, 2);
    assert(tangent > 0.54630248984 && tangent < 0.54630248985);
    assert(matrix[5] == 1.8304877f && matrix[0] == 0.75f * matrix[5]);
    assert(matrix[10] == 2 && matrix[11] == 1 && matrix[14] == -2 && matrix[15] == 0);
}

int main(void) {
    test_math();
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
