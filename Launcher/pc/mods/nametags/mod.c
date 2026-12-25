// SPDX-License-Identifier: GPL-2.0-or-later
// The nametags of Podrace's GameCube version (Tools/podrace/lsw1-nametags/nametags.c) for the PC game: in
// its font, under its menus, faded with its panel, and kept off the hearts, the studs and each other.
//
// draw() comes after the step it shows and has to leave the memory alone. So the step after it eases the
// names on, from what the game then still holds, and draw() does the same to a copy.
#include "mod.h"

typedef struct {
    int valid, bubble, missing;
    float scale, appear;
    float at[2];  // Where the name went last, before stacking. All places here are shares of the picture.
    float hop[2]; // What is left of the way between the head and the bubble.
} Motion;
typedef struct {
    Motion players[2];
    int upper;  // The player whose name is lifted over the other's, 1 or 2, or 0.
    float lift; // How far, in hundredths of the picture's height.
} State;
MOD_KEEP(State, state);

typedef struct {
    int player, bubble;
    float size, width, height, at[2], alpha; // at: the middle of its lower edge.
} Name;
typedef struct {
    float x0, y0, x1, y1;
} Box;
typedef struct {
    float at[2], scale;
    int found;
} Bubble;

// What the game's font gives as the height of a line at size 1, on a screen 480 tall.
static const float LETTERS = 64.3f;
static const float NAME_HEIGHT = 0.034f;
// The height above its middle that a bubble usually has, and what makes a bubble's scale 1.
static const float USUAL_BUBBLE = 0.04f, USUAL_SCALE = 0.08f * 224 / (1145 * 0.5f);
// Time constants in seconds.
static const float HOP = 0.07f, LIFT = 0.06f, SCALE = 0.08f, APPEAR = 0.15f;
enum { FORGET_AFTER = 6 };

// The hearts, the studs between them and the other hearts.
static const Box panel[3] = {{0, 0, 0.31f, 0.24f}, {0.37f, 0, 0.63f, 0.18f}, {0.69f, 0, 1, 0.24f}};

#define FLOAT(POINTER, OFFSET) (*(const float *)((POINTER) + (OFFSET)))
#define BYTES(POINTER, OFFSET) (*(const uint8_t *const *)((POINTER) + (OFFSET)))

static float size_of(float v) { return __builtin_fabsf(v); }
static float least(float a, float b) { return a < b ? a : b; }
static float most(float a, float b) { return a > b ? a : b; }
static float within(float v, float low, float high) { return v < low ? low : v > high ? high : v; }
static float ease(float from, float to, float time, float constant) {
    return from + (to - from) * (time / (constant + time));
}

// From -1 to 1 with up positive. FALSE off the picture, and for a NaN.
static int on_picture(float x, float y, float at[2]) {
    at[0] = x * 0.5f + 0.5f;
    at[1] = 0.5f - y * 0.5f;
    return size_of(x) <= 1 && size_of(y) <= 1;
}

static int project(const float *m, const float *p, float at[2]) {
    float c[4];
    for (int i = 0; i < 4; ++i)
        c[i] = p[0] * m[i] + p[1] * m[4 + i] + p[2] * m[8 + i] + m[12 + i];
    return c[3] > 1e-4f && on_picture(c[0] / c[3], c[1] / c[3], at);
}

static int menu_open(void) {
    uint32_t depth = MOD_VALUE(uint32_t, 0x77b248);
    return depth >= 10 || MOD_VALUE(int16_t, 0x33397b4 + depth * 0xe0) != -1;
}

// How far in the panel is, from 0 to 1.
static float panel_shown(void) {
    const uint8_t *level = MOD_VALUE(const uint8_t *, 0x7731fc);
    if (MOD_VALUE(float, 0x7732d0) != -0.1f || !level)
        return 0;
    const uint8_t *info = BYTES(level, 0x1a8);
    if (!info || !(*(const uint32_t *)(info + 4) & 2))
        return 0;
    float t = MOD_VALUE(float, 0x79a748);
    if (!(t > 0))
        return 0;
    t = least(t, 1);
    float t2 = t * t;
    return t * (1.5707963f - t2 * (0.6459640f - t2 * 0.0796926f)); // The first quarter of a sine.
}

// Just over the head, as the game's camera takes its height.
static int find_head(const uint8_t *player, float head[3]) {
    if (!(player[0x204] & 0x80))
        return 0; // Not playing.
    for (int i = 0; i < 3; ++i) {
        head[i] = FLOAT(player, 0x68 + 4 * i);
        if (!(size_of(head[i]) < 1e5f))
            return 0;
    }
    const uint8_t *character = BYTES(player, 0x64);
    float lift = 1;
    if (character) {
        float scale = FLOAT(character, 0x54);
        float full = (most(FLOAT(player, 0x1000), 0) + FLOAT(player, 0x1004)) * scale;
        if (scale > 0.05f && full > 0.1f && full < 30)
            lift = full;
    }
    head[1] += lift;
    return 1;
}

// The scale the game would draw a bubble with at this point, against the usual.
static float bubble_scale(const float *m, const float *p) {
    float across = __builtin_sqrtf(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]);
    float away = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
    float scale = across / away * (0.32f * 0.525f / USUAL_SCALE);
    return scale > 0 && scale < 100 ? scale : 0;
}

// The portraits that float over the players after a swap or a respawn, where the game last drew them.
static void find_bubbles(Bubble bubbles[2]) {
    const uint8_t *message = (const uint8_t *)0x3291400;
    for (int i = 0; i < 64; ++i, message += 0x9c) {
        unsigned player = 0xc9u - *(const uint16_t *)(message + 0x86);
        if (!message[0x8b] || message[0x8e] || *(const uint16_t *)(message + 0x7c) != 0x87 || player > 1)
            continue;
        Bubble b = {.scale = FLOAT(message, 0x60), .found = 1};
        if (on_picture(FLOAT(message, 0x48), FLOAT(message, 0x4c), b.at) && b.scale > 0 && b.scale < 100)
            bubbles[player] = b;
    }
}

// It blinks for two seconds, drawn only in the second half of every 0.4. This is where it would be.
static void find_dark_bubble(const uint8_t *player, const float *m, Bubble *bubble) {
    const uint8_t *more = BYTES(player, 0xed8);
    float left = more ? FLOAT(more, 0x6f4) : 0;
    if (!(left > 0 && left < 2) || left - (int)(left * 2.5f) * 0.4f >= 0.2f)
        return;
    float place[3] = {FLOAT(player, 0x8c), FLOAT(player, 0x194) + 0.1f, FLOAT(player, 0x94)};
    bubble->scale = bubble_scale(m, place) * USUAL_SCALE;
    bubble->found = project(m, place, bubble->at);
}

// How far a bubble reaches over its middle, by the bounds of its portrait's model.
static float bubble_top(int player, float scale) {
    const uint8_t *portrait = MOD_VALUE(const uint8_t *, 0x7731fc) + 0x76c + 0x10 * (0xc9 - player);
    const uint8_t *scene = BYTES(portrait, 0), *special = BYTES(portrait, 4);
    float half = MOD_VALUE(float, 0x3293b20);
    if (!scene || !special || !BYTES(scene, 0x14) || !BYTES(special, 0x40) || !(half > 0))
        return 0;
    const uint8_t *model = BYTES(BYTES(scene, 0x14), 4 * *(const int16_t *)(BYTES(special, 0x40) + 0x40));
    float top = model ? FLOAT(model, 0x2c) * scale / (2 * half) : 0;
    return top > 0 && top < 0.5f ? top : 0;
}

static float edge_fade(const float at[2]) {
    float side = least(at[0], 1 - at[0]) / 0.06f;
    float f = within(least(side, least(at[1] / 0.03f, (1 - at[1]) / 0.08f)), 0, 1);
    return f * f * (3 - 2 * f);
}

// The share of a name that is in front of the panel.
static float panel_cover(const Box *name) {
    float covered = 0, area = (name->x1 - name->x0) * (name->y1 - name->y0);
    for (int i = 0; i < 3; ++i) {
        float w = least(name->x1, panel[i].x1) - most(name->x0, panel[i].x0);
        float h = least(name->y1, panel[i].y1) - most(name->y0, panel[i].y0);
        covered += w > 0 && h > 0 ? w * h : 0;
    }
    return area > 0 ? least(covered / area, 1) : 0;
}

static Box box_of(const Name *n, float lift) {
    float bottom = n->at[1] - lift * 0.01f;
    return (Box){n->at[0] - n->width / 2, bottom - n->height, n->at[0] + n->width / 2, bottom};
}

// Places one player's name and eases it on. FALSE when there is none to show.
static int place_name(Motion *motion, int who, const float *m, Bubble bubble, float time, int drawing, Name *name) {
    const uint8_t *player = ((const uint8_t *const *)0x78b294)[who];
    float head[3], at[2], top = 0;
    if (!player || !find_head(player, head))
        return 0;
    if (drawing)
        mod_drawn_at(player, head);
    int shown = project(m, head, at);
    if (!bubble.found)
        find_dark_bubble(player, m, &bubble);
    if (bubble.found && (top = bubble_top(who, bubble.scale)) > 0) {
        memcpy(at, bubble.at, sizeof(at));
        shown = 1;
    }
    if (!shown)
        return 0;
    float scale = within(top > 0 ? top / USUAL_BUBBLE : bubble_scale(m, head), 0.75f, 1.25f);
    int fresh = !motion->valid;
    motion->scale = fresh ? scale : ease(motion->scale, scale, time, SCALE);
    motion->appear = fresh ? 0 : least(1, motion->appear + time / APPEAR);

    name->player = who;
    name->bubble = top > 0;
    name->height = NAME_HEIGHT * motion->scale;
    name->size = name->height * 480 / LETTERS;
    name->width = mod_text_width(name->size, mod_player_name(who)) / 640;
    at[1] -= top + (top > 0 ? 0.2f : 0.4f * motion->scale) * 0.01f;
    for (int i = 0; i < 2; ++i) {
        if (!fresh && motion->bubble != name->bubble)
            motion->hop[i] = motion->at[i] - at[i];
        motion->hop[i] = fresh ? 0 : ease(motion->hop[i], 0, time, HOP);
    }
    if (size_of(motion->hop[0]) > 0.25f || size_of(motion->hop[1]) > 0.25f)
        motion->hop[0] = motion->hop[1] = 0; // The camera cut.
    for (int i = 0; i < 2; ++i)
        name->at[i] = motion->at[i] = at[i] + motion->hop[i];
    name->alpha = motion->appear * edge_fade(at);
    motion->bubble = name->bubble;
    motion->valid = 1;
    motion->missing = 0;
    return 1;
}

// Two names that overlap are stacked. The same one stays on top for as long as they do.
static void stack(State *s, const Name names[2], int count, float time) {
    int upper = s->upper;
    float goal = 0;
    if (count == 2) {
        float slack = upper ? 0.004f : 0;
        Box a = box_of(&names[0], 0), b = box_of(&names[1], 0);
        if (a.x0 < b.x1 + slack && b.x0 < a.x1 + slack && a.y0 < b.y1 + slack && b.y0 < a.y1 + slack) {
            if (names[0].bubble != names[1].bubble)
                upper = names[0].bubble ? 2 : 1;
            else if (!upper)
                upper = a.y0 <= b.y0 ? 1 : 2;
            goal = most(0, (upper == 1 ? a.y1 - b.y0 : b.y1 - a.y0) * 100 + 0.3f);
            if (upper != s->upper)
                s->lift = 0;
        }
    }
    s->lift = ease(s->lift, goal, time, LIFT);
    if (!goal && s->lift < 0.05f)
        s->lift = upper = 0;
    s->upper = upper;
}

static int advance(State *s, int drawing, Name names[2]) {
    const float *m = (const float *)0x79cbd8; // From the world to the picture, for row vectors.
    float time = within(MOD_VALUE(float, 0x32956a4), 0, 0.1f), shown = menu_open() ? 0 : panel_shown();
    float all = size_of(m[3]) + size_of(m[7]) + size_of(m[11]) + size_of(m[15]);
    int count = 0;
    Bubble bubbles[2] = {0};
    if (!(all > 1e-4f && all < 1e30f))
        shown = 0;
    if (shown > 0)
        find_bubbles(bubbles);
    for (int who = 0; who < 2; ++who) {
        Motion *motion = &s->players[who];
        if (shown > 0 && place_name(motion, who, m, bubbles[who], time, drawing, &names[count]))
            names[count++].alpha *= least(shown, 1);
        else if (++motion->missing > FORGET_AFTER)
            motion->valid = motion->missing = 0;
    }
    stack(s, names, count, time);
    return count;
}

static void step(const ModStep *now) {
    (void)now;
    Name names[2];
    advance(state, 0, names);
}

static void draw(void) {
    static const uint32_t colours[2] = {MOD_RGB(0x3f, 0x7f, 0xff), MOD_RGB(0, 0xff, 0)}; // As in the panel.
    State next = *state;
    Name names[2];
    int count = advance(&next, 1, names);
    for (int i = 0; i < count; ++i) {
        const Name *n = &names[i];
        Box box = box_of(n, n->player + 1 == next.upper ? next.lift : 0);
        float alpha = n->alpha * (1 - 0.85f * panel_cover(&box));
        if (alpha < 1 / 128.0f)
            continue;
        // All of it on the picture.
        float half = 0.008f + n->width / 2;
        float x = within(n->at[0], half, most(half, 1 - half));
        float y = within(box.y1, 0.008f + n->height, 1 - 0.008f) - n->height;
        mod_text(x * 640, y * 480, n->size, MOD_FADE(colours[n->player], alpha), MOD_ALIGN_CENTRE,
                 mod_player_name(n->player));
    }
}

const Mod mod = {.made_for = MOD_INTERFACE, MOD_MEMORY(state), .step = step, .draw = draw};
