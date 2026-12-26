// SPDX-License-Identifier: GPL-2.0-or-later
// Shows each player's stick and buttons with the game's own ring and button prompts.
#include "mod.h"

typedef struct {
    ModPad pads[2];
} State;
MOD_KEEP(State, state);

// The HUD's portraits are 72 from the sides and 61 from the top.
static const float STICK_X = 72, CENTRE_Y = 419;
// The stick's ring, pause and the nearest button are as far apart as A is from B, X and Y, edge to edge.
static const float START_X = 114.75f;
// The buttons reach further left of A than right, so the gaps match only if the two A's aren't mirrored.
static const float A_X[2] = {175.25f, 468.5f};
static const float SHOULDER_Y = 419 - 48.5f;
static const float RING = 0.16f; // The size of a portrait's ring.
static const float TRAVEL = 13;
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

// A held one is bright and a little larger, about its middle: MIDDLE is how far down that is at size 1.
static void key(float x, float y, float size, float middle, const char *text, uint32_t rest, int held) {
    if (held)
        size *= 1.25f;
    mod_text(x, y - middle * size, size, held ? HELD : rest, MOD_ALIGN_CENTRE, text);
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
    for (int i = 0; i <= 2 * STEPS + 1; ++i) { // One more joins the top.
        int half = i <= STEPS ? i : i <= 2 * STEPS ? 2 * STEPS - i : 0;
        float down = half < 6 ? -SINE[6 - half] : SINE[half - 6];
        int right = i <= STEPS || i > 2 * STEPS;
        float across = right ? SINE[half] : -SINE[half], middle = right ? x + extra : x - extra;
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
    key(x, y, 0.26f, 29, text, REST, held);
}

// Whether the game keeps this picture as the still behind the pause menu. Its ring shows for the whole pause,
// as the game draws no objects over it. The rest would show through what is drawn over it.
#define KEPT_AS_STILL MOD_VALUE(int, 0x80407f5c)

static void controller(int player) {
    const ModPad *pad = &state->pads[player];
    float stick = player ? 640 - STICK_X : STICK_X, centre = CENTRE_Y;
    // The ring is drawn a little up and towards the middle of the screen from where it is put.
    icon(player ? 200 : 201, player ? stick + 0.75f : stick - 0.75f, centre + 1, RING, 1.001f);
    if (KEPT_AS_STILL)
        return;
    round(stick, centre, 19.5f, 0, 0, 0, 0.35f);
    int tilted = pad->x || pad->y;
    float x = stick + pad->x * TRAVEL / 22, y = centre + pad->y * TRAVEL / 22;
    round(x, y + 1, 12, 0, 0, 0, 1);
    round(x, y, 10.5f, 0, tilted ? 255 : 170, tilted ? 160 : 90, 1);
    round(x, y, 7, 0, tilted ? 150 : 80, tilted ? 240 : 150, 1);
    round(x, y, 5.5f, 0, tilted ? 235 : 150, tilted ? 205 : 125, 1);

    float start = player ? 640 - START_X : START_X;
    button(start, centre, 8, 0, pad->buttons & MOD_PAUSE);
    uint32_t bars = pad->buttons & MOD_PAUSE ? MOD_RGB(20, 20, 20) : MOD_RGB(190, 190, 190);
    mod_box(start - 3.5f, centre - 4, 2.5f, 8, bars, 1);
    mod_box(start + 1, centre - 4, 2.5f, 8, bars, 1);

    float a = A_X[player], y_of_a = centre + 5;
    key(a, y_of_a, 0.7f, 32, MOD_GLYPH_A, REST, pad->buttons & MOD_JUMP);
    key(a - 31.5f, y_of_a + 13, 0.5f, 32, MOD_GLYPH_B, REST_RED, pad->buttons & MOD_ATTACK);
    key(a + 29.5f, y_of_a - 7, 0.55f, 32, MOD_GLYPH_X, REST, pad->buttons & MOD_SPECIAL);
    key(a - 15.25f, y_of_a - 25.75f, 0.55f, 32, MOD_GLYPH_Y, REST, pad->buttons & MOD_TAG);
    shoulder(stick, SHOULDER_Y, "L", pad->buttons & MOD_L);
    shoulder(a - 19.5f, SHOULDER_Y, "Z", pad->buttons & MOD_Z);
    shoulder(a + 16, SHOULDER_Y, "R", pad->buttons & MOD_R);
}

// The hint keeps its state, time and sounds, as the game sees to those elsewhere.
static void no_hint(void) {}

static void step(const ModStep *now) {
    memcpy(state->pads, now->pads, sizeof(state->pads));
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

// The game writes its hints across the display.
static const ModChange changes[] = {MOD_CALL(0x800d85c4, 0x800d8b70, no_hint)};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step, .draw = draw};
