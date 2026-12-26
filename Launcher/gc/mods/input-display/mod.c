// SPDX-License-Identifier: GPL-2.0-or-later
// Shows each player's stick and buttons with the game's own ring and button prompts, and its own drawn to match.
#include "mod.h"

enum { BUTTONS = 8 }; // MOD_JUMP and so on, in the order of their bits.
typedef struct {
    ModPad pads[2];
    uint8_t held[2][BUTTONS]; // Steps since it was pressed, from 1, or 0.
    uint8_t left[2][BUTTONS]; // Steps of its fade that are left after it was let go.
    uint8_t tilt[2];          // The same for the stick.
    uint8_t in[2];            // How far a player's display has come in, up to IN.
} State;
MOD_KEEP(State, state);
enum { IN = 30, FADE = 8 };
// The size of a button on the steps after it is pressed, which ends at the last, and as it fades.
static const float POP[] = {1.2f, 1.3f, 1.28f, 1.24f, 1.2f}, LAND[FADE + 1] = {1, 1, 1, 1.01f, 1.02f, 1.04f, 1.06f, 1.09f, 1.12f};

// The HUD's portraits are 72 from the sides and 61 from the top.
static const float STICK_X = 72, CENTRE_Y = 419;
// The stick's ring, Start and the nearest button are as far apart as A is from B, X and Y, edge to edge.
static const float START_X = 114.75f;
// The buttons reach further left of A than right, so the gaps match only if the two A's aren't mirrored.
static const float A_X[2] = {175.25f, 468.5f};
static const float SHOULDER_Y = 419 - 49;
static const float RING = 0.16f; // The size of a portrait's ring.
static const float TRAVEL = 13;
static const float REST = 0.6f, REST_RED = 0.45f; // B stands out more at rest than the others.

// --- The art
// The empty parts of the sheet these go in, in texels.
enum { SHEET = 512 };
typedef struct {
    short x, y;            // The middle.
    signed char out; // How far the middle of either round end is from it.
    float radius;          // Of the outline.
    char letter;
} Art;
enum { ART_L, ART_Z, ART_R, ART_START, ART_STICK, ARTS };
static const Art arts[ARTS] = {
    {27, 495, 10, 14.4f, 'L'},  {81, 495, 10, 14.4f, 'Z'}, {135, 495, 10, 14.4f, 'R'},
    {181, 495, 0, 15, 0}, {488, 266, 0, 21, 'o'},
};

// Colours of the sheet's palette.
enum { CLEAR = 2, FAINT = 9, LIGHT = 7, HALF = 0, MOST = 4, NEARLY = 11, INK = 3, EDGE = 12, FLAT = 5,
       SHINE0 = 14, SHINE1 = 10, SHINE2 = 15, WHITE = 1 };

static float root(float value) {
    float guess = value > 1 ? value / 2 : 1;
    for (int i = 0; i < 12; ++i)
        guess = (guess + value / guess) / 2;
    return guess;
}

// How far a place is from a line.
static float away(float x, float y, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, length = dx * dx + dy * dy;
    float along = length ? ((x - x0) * dx + (y - y0) * dy) / length : 0;
    along = along < 0 ? 0 : along > 1 ? 1 : along;
    dx = x - x0 - along * dx, dy = y - y0 - along * dy;
    return root(dx * dx + dy * dy);
}

typedef struct { signed char x0, y0, x1, y1; } Line; // In half texels from the middle.
static const Line L[] = {{-5, -12, -5, 12}, {-5, 12, 6, 12}};
static const Line Z[] = {{-7, -12, 7, -12}, {7, -12, -7, 12}, {-7, 12, 7, 12}};
static const Line R[] = {{-7, -12, -7, 12}, {-7, -12, 3, -12}, {3, -12, 6, -9}, {6, -9, 6, -4}, {6, -4, 3, -1},
                         {3, -1, -7, -1},   {0, 0, 7, 12}};

static float letter(char which, float x, float y) {
    const Line *line = which == 'L' ? L : which == 'Z' ? Z : R;
    int count = which == 'L' ? 2 : which == 'Z' ? 3 : 7;
    float nearest = 99;
    for (int i = 0; i < count; ++i) {
        float d = away(x, y, line[i].x0 / 2.0f, line[i].y0 / 2.0f, line[i].x1 / 2.0f, line[i].y1 / 2.0f);
        nearest = d < nearest ? d : nearest;
    }
    return nearest;
}

static int texel(const Art *art, float x, float y) {
    float off = away(x, y, -art->out, 0, art->out, 0), edge = art->radius - off;
    if (edge < 1.4f) // The outline is soft outside.
        return edge < -1.2f ? CLEAR : edge < -0.6f ? FAINT : edge < -0.1f ? LIGHT : edge < 0.4f ? HALF
             : edge < 0.9f ? MOST : NEARLY;
    // The light is from the upper left, so the outline is thicker at the lower right.
    float inside = art->radius - 3.2f, side = x > art->out ? x - art->out : x < -art->out ? x + art->out : 0;
    float face = inside - away(x + 0.7f, y + 0.8f, -art->out, 0, art->out, 0);
    float lit = off > 0.1f ? (side * -0.6f + y * -0.8f) / off : 0;
    if (face < 0)
        return INK;
    if (art->letter == 'o') { // The stick's cap is hollow, so it's lit the other way around.
        if (off > 10 && off < 12)
            return lit > -0.1f ? EDGE : lit > -0.6f ? SHINE0 : SHINE1;
    } else if (art->letter) {
        float ink = letter(art->letter, x, y);
        if (ink < 1.1f)
            return WHITE;
        if (ink < 1.5f)
            return SHINE0;
        if (letter(art->letter, x + 1, y + 0.7f) < 1.2f)
            return EDGE;
    }
    // A pale crescent, brightest in the middle.
    float shine = away(x - 1.3f, y - 1.7f, -art->out, 0, art->out, 0) - inside;
    if (shine > 0 && lit > 0.1f)
        return shine < 0.8f || lit < 0.4f ? SHINE0 : face < 0.8f || lit < 0.7f ? SHINE1 : lit < 0.86f ? SHINE2 : WHITE;
    return face < 1.4f && lit < 0.1f ? EDGE : FLAT;
}

static void paint(uint8_t *sheet) {
    for (int i = 0; i < ARTS; ++i) {
        const Art *art = &arts[i];
        int wide = art->out + (int)art->radius + 3, tall = (int)art->radius + 2;
        for (int y = art->y - tall; y <= art->y + tall && y < SHEET; ++y)
            for (int x = art->x - wide; x <= art->x + wide && x < SHEET; ++x) {
                uint8_t *two = sheet + ((y / 8 * (SHEET / 8) + x / 8) * 8 + y % 8) * 4 + x % 8 / 2;
                int colour = texel(art, x - art->x, y - art->y);
                *two = x & 1 ? (*two & 0xf0) | colour : (*two & 0x0f) | colour << 4;
            }
    }
}

static uint32_t grey(float bright, float most) {
    unsigned part = (unsigned)(most * bright);
    return MOD_RGB(part, part, part);
}

// The sheet of the game's font, which holds its button prompts, or null.
static uint8_t *font_sheet(void) {
    const uint8_t *font = MOD_VALUE(const uint8_t *, 0x80408c7c);
    if (!font)
        return 0;
    uint32_t id = MOD_VALUE(uint32_t, MOD_VALUE(uint32_t, font + 0x40) + 0xf4);
    const uint8_t *texture = id ? MOD_VALUE(const uint8_t *, 0x8021fcb0 + 4 * (id - 1)) : 0;
    if (!texture || MOD_VALUE(uint16_t, texture + 4) != SHEET || MOD_VALUE(uint16_t, texture + 6) != SHEET)
        return 0;
    return MOD_VALUE(uint8_t *, texture + 0xc);
}

// One of the drawings, about its middle, the way the game draws a letter.
static void sprite(int which, float x, float y, float size, float tall, float bright) {
    const Art *art = &arts[which];
    float wide = art->out + (int)art->radius + 2, high = (int)art->radius + 2;
    const uint8_t *font = MOD_VALUE(const uint8_t *, 0x80408c7c);
    if (!font)
        return;
    MOD_GAME(void, 0x800374c8, (int, int, void *))(4, 7, MOD_VALUE(void *, font + 0x40));
    for (int i = 0; i < 4; ++i) {
        float right = i == 1 || i == 2 ? wide : -wide, down = i >= 2 ? high : -high;
        MOD_GAME(void, 0x8003777c, (float, float))((art->x + 0.5f + right) / SHEET, (art->y + 0.5f + down) / SHEET);
        MOD_GAME(void, 0x80037788, (uint32_t))(128u << 24 | grey(bright, 128)); // Doubled later.
        MOD_GAME(void, 0x800377ac, (float, float, float))(x + right * size, (y + down * size * tall) * 224 / 480, 0);
    }
    MOD_GAME(void, 0x80037864, (void))();
}

// --- The display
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

// How large and bright a button is. A press is at its brightest at once.
static float look(int player, int button, float rest, float *bright) {
    int held = state->held[player][button], left = state->left[player][button];
    *bright = held ? 1 : rest + (0.8f - rest) * left / FADE;
    return held ? POP[held - 1] : LAND[left];
}

// One of the game's prompts. The middle of it is 32 down at size 1.
static void prompt(int player, int button, float x, float y, float size, float rest, const char *text) {
    float bright;
    size *= look(player, button, rest, &bright);
    mod_text(x, y - 32 * size, size, grey(bright, 255), MOD_ALIGN_CENTRE, text);
}

// One of the mod's, with its texels as large as a prompt's of the same size.
static void drawn(int player, int button, float x, float y, float size, int which) {
    float bright;
    size *= look(player, button, REST, &bright);
    sprite(which, x, y, size * 1.0227f, 1.106f, bright);
}

// Whether the game keeps this picture as the still behind the pause menu. Its ring shows for the whole pause,
// as the game draws no objects over it. The rest would show through what is drawn over it.
#define KEPT_AS_STILL MOD_VALUE(int, 0x80407f5c)

static void controller(int player, float down) {
    const ModPad *pad = &state->pads[player];
    float stick = player ? 640 - STICK_X : STICK_X, centre = CENTRE_Y + down;
    // The ring is drawn a little up and towards the middle of the screen from where it is put.
    icon(player ? 200 : 201, player ? stick + 0.75f : stick - 0.75f, centre + 1, RING, 1.001f);
    if (KEPT_AS_STILL)
        return;
    float bright = pad->x || pad->y ? 1 : REST + (0.8f - REST) * state->tilt[player] / FADE;
    sprite(ART_STICK, stick + pad->x * TRAVEL / 22, centre + pad->y * TRAVEL / 22, 0.56f, 1.03f,
           bright);
    drawn(player, 4, player ? 640 - START_X : START_X, centre, 0.65f, ART_START);

    float a = A_X[player], y = centre + 5, shoulders = SHOULDER_Y + down;
    prompt(player, 0, a, y, 0.7f, REST, MOD_GLYPH_A);
    prompt(player, 1, a - 31.5f, y + 13, 0.5f, REST_RED, MOD_GLYPH_B);
    prompt(player, 2, a + 29.5f, y - 7, 0.55f, REST, MOD_GLYPH_X);
    prompt(player, 3, a - 15.25f, y - 25.75f, 0.55f, REST, MOD_GLYPH_Y);
    drawn(player, 5, stick, shoulders, 0.52f, ART_L);
    drawn(player, 7, a - 18.5f, shoulders, 0.52f, ART_Z);
    drawn(player, 6, a + 15.5f, shoulders, 0.52f, ART_R);
}

// The hint keeps its state, time and sounds, as the game sees to those elsewhere.
static void no_hint(void) {}

static int playing(int player) {
    const uint8_t *object = MOD_VALUE(const uint8_t *, 0x801d5338 + 4 * player);
    return object && (MOD_VALUE(uint32_t, object + 0x20c) & 0x01000000);
}

static void step(const ModStep *now) {
    uint8_t *sheet = font_sheet();
    // The middle of L is clear until the drawings are in, and again if the game loads its font again.
    if (sheet && MOD_VALUE(uint32_t, sheet + ((495 / 8 * 64 + 27 / 8) * 8 + 495 % 8) * 4) == 0x22222222) {
        paint(sheet);
        MOD_GAME(void, 0x8015d900, (void *, uint32_t))(sheet, SHEET * SHEET / 2);
    }
    memcpy(state->pads, now->pads, sizeof(state->pads));
    for (int player = 0; player < 2; ++player) {
        const ModPad *pad = &state->pads[player];
        for (int i = 0; i < BUTTONS; ++i) {
            uint8_t *held = &state->held[player][i], *left = &state->left[player][i];
            if (pad->buttons & MOD_JUMP << i) {
                *held += *held < sizeof(POP) / sizeof(*POP);
                *left = FADE + 1;
            } else {
                *held = 0;
                *left -= *left > 0;
            }
        }
        state->tilt[player] = pad->x || pad->y ? FADE + 1 : state->tilt[player] - (state->tilt[player] > 0);
        uint8_t *in = &state->in[player];
        *in = playing(player) ? *in + (*in < IN) : *in - (*in > 0);
    }
}

// How far below its place something is that has come in by PART, as the HUD does from the top.
static float below(float part) {
    float turn = part * 1.570796f, square = turn * turn;
    return 122.4f * (1 - turn * (1 - square / 6 * (1 - square / 20 * (1 - square / 42))));
}

static void draw(void) {
    // The HUD is away in scenes and fades, and in levels that aren't played. So is this.
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x80409410);
    if (MOD_VALUE(int, 0x8040afac) || MOD_VALUE(float, 0x80408f00) != -0.1f || !level ||
        (MOD_VALUE(uint32_t, MOD_VALUE(uint32_t, level + 0x1a8) + 4) & 0x4002) != 2)
        return;
    float hud = below(MOD_VALUE(float, 0x8040a6bc));
    for (int player = 0; player < 2; ++player)
        if (state->in[player]) {
            float down = below((float)state->in[player] / IN);
            controller(player, down > hud ? down : hud);
        }
}

// The game writes its hints across the display.
static const ModChange changes[] = {MOD_CALL(0x800d85c4, 0x800d8b70, no_hint)};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step, .draw = draw};
