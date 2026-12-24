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

static void test_stock_timing(void) {
    SetEnvironmentVariableW(L"PODRACE_PC_LINK", NULL);
    SetEnvironmentVariableW(L"PODRACE_PC_REPLAY", NULL);
    SetEnvironmentVariableW(L"PODRACE_PC_STOCK", L"0");
    assert(!stock_timing());
    SetEnvironmentVariableW(L"PODRACE_PC_STOCK", L"1");
    assert(stock_timing());
    SetEnvironmentVariableW(L"PODRACE_PC_LINK", L"1");
    assert(!stock_timing());
    SetEnvironmentVariableW(L"PODRACE_PC_LINK", L"0");
    assert(stock_timing());
    SetEnvironmentVariableW(L"PODRACE_PC_REPLAY", L"run.podrace-pc");
    assert(!stock_timing());
    SetEnvironmentVariableW(L"PODRACE_PC_REPLAY", NULL);
    SetEnvironmentVariableW(L"PODRACE_PC_LINK", NULL);
    SetEnvironmentVariableW(L"PODRACE_PC_STOCK", NULL);
}

static void test_words(void) {
    for (int x = -STICK_STEPS; x <= STICK_STEPS; ++x)
        for (int y = -STICK_STEPS; y <= STICK_STEPS; ++y) {
            WORD word = pad_direction(x, y) | PAD_BUTTONS;
            int back[2] = {99, 99};
            assert(pad_valid(word));
            if (x % STICK_STEPS || y % STICK_STEPS)
                assert(pad_stick(word, &back[0], &back[1]) && back[0] == x && back[1] == y);
            else
                assert(!pad_stick(word, &back[0], &back[1]) && word < 512);
        }
    assert(pad_direction(STICK_STEPS, -STICK_STEPS) == (1 << RIGHT | 1 << UP));
    assert(!pad_valid(0xfe0f));
}

static void test_sticks(void) {
    // Every angle runs at full tilt, on a new stick and on a worn one, and keeps its heading.
    for (int degrees = 0; degrees < 360; ++degrees)
        for (int reach = 92; reach <= 100; reach += 8) {
            double angle = degrees * 3.14159265358979 / 180, size = 32767 * reach / 100.0;
            SHORT axis[2] = {(SHORT)(cos(angle) * size), (SHORT)(sin(angle) * size)};
            float steps[2];
            shape_stick(axis, steps);
            float larger = fmaxf(fabsf(steps[0]), fabsf(steps[1]));
            assert(fabsf(larger - STICK_STEPS) < 0.01f);
            assert(cos(atan2(steps[1], steps[0]) - angle) > 0.9999);
        }
    float steps[2];
    shape_stick((SHORT[2]){5000, -5000}, steps);
    assert(!steps[0] && !steps[1]);

    // Half tilt stays a walk at every angle: below the game's 80%, above its dead zone.
    shape_stick((SHORT[2]){11585, 11585}, steps);
    assert(steps[0] > 0.5f * STICK_STEPS && steps[0] < 0.6f * STICK_STEPS);

    const Bindings stick = {5, {16, 17, 18, 19}}, dpad = {5, {2, 3, 0, 1}}, flipped = {5, {23, 22, 25, 24}};
    int before[2] = {0}, x, y;
    Pad pad = {.axis = {23170, 23170}};
    assert(stick_direction(&stick, &pad, pad_bits(&pad), before) == (1 << RIGHT | 1 << UP));
    pad = (Pad){.axis = {32767, 9000}};
    WORD word = stick_direction(&stick, &pad, pad_bits(&pad), before);
    assert(pad_stick(word, &x, &y) && x == STICK_STEPS && y == -6);
    // Noise doesn't change it, letting go does.
    pad.axis[1] += 500;
    assert(stick_direction(&stick, &pad, pad_bits(&pad), before) == word);
    pad = (Pad){0};
    assert(!stick_direction(&stick, &pad, 0, before));
    pad = (Pad){.buttons = XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_DOWN};
    assert(stick_direction(&dpad, &pad, pad_bits(&pad), before) == (1 << LEFT | 1 << DOWN));
    pad = (Pad){.axis = {0, 0, 32767, 0}};
    assert(stick_direction(&flipped, &pad, pad_bits(&pad), before) == 1 << LEFT);
}

// The game's walk or run choice at 0x414bd6 and 0x414d10, from the stick's bytes.
static int game_speed(int x, int y) {
    double ax = fabs(x - 127.5), ay = fabs(y - 127.5);
    if (ax * ax + ay * ay < 1806.25)
        return 0;
    double larger = (ax > ay ? ax : ay) / 127.5;
    return larger < 0.2 ? 0 : larger < 0.5 ? 1 : larger < 0.8 ? 2 : 3;
}

static int byte_for(int step) {
    return 128 + step * (step < 0 ? 128 : 127) / STICK_STEPS;
}

static void test_game_bytes(void) {
    assert(byte_for(-STICK_STEPS) == 0 && byte_for(STICK_STEPS) == 255 && byte_for(0) == 128);
    int walked = 0;
    for (int degrees = 0; degrees < 360; ++degrees) {
        double angle = degrees * 3.14159265358979 / 180;
        // What the game does with a round stick, and with this one's shape.
        walked += game_speed(128 + (int)(127 * cos(angle)), 128 + (int)(127 * sin(angle))) != 3;
        for (int tilt = 40; tilt <= 100; tilt += 10) {
            SHORT axis[2] = {(SHORT)(327.67 * tilt * cos(angle)), (SHORT)(327.67 * tilt * sin(angle))};
            float steps[2];
            shape_stick(axis, steps);
            int speed = game_speed(byte_for(lroundf(steps[0])), byte_for(lroundf(steps[1])));
            assert(speed == (tilt <= 40 ? 1 : tilt <= 70 ? 2 : 3));
        }
    }
    assert(walked > 40 && walked < 100);
}

static void test_adapter(void) {
    BYTE report[ADAPTER_REPORT] = {0x21};
    Pad pad;
    assert(!decode_adapter(report, sizeof(report), 0, &pad));
    BYTE port[9] = {0x14, 0x01 | 0x80, 0x03, 128 + 89, 128 - 89, 128, 128, 30, 200};
    memcpy(report + 1 + 9, port, sizeof(port));
    assert(!decode_adapter(report, sizeof(report), 0, &pad));
    assert(decode_adapter(report, sizeof(report), 1, &pad));
    assert(pad.buttons == (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_START |
                           XINPUT_GAMEPAD_RIGHT_SHOULDER | 1u << CODE_RIGHT_TRIGGER));
    assert(pad.axis[0] == 32767 && pad.axis[1] == -32767 && !pad.axis[2] && !pad.axis[3]);
    assert(!decode_adapter(report, sizeof(report) - 1, 1, &pad));
    report[0] = 0;
    assert(!decode_adapter(report, sizeof(report), 1, &pad));
}

static void test_playstation(void) {
    const DWORD expected = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_DPAD_RIGHT | XINPUT_GAMEPAD_START |
                           XINPUT_GAMEPAD_LEFT_SHOULDER | 1u << CODE_LEFT_TRIGGER;
    Pad pad;
    // DualSense over USB: sticks, triggers, a counter, then buttons.
    BYTE usb[64] = {0x01, 255, 0, 128, 128, 200, 0, 7, 0x22, 0x21};
    assert(decode_playstation(0x0ce6, 64, usb, sizeof(usb), &pad));
    assert(pad.buttons == expected && pad.axis[0] == 32767 && pad.axis[1] == 32767 && !pad.axis[2]);
    // The same over Bluetooth, short and full.
    BYTE simple[78] = {0x01, 255, 0, 128, 128, 0x22, 0x21, 0, 200, 0};
    assert(decode_playstation(0x0ce6, 78, simple, sizeof(simple), &pad) && pad.buttons == expected);
    BYTE full[78] = {0x31, 0x10, 255, 0, 128, 128, 200, 0, 7, 0x22, 0x21};
    assert(decode_playstation(0x0df2, 78, full, sizeof(full), &pad) && pad.buttons == expected);
    // DualShock 4, whose USB reports are the short kind.
    assert(decode_playstation(0x09cc, 64, simple, 64, &pad) && pad.buttons == expected);
    BYTE wireless[78] = {0x11, 0xc0, 0, 255, 0, 128, 128, 0x22, 0x21, 0, 200, 0};
    assert(decode_playstation(0x05c4, 547, wireless, sizeof(wireless), &pad) && pad.buttons == expected);
    simple[5] = 0x08; // No D-pad direction.
    simple[6] = simple[8] = 0;
    assert(decode_playstation(0x09cc, 64, simple, 64, &pad) && !pad.buttons);
    assert(!decode_playstation(0x0ce6, 78, simple, 6, &pad));
    simple[0] = 0x05;
    assert(!decode_playstation(0x0ce6, 78, simple, sizeof(simple), &pad));
    // Synthetic non-raw HID report lengths (e.g. Wine evdev fallback) must be rejected.
    BYTE synth[20] = {0x01, 255, 0, 128, 128, 0x22, 0x21, 0, 200, 0};
    assert(!is_playstation_report_length(0x0ce6, sizeof(synth)));
    assert(!is_playstation_report_length(0x09cc, sizeof(synth)));
    assert(!is_playstation_report_length(0x0ce6, 547));
    assert(is_playstation_report_length(0x09cc, 547));
    assert(!decode_playstation(0x0ce6, sizeof(synth), synth, sizeof(synth), &pad));
    assert(!decode_playstation(0x09cc, sizeof(synth), synth, sizeof(synth), &pad));
}

int main(void) {
    test_stock_timing();
    test_math();
    // A held chord from the previous game must not retrigger on focus.
    assert(!take_reset(TRUE, FALSE));
    assert(!take_reset(TRUE, TRUE));
    assert(!take_reset(FALSE, TRUE));
    // Feed the game thread's keyboard hook a queued R with both modifiers.
    // Only the test thread's keyboard state changes.
    BYTE saved[256], chord[256] = {0};
    MSG msg;
    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    assert(GetKeyboardState(saved));
    HHOOK hook = SetWindowsHookExW(WH_GETMESSAGE, key_event, NULL, GetCurrentThreadId());
    assert(hook);
    chord[VK_CONTROL] = chord[VK_SHIFT] = 0x80;
    assert(SetKeyboardState(chord));
    assert(PostThreadMessageW(GetCurrentThreadId(), WM_KEYDOWN, 'R', 1));
    assert(PeekMessageW(&msg, NULL, WM_KEYDOWN, WM_KEYUP, PM_REMOVE));
    assert(SetKeyboardState(saved));
    assert(UnhookWindowsHookEx(hook));
    assert(take_reset(FALSE, TRUE));
    assert(!take_reset(FALSE, TRUE));
    reset_queued = TRUE;
    assert(!take_reset(FALSE, FALSE));
    assert(!take_reset(FALSE, TRUE));
    assert(take_reset(TRUE, TRUE));

    assert(!parse_input("00"));
    assert(!parse_input("00414457534a4b4c491b0d101112130c0e0d0f04"));
    assert(!parse_input("00414457534a4b4c491b011a1112130c0e0d0f04"));
    assert(parse_input("00414457534a4b4c491b01101112130c0e0d0f04"));

    BYTE keys[256] = {0};
    keys['D'] = keys['K'] = 0x80;
    Pad pad = {.buttons = XINPUT_GAMEPAD_X, .axis = {30000}};
    WORD expected = (1 << RIGHT) | (1 << ATTACK);
    assert(actions(&players[0], 0, keys) == expected);
    assert(actions(&players[1], pad_bits(&pad), keys) == expected);
    assert(actions(&players[1], 0, keys) == 0);

    // The triggers and the right stick bind too.
    pad = (Pad){.buttons = 1u << CODE_LEFT_TRIGGER, .axis = {0, 0, -32768, 32767}};
    assert(pad_bits(&pad) == (1u << 20 | 1u << 22 | 1u << 24));
    assert(parse_input("00414457534a4b4c491b0c101112130c14150f19"));
    assert(!parse_input("00414457534a4b4c491b0d101112130c14150f19"));
    assert(actions(&players[1], pad_bits(&pad), keys) == 1 << ATTACK);

    keys['A'] = 0x80;
    assert(actions(&players[0], 0, keys) == (1 << ATTACK));

    test_words();
    test_sticks();
    test_game_bytes();
    test_adapter();
    test_playstation();
    return 0;
}
