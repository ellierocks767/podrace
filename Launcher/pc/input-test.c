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
            PadWord word = pad_direction(x, y) | PAD_BUTTONS;
            int back[2] = {99, 99};
            assert(pad_valid(word));
            if (x % STICK_STEPS || y % STICK_STEPS)
                assert(pad_stick(word, &back[0], &back[1]) && back[0] == x && back[1] == y);
            else
                assert(!pad_stick(word, &back[0], &back[1]) && (word & 0xffff) < 512);
        }
    assert(pad_direction(STICK_STEPS, -STICK_STEPS) == (1 << RIGHT | 1 << UP));
    assert(!pad_valid(0xfe0f));
    assert(!pad_valid(1u << 18));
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
    PadWord word = stick_direction(&stick, &pad, pad_bits(&pad), before);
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

    // Off-center resting GameCube stick (e.g. 138, 118) calibrates to neutral and reaches
    // symmetric full range in every direction without skewing cardinal headings.
    AdapterOrigin origin = {0};
    BYTE skewed[ADAPTER_REPORT] = {0x21};
    BYTE rest[9] = {0x14, 0, 0, 138, 118, 134, 122, 20, 20};
    memcpy(skewed + 1, rest, sizeof(rest));
    assert(decode_adapter_origin(skewed, sizeof(skewed), 0, &origin, &pad));
    assert(origin.ready && !pad.axis[0] && !pad.axis[1] && !pad.axis[2] && !pad.axis[3]);

    // Full left (-85 from resting 138) and full diagonal (-62, -62) reach full STICK_STEPS.
    float steps[2];
    skewed[1 + 3] = 138 - 85;
    assert(decode_adapter_origin(skewed, sizeof(skewed), 0, &origin, &pad));
    assert(pad.axis[1] == 0);
    shape_stick(pad.axis, steps);
    assert(lroundf(steps[0]) == -STICK_STEPS && lroundf(steps[1]) == 0);

    skewed[1 + 3] = 138 - 62;
    skewed[1 + 4] = 118 - 62;
    assert(decode_adapter_origin(skewed, sizeof(skewed), 0, &origin, &pad));
    shape_stick(pad.axis, steps);
    assert(lroundf(steps[0]) == -STICK_STEPS && lroundf(steps[1]) == -STICK_STEPS);

    // Disconnect resets origin, and a stick held far off-center on connect falls back to 128.
    skewed[1] = 0;
    assert(!decode_adapter_origin(skewed, sizeof(skewed), 0, &origin, &pad));
    assert(!origin.ready);
    BYTE held_boot[9] = {0x14, 0, 0, 215, 128, 128, 128, 0, 0};
    memcpy(skewed + 1, held_boot, sizeof(held_boot));
    assert(decode_adapter_origin(skewed, sizeof(skewed), 0, &origin, &pad));
    assert(origin.ready && origin.center[0] == 128 && pad.axis[0] > 30000);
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
    assert(!is_playstation_report_length(sizeof(synth)));
    assert(is_playstation_report_length(64));
    assert(is_playstation_report_length(547));
    assert(!decode_playstation(0x0ce6, sizeof(synth), synth, sizeof(synth), &pad));
    assert(!decode_playstation(0x09cc, sizeof(synth), synth, sizeof(synth), &pad));
}

static void test_latch(void) {
    PadLatch slot = {0};
    Pad out = {0}, neutral = {0};
    const Pad a = {.buttons = XINPUT_GAMEPAD_A};
    const Pad ab = {.buttons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B};
    const Pad trig = {.buttons = 1u << CODE_RIGHT_TRIGGER};

    // Disconnected slot yields FALSE.
    assert(!pad_latch_consume(&slot, &out));

    // Short tap that begins and ends between two samples is caught on the next sample,
    // and is NOT stretched into a second sample.
    pad_latch_update(&slot, TRUE, &neutral);
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);
    pad_latch_update(&slot, TRUE, &a);
    pad_latch_update(&slot, TRUE, &neutral);
    assert(pad_latch_consume(&slot, &out) && out.buttons == XINPUT_GAMEPAD_A);
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);

    // Trigger tap between two samples is also caught without stretching.
    pad_latch_update(&slot, TRUE, &trig);
    pad_latch_update(&slot, TRUE, &neutral);
    assert(pad_latch_consume(&slot, &out) && out.buttons == (1u << CODE_RIGHT_TRIGGER));
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);

    // A press started before sample N, held at sample N, and released before sample N+1
    // must NOT stretch into sample N+1.
    pad_latch_update(&slot, TRUE, &a);
    assert(pad_latch_consume(&slot, &out) && out.buttons == XINPUT_GAMEPAD_A);
    pad_latch_update(&slot, TRUE, &a);       // still held briefly after sample N
    pad_latch_update(&slot, TRUE, &neutral); // released before sample N+1
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);

    // Held input stays uninterrupted while another button is tapped and released between frames.
    pad_latch_update(&slot, TRUE, &a);
    assert(pad_latch_consume(&slot, &out) && out.buttons == XINPUT_GAMEPAD_A);
    pad_latch_update(&slot, TRUE, &ab);
    pad_latch_update(&slot, TRUE, &a);
    assert(pad_latch_consume(&slot, &out) && out.buttons == (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B));
    assert(pad_latch_consume(&slot, &out) && out.buttons == XINPUT_GAMEPAD_A);
    pad_latch_update(&slot, TRUE, &neutral);
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);

    // Release + re-tap + release all between two samples catches the re-tap and doesn't stretch.
    pad_latch_update(&slot, TRUE, &a);
    assert(pad_latch_consume(&slot, &out) && out.buttons == XINPUT_GAMEPAD_A);
    pad_latch_update(&slot, TRUE, &neutral);
    pad_latch_update(&slot, TRUE, &a);
    pad_latch_update(&slot, TRUE, &neutral);
    assert(pad_latch_consume(&slot, &out) && out.buttons == XINPUT_GAMEPAD_A);
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);

    // Focus loss clears latched taps so unfocused presses never fire on refocus.
    pad_latch_update(&slot, TRUE, &a);
    pad_latch_update(&slot, TRUE, &neutral);
    pad_latch_clear(&slot);
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);

    // Disconnect clears latched taps and state so nothing leaks across unplug/replug.
    pad_latch_update(&slot, TRUE, &a);
    pad_latch_update(&slot, TRUE, &neutral);
    pad_latch_update(&slot, FALSE, NULL);
    assert(!pad_latch_consume(&slot, &out));
    pad_latch_update(&slot, TRUE, &neutral);
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);

    // Stale reports & stick snapback: when a burst of reports arrives between two samples,
    // stick axes reflect only the newest report (never a transient snapback or stale position),
    // while button taps in the burst are still latched.
    const Pad stale_push = {.buttons = XINPUT_GAMEPAD_X, .axis = {-32767, 15000, 0, 0}};
    const Pad snapback = {.buttons = 0, .axis = {18000, -12000, 0, 0}};
    const Pad settled = {.buttons = 0, .axis = {200, -100, 0, 0}};
    pad_latch_update(&slot, TRUE, &stale_push);
    pad_latch_update(&slot, TRUE, &snapback);
    pad_latch_update(&slot, TRUE, &settled);
    assert(pad_latch_consume(&slot, &out));
    assert(out.buttons == XINPUT_GAMEPAD_X);
    assert(out.axis[0] == 200 && out.axis[1] == -100);
    assert(pad_latch_consume(&slot, &out) && out.buttons == 0);
}

static void test_key_event(void) {
    MSG msg;
    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    HHOOK hook = SetWindowsHookExW(WH_GETMESSAGE, key_event, NULL, GetCurrentThreadId());
    assert(hook);

    // WM_SYSKEYDOWN (e.g. F10) is caught by the hook without auto-repeat stretching.
    memset(pressed, 0, sizeof(pressed));
    memset(unseen, 0, sizeof(unseen));
    assert(PostThreadMessageW(GetCurrentThreadId(), WM_SYSKEYDOWN, VK_F10, 1));
    assert(PeekMessageW(&msg, NULL, WM_SYSKEYDOWN, WM_SYSKEYUP, PM_REMOVE));
    assert(pressed[VK_F10] == 0x80);

    // Auto-repeat (bit 30 set) must not latch.
    pressed[VK_F10] = 0;
    assert(PostThreadMessageW(GetCurrentThreadId(), WM_SYSKEYDOWN, VK_F10, 1 | (1 << 30)));
    assert(PeekMessageW(&msg, NULL, WM_SYSKEYDOWN, WM_SYSKEYUP, PM_REMOVE));
    assert(pressed[VK_F10] == 0);

    // A key already reported by GetAsyncKeyState (unseen=1) consumes its queued key-down
    // without latching a second frame.
    unseen['J'] = 1;
    assert(PostThreadMessageW(GetCurrentThreadId(), WM_KEYDOWN, 'J', 1));
    assert(PeekMessageW(&msg, NULL, WM_KEYDOWN, WM_KEYUP, PM_REMOVE));
    assert(unseen['J'] == 0 && pressed['J'] == 0);

    // A second press after unseen was consumed latches normally.
    assert(PostThreadMessageW(GetCurrentThreadId(), WM_KEYDOWN, 'J', 1));
    assert(PeekMessageW(&msg, NULL, WM_KEYDOWN, WM_KEYUP, PM_REMOVE));
    assert(pressed['J'] == 0x80);

    memset(pressed, 0, sizeof(pressed));
    assert(UnhookWindowsHookEx(hook));
}

// Closing the window while the game waits for its partner.
static void test_asked_to_close(void) {
    const LPARAM alt = 1 | 1 << 29;
    HWND window = CreateWindowExW(0, L"STATIC", L"wait", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    MSG msg;
    assert(window);
    while (PeekMessageW(&msg, window, 0, 0, PM_REMOVE)) {
    }
    assert(!asked_to_close(window));

    // Alt on its own, then Alt+F4 the way Windows queues it: Alt first.
    PostMessageW(window, WM_SYSKEYDOWN, VK_MENU, alt);
    assert(!asked_to_close(window));
    PostMessageW(window, WM_SYSKEYDOWN, VK_MENU, alt);
    PostMessageW(window, WM_SYSKEYDOWN, VK_F4, alt);
    assert(asked_to_close(window));

    // The X, after a click on the title bar.
    PostMessageW(window, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    PostMessageW(window, WM_NCLBUTTONDOWN, HTCLOSE, 0);
    assert(asked_to_close(window));

    // A minimise waits for the game's own pump; a close from the taskbar behind it counts.
    PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    assert(!asked_to_close(window) && !asked_to_close(window));
    assert(PeekMessageW(&msg, window, WM_SYSCOMMAND, WM_SYSCOMMAND, PM_NOREMOVE) && msg.wParam == SC_MINIMIZE);
    PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
    assert(asked_to_close(window));

    PostMessageW(window, WM_CLOSE, 0, 0);
    assert(asked_to_close(window));
    DestroyWindow(window);
}

int main(void) {
    test_stock_timing();
    test_math();
    test_latch();
    test_key_event();
    test_asked_to_close();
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
    assert(!parse_input("00414457534a4b4c491b51450d101112130c0e0d0f040809"));
    assert(!parse_input("00414457534a4b4c491b5145011a1112130c0e0d0f040809"));
    assert(parse_input("00414457534a4b4c491b514501101112130c0e0d0f040809"));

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
    assert(parse_input("00414457534a4b4c491b51450c101112130c14150f190809"));
    assert(!parse_input("00414457534a4b4c491b51450d101112130c14150f190809"));
    assert(actions(&players[1], pad_bits(&pad), keys) == 1 << ATTACK);

    keys['A'] = 0x80;
    assert(actions(&players[0], 0, keys) == (1 << ATTACK));

    // Free Play's switches, past the stick's bits.
    keys['Q'] = 0x80;
    assert(actions(&players[0], 0, keys) == ((1 << ATTACK) | PAD_LEFT));
    pad = (Pad){.buttons = XINPUT_GAMEPAD_RIGHT_SHOULDER};
    assert(actions(&players[1], pad_bits(&pad), keys) == PAD_RIGHT);

    test_words();
    test_sticks();
    test_game_bytes();
    test_adapter();
    test_playstation();
    return 0;
}
