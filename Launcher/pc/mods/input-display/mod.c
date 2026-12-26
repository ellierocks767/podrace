// SPDX-License-Identifier: GPL-2.0-or-later
// Shows each player's stick and buttons with the game's own portrait ring, and GameCube's buttons, drawn to match its art.
#include "mod.h"

enum { BUTTONS = 7 }; // MOD_JUMP to MOD_R, in the order of their bits.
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
static const float POP[] = {1.2f, 1.3f, 1.28f, 1.24f, 1.2f};
static const float LAND[FADE + 1] = {1, 1, 1, 1.01f, 1.02f, 1.04f, 1.06f, 1.09f, 1.12f};

// The HUD's portraits are 72 from the sides and 61 from the top. All of this is as on GameCube.
static const float STICK_X = 72, CENTRE_Y = 419, START_X = 114.75f;
// The buttons reach further left of A than right, so the gaps match only if the two A's aren't mirrored.
static const float A_X[2] = {175.25f, 468.5f};
static const float SHOULDER_Y = 378.25f; // L is as far from the ring as well, and R from Y.
static const float RING = 0.16f; // The size of a portrait's ring.
static const float TRAVEL = 13;
static const float REST = 0.6f, REST_RED = 0.45f; // B stands out more at rest than the others.
static const uint32_t WHITE = MOD_RGB(255, 255, 255);

// --- The art, in parts of the sheet of the game's font that none of its characters use
enum { SHEET = 1024, FORMAT = 26 }; // D3DFMT_A4R4G4B4
typedef struct { int left, top, right, bottom; } Area; // RECT
static const Area areas[] = {{708, 0, 848, 48}, {0, 1008, 120, 1024}};

typedef struct { float x, y; } Point;
typedef struct {
    float x, y, wide, high; // The middle, and how far it goes from there, in texels.
    float radius, rim;      // Of the outline, and how thick that is.
    Point bend[3];          // The line its outline is around.
    const signed char (*letter)[4]; // Lines of it, in tenths of a texel, up to one of no length.
    Point at;
} Art;
static const signed char A[][4] = {{-44, 57, 0, -57}, {0, -57, 44, 57}, {-29, 22, 29, 22}, {0}};
static const signed char B[][4] = {{-41, -56, -41, 56}, {-41, -56, 15, -56}, {15, -56, 34, -42}, {34, -42, 34, -18},
                                   {34, -18, 15, -3},   {-41, -3, 18, -3},   {18, -3, 40, 13},   {40, 13, 40, 40},
                                   {40, 40, 18, 56},    {18, 56, -41, 56},   {0}};
static const signed char X[][4] = {{-31, -49, 31, 49}, {31, -49, -31, 49}, {0}};
static const signed char Y[][4] = {{-31, -49, 0, 2}, {31, -49, 0, 2}, {0, 2, 0, 49}, {0}};
static const signed char L[][4] = {{-24, -57, -24, 57}, {-24, 57, 29, 57}, {0}};
static const signed char R[][4] = {{-33, -57, -33, 57}, {-33, -57, 14, -57}, {14, -57, 29, -43}, {29, -43, 29, -19},
                                   {29, -19, 14, -5},   {14, -5, -33, -5},   {0, 0, 33, 57},     {0}};
enum { ART_DISC, ART_X, ART_Y, ART_START, ART_CAP, ART_SHINE, ART_SHOULDER, ART_A, ART_B, ART_L, ART_R, ARTS };
static const Art arts[ARTS] = {
    [ART_DISC] = {730, 22, 22, 22, .radius = 20.5f, .rim = 2.9f},
    [ART_X] = {765, 18, 13, 18, 9.1f, 2.4f, {{-2.1f, -7}, {1.1f, 0}, {2.1f, 7}}, X, {-0.4f, 0.4f}},
    [ART_Y] = {796.5f, 15, 18.5f, 15, 9.1f, 2.4f, {{-8.2f, 4.7f}, {-0.6f, -0.9f}, {8.2f, -4.7f}}, Y, {-0.9f, -0.2f}},
    [ART_START] = {831.5f, 36.5f, 11.5f, 11.5f, .radius = 10, .rim = 2.1f},
    [ART_CAP] = {831.5f, 12.5f, 12.5f, 12.5f, .radius = 11.3f, .rim = 1.7f},
    [ART_SHINE] = {796.5f, 39, 14, 9, .letter = NULL},
    [ART_A] = {12, 1016, 10, 8, .letter = A},
    [ART_B] = {34, 1016, 10, 8, .letter = B},
    [ART_L] = {56, 1016, 10, 8, .letter = L},
    [ART_R] = {78, 1016, 10, 8, .letter = R},
    [ART_SHOULDER] = {104, 1016, 14, 8, 7.2f, 1.6f, {{-5, 0}, {0, 0}, {5, 0}}, NULL, {0, 0}},
};
// The shine is the disc's, but smaller, and this far from its middle.
static const float SHINE = 0.9f, SHINE_X = -5.2f, SHINE_Y = -9.4f;

static float clamp(float value) { return value < 0 ? 0 : value > 1 ? 1 : value; }

// The way to a place from the nearest of a line.
static Point from(float x, float y, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, length = dx * dx + dy * dy;
    float along = length ? clamp(((x - x0) * dx + (y - y0) * dy) / length) : 0;
    return (Point){x - x0 - along * dx, y - y0 - along * dy};
}

static float length(Point p) { return __builtin_sqrtf(p.x * p.x + p.y * p.y); }

static Point middle(const Art *art, float x, float y) {
    const Point *b = art->bend;
    Point one = from(x, y, b[0].x, b[0].y, b[1].x, b[1].y), two = from(x, y, b[1].x, b[1].y, b[2].x, b[2].y);
    return length(one) < length(two) ? one : two;
}

static float letter(const Art *art, float x, float y) {
    float nearest = 99;
    for (const signed char *line = art->letter[0]; line[0] || line[1] || line[2] || line[3]; line += 4) {
        float far = length(from(x - art->at.x, y - art->at.y, line[0] / 10.0f, line[1] / 10.0f, line[2] / 10.0f,
                                line[3] / 10.0f));
        nearest = far < nearest ? far : nearest;
    }
    return nearest;
}

typedef struct { float shade, alpha; } Texel;

static Texel over(Texel below, float shade, float alpha) {
    float left = below.alpha * (1 - alpha), all = alpha + left;
    return (Texel){all > 0 ? (shade * alpha + below.shade * left) / all : shade, all};
}

// White, with a soft shade to the left as the light is from there.
static Texel write(Texel below, const Art *art, float ink, float x, float y) {
    below = over(below, 0.2f, 0.6f * clamp(ink + 0.7f - letter(art, x + 0.6f, y)));
    return over(below, 1, clamp(ink + 0.5f - letter(art, x, y)));
}

// One place of a drawing. The light is from the upper left.
static Texel texel(int which, float x, float y) {
    const Art *art = &arts[which];
    if (which >= ART_A)
        return write((Texel){0}, art, 1.25f, x, y);
    if (which == ART_SHINE)
        art = &arts[ART_DISC], x = x / SHINE + SHINE_X, y = y / SHINE + SHINE_Y;
    Point way = middle(art, x, y);
    float off = length(way), lit = off > 0.1f ? (way.x * -0.6f + way.y * -0.8f) / off : 0;
    // The face sits up and to the left, so the outline is thicker at the lower right.
    float rim = art->rim, inside = art->radius - rim;
    float face = inside - length(middle(art, x + rim * 0.22f, y + rim * 0.25f));
    // A pale crescent, brightest in the middle.
    float shine = length(middle(art, x - rim * 0.41f, y - rim * 0.53f)) - inside;
    shine = clamp(shine + 0.5f) * clamp(face + 0.5f);
    if (which == ART_SHINE)
        return (Texel){0.65f + 0.35f * clamp((lit - 0.6f) * 4), shine * clamp((lit - 0.55f) * 8)};
    Texel all = {0.07f, clamp((art->radius - off) / 1.4f + 0.5f)}; // Soft outside.
    if (which == ART_DISC)
        return over(all, 1, clamp(face + 0.5f)); // Its colour comes later.
    all = over(all, 0.533f - 0.2f * clamp(1.6f - face) * clamp((0.1f - lit) * 4), clamp(face + 0.5f));
    all = over(all, 0.7f + 0.3f * clamp((lit - 0.4f) * 2.5f), shine * clamp((lit - 0.1f) * 3));
    if (which == ART_CAP) { // Its hollow is lit the other way around.
        float groove = clamp(1.05f - __builtin_fabsf(off - 5.9f));
        all = over(all, lit > 0 ? 0.33f : 0.8f, groove * clamp(__builtin_fabsf(lit) * 2));
    }
    return art->letter ? write(all, art, 1.1f, x, y) : all;
}

typedef struct { int pitch; uint8_t *bits; } Locked; // D3DLOCKED_RECT
typedef struct { unsigned format, type, usage, pool, samples, quality, width, height; } Surface; // D3DSURFACE_DESC
#define TEXTURE(SLOT, ...) ((long(__stdcall *)(void *, __VA_ARGS__))(*(void ***)texture)[SLOT])
#define LEVELS(TEXTURE_) ((unsigned(__stdcall *)(void *))(*(void ***)(TEXTURE_))[13])(TEXTURE_)

// The sheet, an IDirect3DTexture9, or null. PC keeps a table of textures by the number in a material.
static void *font_sheet(void) {
    const uint8_t *font = MOD_VALUE(const uint8_t *, 0x2ee6304);
    const uint8_t *material = font ? MOD_VALUE(const uint8_t *, font + 0x40) : NULL;
    int id = material ? MOD_VALUE(int16_t, material + 0x78) : 0;
    return id > 0 && id <= 3000 ? MOD_VALUE(void *, 0x32ee194 + 48 * id) : NULL;
}

// Each smaller copy of the sheet is drawn from the same art, a square of texels for each of its own.
static void paint(void *texture, unsigned level, const Area *whole) {
    int across = 1 << level;
    Area area = {whole->left >> level, whole->top >> level, whole->right >> level, whole->bottom >> level};
    Locked locked;
    if (TEXTURE(19, unsigned, Locked *, const Area *, unsigned)(texture, level, &locked, &area, 0) < 0)
        return;
    for (int row = 0; row < area.bottom - area.top; ++row)
        for (int column = 0; column < area.right - area.left; ++column) {
            float shade = 0, alpha = 0;
            for (int i = 0; i < across * across; ++i) {
                float x = whole->left + column * across + i % across + 0.5f;
                float y = whole->top + row * across + i / across + 0.5f;
                for (int which = 0; which < ARTS; ++which) {
                    const Art *art = &arts[which];
                    if (__builtin_fabsf(x - art->x) > art->wide || __builtin_fabsf(y - art->y) > art->high)
                        continue;
                    Texel one = texel(which, x - art->x, y - art->y);
                    shade += one.shade * one.alpha, alpha += one.alpha;
                    break;
                }
            }
            unsigned grey = alpha > 0 ? (unsigned)(clamp(shade / alpha) * 15 + 0.5f) : 0;
            unsigned solid = (unsigned)(alpha / (across * across) * 15 + 0.5f);
            ((uint16_t *)(locked.bits + row * locked.pitch))[column] = solid << 12 | grey << 8 | grey << 4 | grey;
        }
    TEXTURE(20, unsigned)(texture, level);
}

// Whether the sheet holds the drawings: the middle of the disc is clear until they are in, and again if
// the game loads its font again.
static int painted(void *texture) {
    Area area = {730, 22, 731, 23};
    Locked locked;
    if (TEXTURE(19, unsigned, Locked *, const Area *, unsigned)(texture, 0, &locked, &area, 0x10) < 0) // Only to read.
        return 1;
    int full = *(const uint16_t *)locked.bits != 0;
    TEXTURE(20, unsigned)(texture, 0);
    return full;
}

static void put_art_in(void) {
    void *texture = font_sheet();
    Surface surface;
    if (!texture || TEXTURE(17, unsigned, Surface *)(texture, 0, &surface) < 0 || surface.format != FORMAT ||
        surface.width != SHEET || surface.height != SHEET || painted(texture))
        return;
    for (unsigned level = LEVELS(texture) < 3 ? LEVELS(texture) : 3; level-- > 0;)
        for (int i = 0; i < 2; ++i)
            paint(texture, level, &areas[i]);
}

// One of the drawings about its middle, with a texel SIZE wide and TALL times that high.
static void sprite(int which, float x, float y, float size, float tall, uint32_t colour, float bright) {
    const uint8_t *font = MOD_VALUE(const uint8_t *, 0x2ee6304);
    if (!font)
        return;
    const Art *art = &arts[which];
    const float down = 16 * 224 / 480.0f; // In sixteenths of a screen of 640 by 224.
    float wide = art->wide * size, high = art->high * size * tall;
    int x0 = (int)((x - wide) * 16 + 0.5f), x1 = (int)((x + wide) * 16 + 0.5f);
    int y0 = (int)((y - high) * down + 0.5f), y1 = (int)((y + high) * down + 0.5f);
    bright *= 128 / 255.0f; // Doubled later.
    uint32_t red = (uint32_t)((colour >> 16) * bright), green = (uint32_t)((colour >> 8 & 255) * bright);
    uint32_t blue = (uint32_t)((colour & 255) * bright);
    MOD_GAME(void, 0x4f6920, (int, int, int, int, float, float, float, float, uint32_t, uint32_t))(
        x0, y0, x1 - x0, y1 - y0, (art->x - art->wide) / SHEET, (art->y - art->high) / SHEET,
        (art->x + art->wide) / SHEET, (art->y + art->high) / SHEET, 128u << 24 | blue << 16 | green << 8 | red,
        MOD_VALUE(uint32_t, font + 0x40));
}

// --- The display
// An object the HUD has loaded, facing the screen.
static void icon(int index, float x, float y, float size, float away) {
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x7731fc);
    const void *object = level + 0x76c + 16 * index;
    if (!level || !MOD_GAME(int, 0x4bd2f0, (const void *))(object))
        return;
    float place[16] = {size, 0, 0, 0, 0, size, 0, 0, 0, 0, size, 0,
                       (x / 320 - 1) * MOD_VALUE(float, 0x32913e0),
                       (1 - y / 240) * MOD_VALUE(float, 0x3293b20), away, 1};
    MOD_GAME(void, 0x4965f0, (float *, const float *, const void *))(place, place, (const void *)0x338f7e0);
    MOD_GAME(int, 0x4b6040, (const void *, const float *, float))(object, place, 1);
}

// How large and bright a button is. A press is at its brightest at once.
static float look(int player, int button, float rest, float *bright) {
    int held = state->held[player][button], left = state->left[player][button];
    *bright = held ? 1 : rest + (0.8f - rest) * left / FADE;
    return held ? POP[held - 1] : LAND[left];
}

// The mod's round shapes are a little taller than they are wide, as the game's letters are.
static const float TALL = 1.09f;

static void button(int player, int which, float x, float y, float size, int art) {
    float bright;
    size *= look(player, which, REST, &bright);
    sprite(art, x, y, size, TALL, WHITE, bright);
}

static void coloured(int player, int which, float x, float y, float size, float rest, uint32_t colour, int art) {
    float bright;
    size *= look(player, which, rest, &bright);
    sprite(ART_DISC, x, y, size, TALL, colour, bright);
    sprite(ART_SHINE, x + SHINE_X * size, y + SHINE_Y * size * TALL, size / SHINE, TALL, WHITE, bright);
    sprite(art, x, y, size * 1.17f, TALL, WHITE, bright);
}

// L or R.
static void shoulder(int player, int which, float x, float y, int art) {
    float bright, size = look(player, which, REST, &bright);
    sprite(ART_SHOULDER, x, y, size * 1.06f, TALL, WHITE, bright);
    sprite(art, x, y, size * 0.56f, TALL, WHITE, bright);
}

static void controller(int player, float down) {
    const ModPad *pad = &state->pads[player];
    float stick = player ? 640 - STICK_X : STICK_X, centre = CENTRE_Y + down;
    // The ring is drawn a little up and towards the middle of the screen from where it is put.
    icon(player ? 200 : 201, player ? stick + 0.75f : stick - 0.75f, centre + 1, RING, 1.001f);

    // The game's directions reach the edges of a square. The ring is round.
    float across = 0, along = 0;
    if (pad->x || pad->y) {
        float x = pad->x, y = pad->y, ax = __builtin_fabsf(x), ay = __builtin_fabsf(y);
        float reach = (ax > ay ? ax : ay) / 22 * TRAVEL / __builtin_sqrtf(x * x + y * y);
        across = x * reach, along = y * reach;
    }
    float bright = pad->x || pad->y ? 1 : REST + (0.8f - REST) * state->tilt[player] / FADE;
    sprite(ART_CAP, stick + across, centre + along, 1, 1.03f, WHITE, bright);
    button(player, 4, player ? 640 - START_X : START_X, centre, 0.96f, ART_START);

    float a = A_X[player], y = centre + 5.5f;
    coloured(player, 0, a, y, 0.725f, REST, MOD_RGB(0, 170, 119), ART_A);
    coloured(player, 1, a - 31.5f, y + 13, 0.5f, REST_RED, MOD_RGB(255, 35, 0), ART_B);
    button(player, 2, a + 29.5f, y - 8, 0.79f, ART_X);
    button(player, 3, a - 15.25f, y - 27, 0.75f, ART_Y);
    shoulder(player, 5, stick, SHOULDER_Y + down, ART_L);
    shoulder(player, 6, a + 13.75f, SHOULDER_Y + down, ART_R);
}

static int playing(int player) {
    const uint8_t *object = MOD_VALUE(const uint8_t *, 0x78b294 + 4 * player);
    return object && object[0x204] & 0x80;
}

static void step(const ModStep *now) {
    put_art_in();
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
    float turn = clamp(part) * 1.570796f, square = turn * turn;
    return 122.4f * (1 - turn * (1 - square / 6 * (1 - square / 20 * (1 - square / 42))));
}

// The hint keeps its state, time and sounds, as the game sees to those elsewhere.
static void no_hint(void) {}

static void draw(void) {
    // The HUD is away in scenes and fades, and in levels that aren't played. So is this.
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x7731fc);
    const uint8_t *info = level ? MOD_VALUE(const uint8_t *, level + 0x1a8) : NULL;
    if (MOD_VALUE(uint32_t, 0x32a02e8) || MOD_VALUE(float, 0x7732d0) != -0.1f || !info ||
        (MOD_VALUE(uint32_t, info + 4) & 0x4002) != 2)
        return;
    float hud = below(MOD_VALUE(float, 0x79a748));
    for (int player = 0; player < 2; ++player)
        if (state->in[player]) {
            float down = below((float)state->in[player] / IN);
            controller(player, down > hud ? down : hud);
        }
}

// The game writes its hints across the display.
static const ModChange changes[] = {MOD_CALL(0x480b31, 0x4803c0, no_hint)};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(state), .step = step, .draw = draw};
