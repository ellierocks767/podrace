// SPDX-License-Identifier: GPL-2.0-or-later
// Shows a small controller for each player, with what the game got in the step on screen.
// docs/practice-tools.md has the layout, which the GameCube code keeps too.
#include "mod.h"

typedef struct {
    ModPad pads[2];
} State;
MOD_KEEP(State, state);

// Player 1's is at the bottom left and Player 2's at the bottom right, like their hearts at the top.
enum { WIDTH = 140, HEIGHT = 52, MARGIN = 16, TOP = 480 - MARGIN - HEIGHT, REACH = 22 };

static const uint32_t DARK = MOD_RGB(0, 0, 0), OFF = MOD_RGB(74, 78, 88), LINE = MOD_RGB(120, 126, 140),
                      REST = MOD_RGB(165, 170, 180), WHITE = MOD_RGB(255, 255, 255);

static const struct {
    unsigned button;
    const char *letter;
    float x, y, radius; // Of the middle, from the panel's corner.
    uint32_t colour;
} buttons[] = {
    // Where they are on a pad, by what they do: on a GameCube pad these are A, B, X and Y.
    {MOD_JUMP, "J", 112, 39, 9, MOD_RGB(60, 214, 92)},
    {MOD_ATTACK, "A", 95, 26, 9, MOD_RGB(255, 72, 72)},
    {MOD_SPECIAL, "S", 129, 26, 9, MOD_RGB(80, 160, 255)},
    {MOD_TAG, "T", 112, 13, 9, MOD_RGB(255, 210, 0)},
};

// A filled circle, in rows of flat boxes.
static void disc(float x, float y, float radius, uint32_t colour, float opacity) {
    float row = 1, half = 0;
    for (float up = -radius; up < radius; up += row) {
        float middle = up + row / 2, left = radius * radius - middle * middle;
        // The square root, near enough after a few steps from the row before.
        half = half > 1 ? half : radius / 2;
        for (int i = 0; i < 5; ++i)
            half = (half + left / half) / 2;
        mod_box(x - half, y + up, 2 * half, row, colour, opacity);
    }
}

static void controller(int player, float left) {
    static const uint32_t colours[2] = {MOD_RGB(0x3f, 0x7f, 0xff), MOD_RGB(0, 0xff, 0)}; // As in the game's panel.
    const ModPad *pad = &state->pads[player];
    mod_box(left, TOP, WIDTH, HEIGHT, DARK, 0.5f);
    mod_box(left, TOP + HEIGHT, WIDTH, 2, colours[player], 1);

    // The stick in its gate.
    float x = left + 27, y = TOP + 26;
    disc(x, y, 22, LINE, 0.9f);
    disc(x, y, 20.5f, MOD_RGB(22, 24, 30), 1);
    mod_box(x - 20, y - 0.5f, 40, 1, LINE, 0.5f);
    mod_box(x - 0.5f, y - 20, 1, 40, LINE, 0.5f);
    int moved = pad->x || pad->y;
    disc(x + pad->x * 14.0f / REACH, y + pad->y * 14.0f / REACH, 7, moved ? WHITE : REST, 1);

    int paused = (pad->buttons & MOD_PAUSE) != 0;
    mod_box(left + 62, TOP + 23, 14, 6, paused ? WHITE : OFF, 1);

    for (unsigned i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
        int held = (pad->buttons & buttons[i].button) != 0;
        float at = left + buttons[i].x, down = TOP + buttons[i].y;
        disc(at, down, buttons[i].radius, held ? buttons[i].colour : OFF, 1);
        mod_text(at, down - 8, 0.3f, held ? DARK : buttons[i].colour, MOD_ALIGN_CENTRE, buttons[i].letter);
    }
}

static int playing(int player) {
    const uint8_t *object = MOD_VALUE(const uint8_t *, 0x78b294 + 4 * player);
    return object && object[0x204] & 0x80;
}

static void step(const ModStep *now) { memcpy(state->pads, now->pads, sizeof(state->pads)); }

static void draw(void) {
    controller(0, MARGIN);
    if (playing(1))
        controller(1, 640 - MARGIN - WIDTH);
}

const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state), .step = step, .draw = draw};
