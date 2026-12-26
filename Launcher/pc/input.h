// SPDX-License-Identifier: GPL-2.0-or-later
#include <math.h>
#include "devices.h"
#include "pad-word.h"

enum { LEFT, RIGHT, UP, DOWN, JUMP, ATTACK, SPECIAL, TAG, START, SWITCH_LEFT, SWITCH_RIGHT, ACTIONS };
// Where an action is in the frame's word (pad-word.h).
static PadWord action_bit(int i) { return i < SWITCH_LEFT ? 1u << i : (PadWord)PAD_LEFT << (i - SWITCH_LEFT); }
typedef struct {
    BYTE device, code[ACTIONS];
} Bindings;
static Bindings players[2];

// The frame payload is just one word per port (pad-word.h). Never put device
// indices, key codes, or host timestamps in a replay or synchronized input.
static PadWord frame_input[2];
static BOOL sampled;

static BYTE decode_byte(const char *text) {
    char pair[] = {text[0], text[1], 0};
    return (BYTE)strtoul(pair, NULL, 16);
}

static BOOL parse_input(const char *text) {
    if (strlen(text) != 4 * (1 + ACTIONS) ||
        strspn(text, "0123456789abcdef") != 4 * (1 + ACTIONS))
        return FALSE;
    for (int p = 0; p < 2; ++p) {
        Bindings *b = &players[p];
        b->device = decode_byte(text);
        text += 2;
        if (b->device > DEV_LAST)
            return FALSE;
        for (int i = 0; i < ACTIONS; ++i, text += 2) {
            b->code[i] = decode_byte(text);
            if (b->device && b->code[i] >= PAD_CODES)
                return FALSE;
        }
    }
    return TRUE;
}

static PadWord actions(const Bindings *b, DWORD bits, const BYTE keys[256]) {
    PadWord mask = 0;
    for (int i = 0; i < ACTIONS; ++i) {
        BYTE code = b->code[i];
        if (b->device ? (bits & (1u << code)) : (keys[code] & 0x80))
            mask |= action_bit(i);
    }
    if ((mask & 3) == 3)
        mask &= ~3;
    if ((mask & 12) == 12)
        mask &= ~12;
    return mask;
}

// The game takes a stick's larger axis for how far it's pushed, and only runs from 80% up. A round
// gate stops at 71% of both axes on a diagonal, so full tilt there walks. Stretch the circle to the
// square it expects, keeping the angle, so the same tilt gives the same speed in every direction.
// Full speed also starts a little inside the rim, for a worn stick that no longer reaches it.
static void shape_stick(const SHORT *axis, float steps[2]) {
    float x = axis[0], y = axis[1], tilt = sqrtf(x * x + y * y);
    float larger = fabsf(x) > fabsf(y) ? fabsf(x) : fabsf(y);
    steps[0] = steps[1] = 0;
    if (tilt <= XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE)
        return;
    tilt /= 0.9f * 32767;
    float scale = (tilt < 1 ? tilt : 1) * STICK_STEPS / larger;
    steps[0] = x * scale;
    steps[1] = y * scale;
}

// How far a direction is pushed, in steps: a stick's by its tilt, a button's all the way.
static float push(BYTE code, DWORD bits, const float stick[4]) {
    int from = code >= CODE_RIGHT_STICK ? CODE_RIGHT_STICK : CODE_LEFT_STICK;
    if (code < CODE_LEFT_STICK || code == CODE_LEFT_TRIGGER || code == CODE_RIGHT_TRIGGER)
        return bits & (1u << code) ? STICK_STEPS : 0;
    const float *axis = stick + (from == CODE_RIGHT_STICK ? 2 : 0);
    static const float sign[4] = {-1, 1, 1, -1}; // Left, right, up, down.
    float value = axis[(code - from) / 2] * sign[code - from];
    return value > 0 ? value : 0;
}

// Keeps a step until the stick has clearly left it. A held stick's noise would otherwise change
// the input on every frame, and each change is a correction for the partner.
static int settle(float value, int before) {
    if (value == 0)
        return 0;
    if (value > STICK_STEPS)
        value = STICK_STEPS;
    if (value < -STICK_STEPS)
        value = -STICK_STEPS;
    return fabsf(value - before) < 0.75f ? before : (int)lroundf(value);
}

static PadWord stick_direction(const Bindings *b, const Pad *pad, DWORD bits, int before[2]) {
    float stick[4];
    shape_stick(pad->axis, stick);
    shape_stick(pad->axis + 2, stick + 2);
    before[0] = settle(push(b->code[RIGHT], bits, stick) - push(b->code[LEFT], bits, stick), before[0]);
    before[1] = settle(push(b->code[DOWN], bits, stick) - push(b->code[UP], bits, stick), before[1]);
    return pad_direction(before[0], before[1]);
}

// A complete reset chord can be queued while the game is loading. Consume it
// on the game thread at the same safe point as a held chord, never during a save.
static BOOL reset_queued, reset_armed;
static BOOL take_reset(BOOL down, BOOL focused) {
    BOOL fire = reset_armed && focused && (down || reset_queued);
    reset_queued = FALSE;
    if (!down)
        reset_armed = TRUE;
    return fire;
}

// A press and release can both arrive between two 30 Hz menu frames.
static BYTE pressed[256];
// Keys down at the last sample, and those whose key-down message was still queued then.
static BYTE held[256], unseen[256];
static LRESULT CALLBACK key_event(int code, WPARAM removed, LPARAM data) {
    if (code == HC_ACTION && removed == PM_REMOVE) {
        const MSG *msg = (const MSG *)data;
        if ((msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) && msg->wParam < 256 &&
            !(msg->lParam & (1 << 30))) {
            // GetKeyState follows the message queue, even if the keys are up by now.
            if (msg->message == WM_KEYDOWN && msg->wParam == 'R' && (GetKeyState(VK_CONTROL) & 0x8000) &&
                (GetKeyState(VK_SHIFT) & 0x8000))
                reset_queued = TRUE;
            // The last sample already reported this press; a second frame would stretch a tap.
            if (unseen[msg->wParam])
                unseen[msg->wParam] = 0;
            else
                pressed[msg->wParam] = 0x80;
        }
    }
    return CallNextHookEx(NULL, code, removed, data);
}

static void sample(void) {
    present_note_sample();
    static HHOOK events;
    if (!events) {
        events = SetWindowsHookExW(WH_GETMESSAGE, key_event, NULL, GetCurrentThreadId());
        if (trace)
            fprintf(stderr, "Podrace PC: sampling pads, keyboard events %d\n", events != NULL);
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    BOOL focused = pid == GetCurrentProcessId();
    if (!focused) {
        memset(held, 0, sizeof(held));
        memset(unseen, 0, sizeof(unseen));
    }
    BYTE sampled_device = 0;
    BOOL sampled_ready = FALSE;
    Pad sampled_pad = {0};
    for (int p = 0; p < 2; ++p) {
        // The partner's machine reads the other seat.
        if (linked && p != link_seat()) {
            frame_input[p] = 0;
            continue;
        }
        const Bindings *b = &players[p];
        BYTE keys[256] = {0};
        DWORD bits = 0;
        Pad pad = {0};
        static BOOL connected[2];
        static int stick[2][2];
        // GetKeyboardState only knows the messages pumped so far. Ask for the
        // keys as they are now; the hook still catches taps between frames.
        if (focused && !b->device)
            for (int i = 0; i < ACTIONS; ++i) {
                BYTE key = b->code[i], down = GetAsyncKeyState(key) & 0x8000 ? 0x80 : 0;
                keys[key] = down | pressed[key];
                unseen[key] = down && !held[key] && !pressed[key];
                held[key] = down;
            }
        if (b->device) {
            if (!focused) {
                device_clear_latch(b->device);
            } else {
                BOOL ready;
                if (sampled_device == b->device) {
                    ready = sampled_ready;
                    pad = sampled_pad;
                } else {
                    ready = device_read(b->device, &pad);
                    sampled_device = b->device;
                    sampled_ready = ready;
                    sampled_pad = pad;
                }
                if (trace && ready != connected[p])
                    fprintf(stderr, "Podrace PC: P%d controller %d %s\n", p + 1, b->device,
                            ready ? "connected" : "disconnected");
                connected[p] = ready;
                bits = pad_bits(&pad);
            }
        }
        PadWord mask = actions(b, bits, keys);
        if (b->device)
            mask = (mask & PAD_BUTTONS) | stick_direction(b, &pad, bits, stick[p]);
        if (trace && mask != frame_input[p])
            fprintf(stderr, "Podrace PC: P%d actions %05x\n", p + 1, mask);
        frame_input[p] = mask;
    }
    memset(pressed, 0, sizeof(pressed));
}

// Feed JP 1.0's own pad mapper virtual scan codes. It handles menu changes,
// pressure, stick conversion and button edges from the game's previous pad.
// Temporarily hide physical DirectInput devices and the user's in-game map.
static void apply_actions(BYTE *pad, DWORD port, PadWord mask) {
    DWORD *map = (DWORD *)0x77ad40 + port * 24;
    DWORD saved[24];
    DWORD *count = (DWORD *)0x3016dfc, *latch = (DWORD *)0x2f52484;
    BYTE **keyboard = (BYTE **)0x2f52490, **active = (BYTE **)0x2f52238;
    DWORD old_count = *count, old_latch = *latch;
    BYTE *old_keyboard = *keyboard, *old_active = *active;
    BYTE keys[256] = {0};
    // Movement, cross, square, circle, triangle, start, L1 and R1.
    static const BYTE slots[ACTIONS] = {0, 1, 2, 3, 10, 11, 9, 8, 20, 16, 18};
    static const BYTE menu[] = {0xcb, 0xcd, 0xc8, 0xd0, 0x1c};
    int stick[2];
    BOOL analog = pad_stick(mask, &stick[0], &stick[1]);
    if (analog) {
        // The menus' own direction keys, from where the game's menus count a stick as pushed.
        // The stick itself goes in below.
        const int edge = STICK_STEPS * 2 / 3 + 1;
        mask = (mask & PAD_BUTTONS) | pad_direction(stick[0] / edge * STICK_STEPS, stick[1] / edge * STICK_STEPS);
    }
    memcpy(saved, map, sizeof(saved));
    memset(map, 0xff, sizeof(saved));
    for (int i = 0; i < ACTIONS; ++i) {
        if (!analog || i >= JUMP)
            map[slots[i]] = 0x60 + i;
        if (mask & action_bit(i)) {
            keys[0x60 + i] = 0x80;
            if (i <= JUMP)
                keys[menu[i]] = 0x80;
        }
    }
    *count = 0;
    *latch = 1;
    *keyboard = keys;
    pad[0x96] = 0;
    ((void (*)(BYTE *, DWORD))0x4f9ee0)(pad, port);
    *active = old_active;
    *keyboard = old_keyboard;
    *latch = old_latch;
    *count = old_count;
    memcpy(map, saved, sizeof(saved));
    // The left stick's bytes, 0 to 255, and the same around 0.
    for (int i = 0; analog && i < 2; ++i) {
        int value = stick[i] * (stick[i] < 0 ? 128 : 127) / STICK_STEPS;
        pad[0x7e + i] = (BYTE)(value + 128);
        ((int *)(pad + 0x10))[i] = value;
    }
}

static void sample_frame(void) {
    if (replay_playing()) {
        replay_play_frame(frame_input);
        sampled = TRUE;
        return;
    }
    if (!linked || !link_replaying())
        sample();
    if (linked)
        link_frame(frame_input);
    else if (replay_recording_alone())
        replay_record_step(frame_input);
    pin_fpu();
    sampled = TRUE;
}

static int read_pad(BYTE *pad) {
    DWORD port = ((DWORD *)pad)[1];
    if (port > 1)
        return 1;
    if (!sampled)
        sample_frame();
    apply_actions(pad, port, frame_input[port]);
    return 1;
}
