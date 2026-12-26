// SPDX-License-Identifier: GPL-2.0-or-later
// Shows each player's stick and buttons with the game's own ring and button prompts.
#include "mod.h"

// PADStatus: the buttons as the pad has them, then the stick with right and up positive.
enum { A = 0x100, B = 0x200, X = 0x400, Y = 0x800, START = 0x1000, Z = 0x10, R = 0x20, L = 0x40 };
typedef struct {
    uint16_t buttons;
    int8_t x, y;
} Pad;
_Static_assert(sizeof(Pad) == 4, "the start of PADStatus");

typedef struct {
    Pad pads[2];
} State;
MOD_KEEP(State, state);

// The HUD's portraits are 72 from the sides and 61 from the top. Player 2 mirrors Player 1.
static const float STICK_X = 72, START_X = 114, BUTTONS_X = 164, CENTRE_Y = 419;
static const float RING = 0.16f; // The size of a portrait's ring.
static const float TRAVEL = 13, REACH = 72; // The game holds the stick to 72.
static const uint32_t REST = MOD_RGB(140, 140, 140), HELD = MOD_RGB(255, 255, 255);
static const uint32_t REST_RED = MOD_RGB(105, 105, 105); // B stands out more at rest than the rest.

// An object the HUD has loaded, facing the screen.
static void icon(int index, float x, float y, float size, float away) {
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x80409410);
    const void *object = level + 0x76c + 16 * index;
    if (!level || !MOD_GAME(int, 0x800130f4, (const void *))(object))
        return;
    float place[16] = {size, 0, 0, 0, 0, size, 0, 0, 0, 0, size, 0,
                       (x / 320 - 1) * MOD_VALUE(float, 0x8040b098),
                       (1 - y / 240) * MOD_VALUE(float, 0x8040b094), away, 1};
    MOD_GAME(void, 0x8000d134, (float *, const float *, const void *))(place, place, (const void *)0x80313268);
    MOD_GAME(int, 0x800272a0, (const void *, const float *, float))(object, place, 1);
}

// Centred on both axes. A held one is bright and a little larger.
static void key(float x, float y, float size, const char *text, uint32_t rest, int held) {
    if (held)
        size *= 1.25f;
    mod_text(x, y - 27 * size, size, held ? HELD : rest, MOD_ALIGN_CENTRE, text);
}

static uint32_t grey(float level, float opacity) {
    unsigned part = (unsigned)level;
    return (unsigned)(128 * opacity) << 24 | part << 16 | part << 8 | part; // Opacity is doubled later.
}

static void corner(float x, float y, uint32_t colour) {
    MOD_GAME(void, 0x80037788, (uint32_t))(colour);
    MOD_GAME(void, 0x800377ac, (float, float, float))(x, y * 224 / 480, 0);
}

static void begin(void) {
    uint8_t *material = MOD_VALUE(uint8_t *, 0x8040a638); // What mod_box draws with.
    if (material[0xc0] != 1) {
        material[0xc0] = 1;
        MOD_GAME(void, 0x80024cd4, (void *))(material);
    }
    MOD_GAME(void, 0x800374c8, (int, int, void *))(1, 7, material); // A strip of triangles.
    MOD_GAME(void, 0x8003777c, (float, float))(0, 0);
}

// A disc, or with extra width a pill, shaded from its top to its bottom, with a soft edge. Boxes in
// rows look the same, but every row costs as much as a whole strip.
static void round(float x, float y, float radius, float extra, float top, float bottom, float opacity) {
    enum { STEPS = 12 };
    static const float SINE[STEPS + 1] = {0,         0.258819f, 0.5f,      0.707107f, 0.866025f, 0.965926f, 1,
                                          0.965926f, 0.866025f, 0.707107f, 0.5f,      0.258819f, 0};
    float inner = radius - 0.5f, outer = radius + 0.5f;
    begin();
    for (int i = 0; i <= STEPS; ++i) {
        float down = i < 6 ? -SINE[6 - i] : SINE[i - 6];
        uint32_t colour = grey(top + (bottom - top) * (1 + down) / 2, opacity);
        corner(x - extra - SINE[i] * inner, y + down * inner, colour);
        corner(x + extra + SINE[i] * inner, y + down * inner, colour);
    }
    MOD_GAME(void, 0x80037864, (void))();
    begin();
    for (int i = 0; i <= 2 * STEPS; ++i) {
        int half = i <= STEPS ? i : 2 * STEPS - i;
        float down = half < 6 ? -SINE[6 - half] : SINE[half - 6];
        float across = i <= STEPS ? SINE[half] : -SINE[half], middle = i <= STEPS ? x + extra : x - extra;
        float level = top + (bottom - top) * (1 + down) / 2;
        corner(middle + across * inner, y + down * inner, grey(level, opacity));
        corner(middle + across * outer, y + down * outer, grey(level, 0));
    }
    MOD_GAME(void, 0x80037864, (void))();
}

// Start, L, R and Z have no prompts, so these match the grey X and Y.
static void button(float x, float y, float radius, float extra, int held) {
    if (held)
        radius *= 1.15f;
    round(x, y, radius + 2, extra, 0, 0, 1);
    round(x, y, radius, extra, held ? 245 : 125, held ? 120 : 65, 1);
}

static void shoulder(float x, float y, const char *text, int held) {
    button(x, y, 5.5f, 6, held);
    key(x, y, 0.26f, text, REST, held);
}

static void controller(int player) {
    const Pad *pad = &state->pads[player];
    float side = player ? -1 : 1;
    float stick = 320 + side * (STICK_X - 320);
    icon(player ? 200 : 201, stick, CENTRE_Y, RING, 1.001f);
    round(stick, CENTRE_Y, 18, 0, 0, 0, 0.35f);
    int tilted = pad->x || pad->y;
    float x = stick + pad->x * TRAVEL / REACH, y = CENTRE_Y - pad->y * TRAVEL / REACH;
    round(x, y + 1, 12, 0, 0, 0, 1);
    round(x, y, 10.5f, 0, tilted ? 255 : 170, tilted ? 160 : 90, 1);
    round(x, y, 7, 0, tilted ? 150 : 80, tilted ? 240 : 150, 1);
    round(x, y, 5.5f, 0, tilted ? 235 : 150, tilted ? 205 : 125, 1);

    float start = 320 + side * (START_X - 320);
    button(start, CENTRE_Y, 8, 0, pad->buttons & START);
    uint32_t bars = pad->buttons & START ? MOD_RGB(20, 20, 20) : MOD_RGB(190, 190, 190);
    mod_box(start - 3.5f, CENTRE_Y - 4, 2.5f, 8, bars, 1);
    mod_box(start + 1, CENTRE_Y - 4, 2.5f, 8, bars, 1);

    float buttons = 320 + side * (BUTTONS_X - 320);
    key(buttons, CENTRE_Y + 4, 0.7f, MOD_GLYPH_A, REST, pad->buttons & A);
    key(buttons - 24, CENTRE_Y + 14, 0.5f, MOD_GLYPH_B, REST_RED, pad->buttons & B);
    key(buttons + 25, CENTRE_Y, 0.55f, MOD_GLYPH_X, REST, pad->buttons & X);
    key(buttons - 5, CENTRE_Y - 23, 0.55f, MOD_GLYPH_Y, REST, pad->buttons & Y);
    shoulder(stick, CENTRE_Y - 38, "L", pad->buttons & L);
    shoulder(buttons - 5, CENTRE_Y - 45, "Z", pad->buttons & Z);
    shoulder(buttons + 25, CENTRE_Y - 38, "R", pad->buttons & R);
}

static void step(const ModStep *now) {
    (void)now;
    for (int player = 0; player < 2; ++player) {
        unsigned port = MOD_VALUE(unsigned, 0x8040a3c4 + 4 * player);
        if (port < 4)
            state->pads[player] = *(const Pad *)(0x802292c0 + 12 * port);
        else
            memset(&state->pads[player], 0, sizeof(Pad));
    }
}

static void draw(void) {
    // The HUD is away in scenes and fades, and in levels that aren't played. So is this.
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x80409410);
    if (MOD_VALUE(int, 0x8040afac) || MOD_VALUE(float, 0x80408f00) != -0.1f || !level ||
        (MOD_VALUE(uint32_t, MOD_VALUE(uint32_t, level + 0x1a8) + 4) & 0x4002) != 2)
        return;
    for (int player = 0; player < 2; ++player) {
        const uint8_t *object = MOD_VALUE(const uint8_t *, 0x801d5338 + 4 * player);
        if (object && (MOD_VALUE(uint32_t, object + 0x20c) & 0x01000000))
            controller(player);
    }
}

const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state), .step = step, .draw = draw};
