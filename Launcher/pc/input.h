// SPDX-License-Identifier: GPL-2.0-or-later
#include <xinput.h>

enum { LEFT, RIGHT, UP, DOWN, JUMP, ATTACK, SPECIAL, TAG, START, ACTIONS };
typedef struct {
    BYTE device, code[ACTIONS];
} Bindings;
static Bindings players[2];

// The frame payload is just one action mask per port. Never put device
// indices, key codes, or host timestamps in a replay or synchronized input.
static WORD frame_input[2];
static BOOL sampled;

static BYTE decode_byte(const char *text) {
    char pair[] = {text[0], text[1], 0};
    return (BYTE)strtoul(pair, NULL, 16);
}

static BOOL parse_input(const char *text) {
    if (strlen(text) != 40 || strspn(text, "0123456789abcdef") != 40)
        return FALSE;
    for (int p = 0; p < 2; ++p) {
        Bindings *b = &players[p];
        b->device = decode_byte(text);
        text += 2;
        if (b->device > XUSER_MAX_COUNT)
            return FALSE;
        for (int i = 0; i < ACTIONS; ++i, text += 2) {
            b->code[i] = decode_byte(text);
            if (b->device && b->code[i] >= 20)
                return FALSE;
        }
    }
    return TRUE;
}

static DWORD buttons(XINPUT_GAMEPAD pad) {
    DWORD bits = pad.wButtons;
    if (pad.sThumbLX < -XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE)
        bits |= 1u << 16;
    if (pad.sThumbLX > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE)
        bits |= 1u << 17;
    if (pad.sThumbLY > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE)
        bits |= 1u << 18;
    if (pad.sThumbLY < -XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE)
        bits |= 1u << 19;
    return bits;
}

static WORD actions(const Bindings *b, DWORD bits, const BYTE keys[256]) {
    WORD mask = 0;
    for (int i = 0; i < ACTIONS; ++i) {
        BYTE code = b->code[i];
        if (b->device ? (bits & (1u << code)) : (keys[code] & 0x80))
            mask |= 1u << i;
    }
    if ((mask & 3) == 3)
        mask &= ~3;
    if ((mask & 12) == 12)
        mask &= ~12;
    return mask;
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
        if (msg->message == WM_KEYDOWN && msg->wParam < 256 && !(msg->lParam & (1 << 30))) {
            // GetKeyState follows the message queue, even if the keys are up by now.
            if (msg->wParam == 'R' && (GetKeyState(VK_CONTROL) & 0x8000) &&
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
    for (int p = 0; p < 2; ++p) {
        // The partner's machine reads the other seat.
        if (linked && p != link_seat()) {
            frame_input[p] = 0;
            continue;
        }
        const Bindings *b = &players[p];
        BYTE keys[256] = {0};
        DWORD bits = 0;
        XINPUT_STATE state;
        static BOOL connected[2];
        static DWORD tried[2];
        // GetKeyboardState only knows the messages pumped so far. Ask for the
        // keys as they are now; the hook still catches taps between frames.
        if (focused && !b->device)
            for (int i = 0; i < ACTIONS; ++i) {
                BYTE key = b->code[i], down = GetAsyncKeyState(key) & 0x8000 ? 0x80 : 0;
                keys[key] = down | pressed[key];
                unseen[key] = down && !held[key] && !pressed[key];
                held[key] = down;
            }
        // Windows can take milliseconds to look for a pad that isn't there.
        DWORD now = GetTickCount();
        if (focused && b->device && (connected[p] || !tried[p] || now - tried[p] >= 1000)) {
            tried[p] = now;
            BOOL ready = XInputGetState(b->device - 1, &state) == ERROR_SUCCESS;
            if (trace && ready != connected[p])
                fprintf(stderr, "Podrace PC: P%d controller %d %s\n", p + 1, b->device,
                        ready ? "connected" : "disconnected");
            connected[p] = ready;
            if (ready)
                bits = buttons(state.Gamepad);
        }
        WORD mask = actions(b, bits, keys);
        if (trace && mask != frame_input[p])
            fprintf(stderr, "Podrace PC: P%d actions %03x\n", p + 1, mask);
        frame_input[p] = mask;
    }
    memset(pressed, 0, sizeof(pressed));
}

// Feed JP 1.0's own pad mapper virtual scan codes. It handles menu changes,
// pressure, stick conversion and button edges from the game's previous pad.
// Temporarily hide physical DirectInput devices and the user's in-game map.
static void apply_actions(BYTE *pad, DWORD port, WORD mask) {
    DWORD *map = (DWORD *)0x77ad40 + port * 24;
    DWORD saved[24];
    DWORD *count = (DWORD *)0x3016dfc, *latch = (DWORD *)0x2f52484;
    BYTE **keyboard = (BYTE **)0x2f52490, **active = (BYTE **)0x2f52238;
    DWORD old_count = *count, old_latch = *latch;
    BYTE *old_keyboard = *keyboard, *old_active = *active;
    BYTE keys[256] = {0};
    // Movement, cross, square, circle, triangle and start.
    static const BYTE slots[ACTIONS] = {0, 1, 2, 3, 10, 11, 9, 8, 20};
    static const BYTE menu[] = {0xcb, 0xcd, 0xc8, 0xd0, 0x1c};
    memcpy(saved, map, sizeof(saved));
    memset(map, 0xff, sizeof(saved));
    for (int i = 0; i < ACTIONS; ++i) {
        map[slots[i]] = 0x60 + i;
        if (mask & (1u << i)) {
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
