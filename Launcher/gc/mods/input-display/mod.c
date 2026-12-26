// SPDX-License-Identifier: GPL-2.0-or-later
#include "mod.h"

typedef struct {
    ModPad pads[2];
} State;
MOD_KEEP(State, state);

enum { WIDTH = 164, HEIGHT = 60, MARGIN = 16, TOP = 480 - 26 - HEIGHT, REACH = 22 };
static const uint32_t dark = MOD_RGB(18, 21, 30), white = MOD_RGB(255, 255, 255);
static const uint32_t colours[] = {MOD_RGB(0x3f, 0x7f, 0xff), MOD_RGB(0, 0xff, 0)};

// Circles and the pad's longer X and Y keys, drawn a row at a time.
static void oval(float x, float y, int rx, int ry, uint32_t colour, float opacity) {
    float half = ry / 2.0f;
    for (int row = -ry; row < ry; ++row) {
        float dy = row + 0.5f, square = ry * ry - dy * dy;
        for (int i = 0; i < 4; ++i)
            half = (half + square / half) / 2;
        float width = half * rx / ry;
        mod_box(x - width, y + row, 2 * width, 1, colour, opacity);
    }
}

static void stick(float x, float y, const ModPad *pad) {
    uint32_t line = MOD_RGB(137, 147, 165);
    oval(x, y, 23, 23, line, 1);
    oval(x, y, 21, 21, dark, 1);
    mod_box(x - 21, y - 0.5f, 42, 1, line, 0.6f);
    mod_box(x - 0.5f, y - 21, 1, 42, line, 0.6f);
    oval(x + pad->x * 14.0f / REACH, y + pad->y * 14.0f / REACH, 7, 7,
         pad->x || pad->y ? white : line, 1);
}

static const struct {
    unsigned button;
    const char *label;
    int x, y, rx, ry;
    uint32_t colour;
} keys[] = {
    {MOD_JUMP, "A", 125, 35, 14, 14, MOD_RGB(46, 232, 142)},
    {MOD_SPECIAL, "B", 100, 43, 9, 9, MOD_RGB(255, 66, 66)},
    {MOD_ATTACK, "X", 149, 27, 9, 14, MOD_RGB(233, 235, 241)},
    {MOD_TAG, "Y", 117, 12, 14, 8, MOD_RGB(233, 235, 241)},
};

static void controller(int player, int left) {
    const ModPad *pad = &state->pads[player];
    mod_box(left, TOP, WIDTH, HEIGHT, dark, 0.78f);
    mod_box(left, TOP + HEIGHT, WIDTH, 2, colours[player], 1);
    stick(left + 29, TOP + 30, pad);
    oval(left + 72, TOP + 27, 5, 5, white, pad->buttons & MOD_PAUSE ? 1 : 0.35f);
    mod_text(left + 72, TOP + 33, 0.18f, pad->buttons & MOD_PAUSE ? white : MOD_RGB(173, 178, 192), MOD_ALIGN_CENTRE, "START");
    for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        int held = pad->buttons & keys[i].button;
        int x = left + keys[i].x, y = TOP + keys[i].y;
        oval(x, y, keys[i].rx, keys[i].ry, keys[i].colour, held ? 1 : 0.28f);
        mod_text(x, y - 8, 0.3f, held ? white : keys[i].colour, MOD_ALIGN_CENTRE, keys[i].label);
    }
}

static void step(const ModStep *now) { memcpy(state->pads, now->pads, sizeof(state->pads)); }

static void draw(void) {
    for (int player = 0; player < 2; ++player) {
        const uint8_t *object = MOD_VALUE(const uint8_t *, 0x801d5338 + 4 * player);
        if (object && (MOD_VALUE(uint32_t, object + 0x20c) & 0x01000000))
            controller(player, player ? 640 - MARGIN - WIDTH : MARGIN);
    }
}

const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state), .step = step, .draw = draw};
