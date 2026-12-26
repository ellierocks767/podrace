// SPDX-License-Identifier: GPL-2.0-or-later
// Shows each player's stick and buttons in the bottom corners, matching the game's HUD and
// GameCube input display, using the game's own portrait rings and smooth shaded round buttons.
#include "mod.h"

typedef struct {
    ModPad pads[2];
} State;
MOD_KEEP(State, state);

// Mirrors the game's top HUD: portrait rings sit at x = 72 and 568. Player 2 mirrors Player 1.
enum { REACH = 22 };

static const float STICK_X = 72.0f, START_X = 112.0f, BUTTONS_X = 164.6f, CENTRE_Y = 424.0f;
static const float OFFSCREEN_Y = 520.0f; // Completely below 480 while the top HUD slides off-screen.
static const float RING = 0.16f;         // Same size as the portrait rings above.
static const float TRAVEL = 10.5f;

typedef struct {
    uint8_t r, g, b;
} Rgb;

typedef struct {
    Rgb top, mid, bottom;
} Ramp;

static const Ramp PAUSE_REST = {{132, 138, 150}, {88, 94, 106}, {46, 50, 58}};
static const Ramp PAUSE_HELD = {{255, 255, 255}, {214, 220, 232}, {132, 138, 152}};

static const struct {
    unsigned button;
    const char *letter;
    float dx, dy, radius, text; // From the cluster's centre; symmetric so P1 and P2 match edge-to-edge.
    Ramp rest, held;
    uint32_t rest_letter;
} buttons[] = {
    // Big Jump button at bottom with Attack (left), Tag (top) and Special (right) at equal 5.0px rest gaps.
    {MOD_JUMP, "J", 0.0f, 14.0f, 13.0f, 0.48f,
     {{78, 174, 96}, {32, 114, 52}, {12, 54, 24}},
     {{176, 255, 192}, {48, 224, 92}, {12, 128, 42}},
     MOD_RGB(205, 248, 212)},
    {MOD_ATTACK, "A", -25.1f, -5.1f, 9.5f, 0.36f,
     {{186, 78, 78}, {124, 30, 32}, {58, 10, 12}},
     {{255, 178, 178}, {244, 52, 52}, {138, 14, 16}},
     MOD_RGB(252, 200, 200)},
    {MOD_TAG, "T", 0.0f, -17.5f, 9.5f, 0.36f,
     {{184, 156, 58}, {118, 92, 18}, {54, 40, 6}},
     {{255, 244, 164}, {252, 204, 18}, {148, 98, 0}},
     MOD_RGB(254, 240, 176)},
    {MOD_SPECIAL, "S", 25.1f, -5.1f, 9.5f, 0.36f,
     {{84, 140, 206}, {34, 78, 140}, {12, 34, 72}},
     {{182, 226, 255}, {58, 152, 255}, {16, 72, 168}},
     MOD_RGB(204, 230, 255)},
};

// Centered rectangle half-extents (w, h) whose union approximates an opaque disc with minimal radial error.
// Each pair draws both (w, h) and (h, w), keeping silhouettes round at 640x480 and higher resolutions cheaply.
static const float disc10[5][2] = {
    {0.97618f, 0.30869f}, {0.92608f, 0.43656f}, {0.87312f, 0.53467f}, {0.81673f, 0.61739f}, {0.75614f, 0.69026f},
};
static const float disc12[6][2] = {
    {0.97999f, 0.28290f}, {0.93827f, 0.40008f}, {0.89461f, 0.49000f},
    {0.84870f, 0.56580f}, {0.80016f, 0.63258f}, {0.74848f, 0.69296f},
};
static const float disc16[8][2] = {
    {0.98485f, 0.24621f}, {0.95357f, 0.34820f}, {0.92124f, 0.42645f}, {0.88773f, 0.49242f},
    {0.85290f, 0.55055f}, {0.81659f, 0.60309f}, {0.77859f, 0.65141f}, {0.73863f, 0.69639f},
};

static float root(float square) {
    float r = square > 1 ? square / 2 : 1;
    for (int i = 0; i < 6; ++i)
        r = (r + square / r) / 2;
    return r;
}

static uint32_t lerp_rgb(Rgb a, Rgb b, float t) {
    int r = a.r + (int)((b.r - a.r) * t);
    int g = a.g + (int)((b.g - a.g) * t);
    int bl = a.b + (int)((b.b - a.b) * t);
    return MOD_RGB(r, g, bl);
}

static uint32_t sample_ramp(const Ramp *ramp, float along) {
    if (along < 0.38f)
        return lerp_rgb(ramp->top, ramp->mid, along / 0.38f);
    return lerp_rgb(ramp->mid, ramp->bottom, (along - 0.38f) / 0.62f);
}

// Seamless horizontal strip height in mod_box's 1/16th-of-224 vertical coordinates.
static void strip(float x, float y0, float y1, float w, uint32_t colour, float opacity) {
    const float down = 16.0f * 224.0f / 480.0f;
    int sy0 = (int)(y0 * down), sy1 = (int)(y1 * down);
    if (sy1 <= sy0)
        return;
    mod_box(x, y0, w, (float)(sy1 - sy0 + 0.5f) / down, colour, opacity);
}

static void solid_disc(float x, float y, float radius, uint32_t colour, const float (*pairs)[2], unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        float w = radius * pairs[i][0], h = radius * pairs[i][1];
        mod_box(x - w, y - h, 2.0f * w, 2.0f * h, colour, 1.0f);
        mod_box(x - h, y - w, 2.0f * h, 2.0f * w, colour, 1.0f);
    }
}

// Non-overlapping merged strips for a translucent circle (no double-blending).
static void soft_disc(float x, float y, float radius, uint32_t colour, float opacity) {
    float row = -radius;
    while (row < radius) {
        float y0 = row, w_min = -1.0f, w_max = -1.0f;
        while (row < radius) {
            float mid = row + 0.5f, sq = radius * radius - mid * mid;
            if (sq <= 0) {
                row += 1.0f;
                if (w_min >= 0)
                    break;
                y0 = row;
                continue;
            }
            float half = root(sq);
            if (w_min < 0) {
                w_min = w_max = half;
            } else {
                float lo = half < w_min ? half : w_min, hi = half > w_max ? half : w_max;
                if (hi - lo > 0.7f)
                    break;
                w_min = lo;
                w_max = hi;
            }
            row += 1.0f;
        }
        if (w_min >= 0) {
            float half = 0.5f * (w_min + w_max);
            strip(x - half, y + y0, y + row, 2.0f * half, colour, opacity);
        }
    }
}

// A smooth, true circle shaded from top to bottom in 2px strips.
static void round_ramp(float x, float y, float radius, const Ramp *ramp) {
    const float step = 2.0f;
    for (float row = -radius; row < radius; row += step) {
        float y1 = row + step < radius ? row + step : radius;
        float middle = 0.5f * (row + y1), square = radius * radius - middle * middle;
        if (square <= 0)
            continue;
        float half = root(square);
        float along = (middle + radius) / (2.0f * radius);
        strip(x - half, y + row, y + y1, 2.0f * half, sample_ramp(ramp, along), 1.0f);
    }
}

static void round_grey(float x, float y, float radius, int top, int bottom) {
    Ramp r = {{(uint8_t)top, (uint8_t)top, (uint8_t)top},
              {(uint8_t)((top + bottom) / 2), (uint8_t)((top + bottom) / 2), (uint8_t)((top + bottom) / 2)},
              {(uint8_t)bottom, (uint8_t)bottom, (uint8_t)bottom}};
    round_ramp(x, y, radius, &r);
}

// Draws one of the HUD's own loaded 3D icons (201 = icon_back_blue, 200 = icon_back_green).
static int hud_icon(int index, float x, float y, float size, float away) {
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x7731fc);
    if (!level)
        return 0;
    const void *object = level + 0x76c + 16 * index;
    if (!MOD_GAME(int, 0x4bd2f0, (const void *))(object))
        return 0;
    float place[16] = {size, 0, 0, 0, 0, size, 0, 0, 0, 0, size, 0,
                       (x / 320.0f - 1.0f) * MOD_VALUE(float, 0x32913e0),
                       (1.0f - y / 240.0f) * MOD_VALUE(float, 0x3293b20), away, 1.0f};
    MOD_GAME(void, 0x4965f0, (float *, const float *, const void *))(place, place, (const void *)0x338f7e0);
    MOD_GAME(int, 0x4b6040, (const void *, const float *, float))(object, place, 1.0f);
    return 1;
}

static void fallback_ring(int player, float x, float y) {
    static const uint32_t rings[2] = {MOD_RGB(0, 76, 253), MOD_RGB(22, 196, 0)};
    static const Ramp wells[2] = {
        {{36, 44, 82}, {30, 36, 68}, {22, 28, 54}},
        {{28, 60, 36}, {22, 50, 30}, {16, 38, 22}},
    };
    solid_disc(x, y, 23.5f, MOD_RGB(0, 0, 0), disc16, 8);
    solid_disc(x, y, 22.0f, rings[player], disc16, 8);
    solid_disc(x, y, 19.2f, MOD_RGB(0, 0, 0), disc16, 8);
    round_ramp(x, y, 17.8f, &wells[player]);
}

static void controller(int player, float centre_y) {
    const ModPad *pad = &state->pads[player];
    float side = player ? -1.0f : 1.0f;
    float stick = 320.0f + side * (STICK_X - 320.0f);

    if (!hud_icon(player ? 200 : 201, stick, centre_y, RING, 1.001f))
        fallback_ring(player, stick, centre_y);
    // Soft darkened socket inside the portrait ring so the shaded cap sits in a recessed well.
    soft_disc(stick, centre_y, 17.5f, MOD_RGB(0, 0, 0), 0.38f);

    // Map the game's square-shaped stick [-22, 22] back onto the round gate at the same angle.
    float dx = 0, dy = 0;
    int tilted = pad->x || pad->y;
    if (tilted) {
        float px = (float)pad->x, py = (float)pad->y;
        float ax = __builtin_fabsf(px), ay = __builtin_fabsf(py);
        float larger = ax > ay ? ax : ay;
        float len = __builtin_sqrtf(px * px + py * py);
        float travel = larger * TRAVEL / REACH;
        dx = px / len * travel;
        dy = py / len * travel;
    }
    float kx = stick + dx, ky = centre_y + dy;
    // Shaded concave thumbstick cap with cast shadow and crisp round outline (brightens when tilted).
    solid_disc(kx, ky + 1.0f, 11.5f, MOD_RGB(0, 0, 0), disc10, 5);
    round_grey(kx, ky, 10.0f, tilted ? 255 : 172, tilted ? 160 : 90);
    round_grey(kx, ky, 6.8f, tilted ? 150 : 80, tilted ? 240 : 152);
    round_grey(kx, ky, 5.2f, tilted ? 238 : 154, tilted ? 206 : 126);

    // Pause button: plain shaded grey circle between the stick and the action cluster (no icon).
    float start = 320.0f + side * (START_X - 320.0f);
    int paused = (pad->buttons & MOD_PAUSE) != 0;
    float pr = paused ? 9.775f : 8.5f;
    solid_disc(start, centre_y + 0.8f, pr + 2.0f, MOD_RGB(0, 0, 0), disc10, 5);
    round_ramp(start, centre_y, pr, paused ? &PAUSE_HELD : &PAUSE_REST);

    // Glossy round action buttons: dim-but-solid at rest, grow and brighten when pressed.
    float bx_base = 320.0f + side * (BUTTONS_X - 320.0f);
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
        int held = (pad->buttons & buttons[i].button) != 0;
        float bx = bx_base + buttons[i].dx;
        float by = centre_y + buttons[i].dy;
        float r = buttons[i].radius * (held ? 1.15f : 1.0f);
        float tsize = buttons[i].text * (held ? 1.15f : 1.0f);
        const float (*pairs)[2] = i == 0 ? disc12 : disc10;
        unsigned count = i == 0 ? 6 : 5;
        solid_disc(bx, by + 0.8f, r + 2.0f, MOD_RGB(0, 0, 0), pairs, count);
        if (held)
            solid_disc(bx, by, r + 0.7f, MOD_RGB(255, 255, 255), pairs, count);
        round_ramp(bx, by, r - (held ? 0.5f : 0.0f), held ? &buttons[i].held : &buttons[i].rest);
        mod_text(bx, by - 27.5f * tsize, tsize, held ? MOD_RGB(255, 255, 255) : buttons[i].rest_letter,
                 MOD_ALIGN_CENTRE, buttons[i].letter);
    }
}

static int playing(int player) {
    const uint8_t *object = MOD_VALUE(const uint8_t *, 0x78b294 + 4 * player);
    return object && object[0x204] & 0x80;
}

static void step(const ModStep *now) { memcpy(state->pads, now->pads, sizeof(state->pads)); }

// Skip only the in-game bottom hint draw call (0x480b31 -> 0x4803c0); hint state, timers, "already shown"
// flags and sounds still run untouched in 0x47f930/0x47fa80 so co-op rooms never desync.
static void skip_hint(void) {}

static void draw(void) {
    // Follow the game's HUD draw (0x47fe40, fn_800D756C) and slide (0x79a748, driven by 0x47e3d0):
    // hide in cutscenes, fades, non-HUD levels, and when the top HUD has slid off-screen.
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x7731fc);
    const uint8_t *info = level ? *(const uint8_t *const *)(level + 0x1a8) : NULL;
    float slide = MOD_VALUE(float, 0x79a748);
    if (MOD_VALUE(uint32_t, 0x32a02e8) || MOD_VALUE(float, 0x7732d0) != -0.1f || !info ||
        (*(const uint32_t *)(info + 4) & 0x4002) != 2 || !(slide > 0.0f))
        return;
    if (slide > 1.0f)
        slide = 1.0f;
    float s2 = slide * slide;
    float shown = slide * (1.5707963f - s2 * (0.6459640f - s2 * 0.0796926f)); // First quarter of a sine.
    float centre_y = CENTRE_Y + (1.0f - shown) * (OFFSCREEN_Y - CENTRE_Y);
    for (int player = 0; player < 2; ++player)
        if (playing(player))
            controller(player, centre_y);
}

static const ModChange changes[] = {MOD_CALL(0x480b31, 0x4803c0, skip_hint)};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step, .draw = draw};
