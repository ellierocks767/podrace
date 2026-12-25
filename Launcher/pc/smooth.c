// SPDX-License-Identifier: GPL-2.0-or-later
#include <math.h>
#include <string.h>

#include "link.h"
#include "smooth.h"

// A corrected prediction moves characters, turns them and moves the camera all at once. Draw
// each where the player last saw it and let it slide to its real place over the next few
// frames. Only what goes to the renderer changes: positions, attachment points and everything
// else the game reads stay exact, so a correction can't change what the seats agree on.

enum { OBJECTS = 128, OBJECT_SIZE = 0x1080 };
// What's left of an offset a frame later. A tenth is left after ten frames.
static const float KEEP = 0.8f;
// A walking step is about 0.02 and the worst correction measured 0.6 (0.23 at 80 ms and
// 3% loss). Anything longer is a respawn or a warp, which should look like one.
static const float LONGEST = 1.0f, SHORTEST = 0.001f;
// The sine of the widest camera turn to smooth. Anything wider is a cut.
static const float WIDEST = 0.3f;

typedef struct {
    const void *model;
    float at[3];
    float yaw;
    BOOL upright;
} Place;

// The drawn camera against the real one, in the camera's own space.
typedef struct {
    float turn[3], at[3];
} Shift;

static Place before[OBJECTS];
static unsigned seen;
static float offsets[OBJECTS][3], turns[OBJECTS];
static const float *drawing;
static float turning[2], pivot[2];
static float camera_before[16];
static Shift shift;
static BOOL shifted, scene_shifted; // While the scene is drawn, and until the next one.

static const BYTE *object(unsigned i) { return *(BYTE **)0x792bcc + (size_t)i * OBJECT_SIZE; }

static unsigned object_count(void) {
    int count = *(BYTE **)0x792bcc ? *(int *)0x329be00 : 0;
    return count < 0 ? 0 : count > OBJECTS ? OBJECTS : (unsigned)count;
}

static Place place(unsigned i) {
    Place p = {.model = *(const void **)(object(i) + 0x60)};
    memcpy(p.at, object(i) + 0x68, sizeof(p.at));
    // The matrix it was last drawn with. Lying down, a heading means nothing.
    const float *forward = (const float *)(object(i) + 0xc4) + 8;
    float flat = forward[0] * forward[0] + forward[2] * forward[2];
    p.upright = flat > forward[1] * forward[1];
    p.yaw = p.upright ? atan2f(forward[0], forward[2]) : 0;
    return p;
}

static float length(const float *v) {
    return __builtin_sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static float wrapped(float angle) { return remainderf(angle, 6.2831853f); }

// Row vectors, as the game has them: a point times a, then times b.
static void multiply(float *out, const float *a, const float *b) {
    float m[16];
    for (unsigned r = 0; r < 4; ++r)
        for (unsigned c = 0; c < 4; ++c)
            m[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] +
                           a[r * 4 + 3] * b[12 + c];
    memcpy(out, m, sizeof(m));
}

static void invert_rigid(float *out, const float *m) {
    for (unsigned r = 0; r < 3; ++r) {
        for (unsigned c = 0; c < 3; ++c)
            out[r * 4 + c] = m[c * 4 + r];
        out[12 + r] = -(m[12] * m[r * 4] + m[13] * m[r * 4 + 1] + m[14] * m[r * 4 + 2]);
        out[r * 4 + 3] = 0;
    }
    out[15] = 1;
}

static void shift_matrix(float *m, const Shift *s) {
    float x = s->turn[0], y = s->turn[1], z = s->turn[2];
    float sine = x * x + y * y + z * z, k = 1 / (1 + sqrtf(1 - sine));
    const float turn[16] = {1 - k * (y * y + z * z), k * x * y + z, k * x * z - y, 0,
                            k * x * y - z, 1 - k * (x * x + z * z), k * y * z + x, 0,
                            k * x * z + y, k * y * z - x, 1 - k * (x * x + y * y), 0,
                            s->at[0], s->at[1], s->at[2], 1};
    memcpy(m, turn, sizeof(turn));
}

static BOOL shifting(void) {
    return length(shift.turn) > 0 || length(shift.at) > 0;
}

static const float *camera(void) { return *(const float **)0x32b74a0; }

// The state still holds what was just drawn.
void smooth_before(void) {
    seen = object_count();
    for (unsigned i = 0; i < seen; ++i)
        before[i] = place(i);
    memcpy(camera_before, camera(), sizeof(camera_before));
}

// Keeps the camera where it was drawn: undo the corrected view, then apply the old one.
static float smooth_camera(void) {
    float view[16], change[16];
    invert_rigid(view, camera_before);
    multiply(change, camera(), view);
    Shift moved = {.at = {change[12], change[13], change[14]}};
    float distance = length(moved.at);
    shift_matrix(view, &shift);
    multiply(change, change, view);
    shift = (Shift){
        .turn = {(change[6] - change[9]) / 2, (change[8] - change[2]) / 2, (change[1] - change[4]) / 2},
        .at = {change[12], change[13], change[14]}};
    if (!(length(shift.at) < LONGEST) || !(length(shift.turn) < WIDEST) ||
        !(change[0] + change[5] + change[10] > 1)) {
        memset(&shift, 0, sizeof(shift));
        return 0;
    }
    return distance;
}

// The same frame, corrected. Returns the longest moves that are being smoothed.
Smoothed smooth_after(void) {
    Smoothed longest = {0};
    if (!seen)
        return longest;
    longest.camera = smooth_camera();
    unsigned count = object_count();
    for (unsigned i = 0; i < OBJECTS; ++i) {
        float *offset = offsets[i], moved[3];
        Place now = {0};
        if (i < count && i < seen)
            now = place(i);
        if (!now.model || now.model != before[i].model) {
            memset(offset, 0, sizeof(offsets[i]));
            turns[i] = 0;
            continue;
        }
        for (unsigned k = 0; k < 3; ++k) {
            moved[k] = before[i].at[k] - now.at[k];
            offset[k] += moved[k];
        }
        // Written so that a NaN is dropped too.
        float turned = now.upright && before[i].upright ? wrapped(before[i].yaw - now.yaw) : 0;
        turns[i] = wrapped(turns[i] + turned);
        if (!(length(offset) < LONGEST) || !(fabsf(turns[i]) < 4)) {
            memset(offset, 0, sizeof(offsets[i]));
            turns[i] = 0;
            continue;
        }
        longest.moved = fmaxf(longest.moved, length(moved));
        longest.turned = fmaxf(longest.turned, fabsf(turned));
    }
    seen = 0;
    return longest;
}

// Once before each new frame. The test draws everything out of place, so that a sync test
// fails if the game ever reads back what was drawn.
void smooth_step(BOOL test) {
    for (unsigned i = 0; i < OBJECTS; ++i) {
        for (unsigned k = 0; k < 3; ++k)
            offsets[i][k] = test ? 0.5f : offsets[i][k] * KEEP;
        if (length(offsets[i]) < SHORTEST)
            memset(offsets[i], 0, sizeof(offsets[i]));
        turns[i] = test ? 0.5f : fabsf(turns[i]) < 0.01f ? 0 : turns[i] * KEEP;
    }
    for (unsigned k = 0; k < 3; ++k) {
        shift.turn[k] = test ? 0.05f : shift.turn[k] * KEEP;
        shift.at[k] = test ? 0.1f : shift.at[k] * KEEP;
    }
    if (length(shift.turn) < 0.0002f && length(shift.at) < SHORTEST)
        memset(&shift, 0, sizeof(shift));
}

// Drawing fills these from the top down: a world matrix for every part and every joint.
#define FREE_MATRIX (*(const int *)0x779514)
#define MATRICES ((float (*)[16])0x7b9390)
// Glows attached to a model, each starting with its matrix.
#define GLOWS (*(const int *)0x3017854)
static float *glow(int i) { return (float *)(0x32e6300 + i * 0x68); }

static void turn(float *v, const float *around) {
    float x = v[0] - around[0], z = v[2] - around[1];
    v[0] = around[0] + x * turning[1] + z * turning[0];
    v[2] = around[1] + z * turning[1] - x * turning[0];
}

static void move(float *at, float up) {
    at[0] += drawing[0];
    at[1] += drawing[1] * up;
    at[2] += drawing[2];
}

static void move_matrix(float *m, float up) {
    static const float still[2];
    for (unsigned row = 0; row < 3; ++row)
        turn(m + row * 4, still);
    turn(m + 12, pivot);
    move(m + 12, up);
}

// Models are drawn where they really are and only what they queued is moved. Whether they were
// on screen is kept with the character and the game acts on it, so that must stay exact.
static void move_queued(int matrix, int glows, float up) {
    if (!drawing)
        return;
    for (int i = FREE_MATRIX; i < matrix; ++i)
        move_matrix(MATRICES[i], up);
    for (int i = glows; i < GLOWS; ++i)
        move_matrix(glow(i), up);
}

static int draw_character(int model, int anim, const float *matrix, int second, int mirror, int points,
                          const BYTE *who, int flags) {
    size_t i = (size_t)(who - object(0)) / OBJECT_SIZE;
    drawing = NULL;
    if (!link_replaying() && i < OBJECTS &&
        (offsets[i][0] || offsets[i][1] || offsets[i][2] || turns[i])) {
        drawing = offsets[i];
        turning[0] = sinf(turns[i]);
        turning[1] = cosf(turns[i]);
        pivot[0] = matrix[12];
        pivot[1] = matrix[14];
    }
    return ((int (*)(int, int, const float *, int, int, int, const BYTE *, int))0x416a40)(
        model, anim, matrix, second, mirror, points, who, flags);
}

// Weapons and glows are drawn after their character, so the offset lasts until the next one.
static void draw_characters(void) {
    ((void (*)(void))0x41a8f0)();
    drawing = NULL;
}

typedef int (*DrawModel)(int, const float *, int, int, int, int, int);

static int draw_model(int scene, const float *matrix, int count, int layers, int joints,
                      int shapes, int plain) {
    int was = FREE_MATRIX, glows = GLOWS;
    int drawn = ((DrawModel)0x4b7a00)(scene, matrix, count, layers, joints, shapes, plain);
    move_queued(was, glows, 1);
    return drawn;
}

static int draw_reflection(int scene, const float *matrix, int count, int layers, int joints,
                           int shapes, int plain) {
    int was = FREE_MATRIX, glows = GLOWS;
    int drawn = ((DrawModel)0x4b7a00)(scene, matrix, count, layers, joints, shapes, plain);
    move_queued(was, glows, -1);
    return drawn;
}

// Hilts are drawn a second time through here for their reflection, with a mirrored matrix.
static BOOL mirrored(const float *m) {
    return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) +
               m[2] * (m[4] * m[9] - m[5] * m[8]) <
           0;
}

static int draw_part(int part, const float *matrix) {
    int was = FREE_MATRIX, glows = GLOWS;
    int drawn = ((int (*)(int, const float *))0x4b79d0)(part, matrix);
    move_queued(was, glows, mirrored(matrix) ? -1 : 1);
    return drawn;
}

// Raises the position it is given, so let it have the real one and move the queued shadow.
static void draw_shadow(float *at, float size, int a, int b, int c, int d) {
    const unsigned *queued = (const unsigned *)0x2c00604;
    unsigned was = *queued;
    ((void (*)(float *, float, int, int, int, int))0x4b62f0)(at, size, a, b, c, d);
    if (drawing && *queued == was + 1)
        move((float *)(0x338cf60 + was * 24), 1);
}

#define VIEW ((const float *)0x7a0ac0)
#define VIEW_PROJECTION ((const float *)0x7a0df0)
#define PROJECTION ((const float *)0x7a0b00)

// Only the view the renderer gets moves. The game also tests what is on screen against its
// own copies and acts on that, so those stay exact. Other cameras are left alone.
static const float *drawn_view(void) {
    static float view[16];
    if (!shifted || memcmp((const float *)0x338f7e0 + 12, camera() + 12, 3 * sizeof(float)))
        return VIEW;
    float by[16];
    shift_matrix(by, &shift);
    multiply(view, VIEW, by);
    return view;
}

static const float *drawn_view_projection(void) {
    static float both[16];
    const float *view = drawn_view();
    if (view == VIEW)
        return VIEW_PROJECTION;
    multiply(both, view, PROJECTION);
    return both;
}

static void set_view(int state, const float *view) {
    (void)view;
    ((void (*)(int, const float *))0x527540)(state, drawn_view());
}

// Update sets the camera before it is known whether this step will be drawn, so the shifted view
// goes to Direct3D just before the scene and the real one goes back after it.
static void draw_scene(void) {
    shifted = scene_shifted = !link_replaying() && shifting() && !*(int *)0x7a0e98;
    if (shifted)
        set_view(2, VIEW);
    ((void (*)(void))0x457b80)();
    if (shifted) {
        shifted = FALSE;
        set_view(2, VIEW);
    }
}

void smooth_drawn_at(const void *who, float *point) {
    size_t i = ((size_t)who - (size_t)object(0)) / OBJECT_SIZE;
    for (unsigned k = 0; who && i < object_count() && k < 3; ++k)
        point[k] += offsets[i][k];
    if (!scene_shifted)
        return;
    // Into the camera's space, moved as the view was, and out again.
    float by[16], view[16];
    shift_matrix(by, &shift);
    invert_rigid(view, camera());
    multiply(by, view, by);
    multiply(by, by, camera());
    const float at[3] = {point[0], point[1], point[2]};
    for (unsigned c = 0; c < 3; ++c)
        point[c] = at[0] * by[c] + at[1] * by[4 + c] + at[2] * by[8 + c] + by[12 + c];
}

BOOL smooth_install(Redirect redirect) {
    static const DWORD views[] = {0x4b5ea9, 0x4b67d7, 0x4b6a34, 0x4b6cd8,
                                  0x4b6f9f, 0x4b74fb, 0x4b7749, 0x530b38};
    static const DWORD both[] = {0x4b5e92, 0x4b67c0, 0x4b6a1d, 0x4b6cc1,
                                 0x4b6f88, 0x4b74e4, 0x4b7732, 0x530b75};
    for (unsigned i = 0; i < 8; ++i)
        if (!redirect((BYTE *)views[i], 0x4b19f0, drawn_view) ||
            !redirect((BYTE *)both[i], 0x4b1a20, drawn_view_projection))
            return FALSE;
    return redirect((BYTE *)0x4588b8, 0x457b80, draw_scene) &&
           redirect((BYTE *)0x4b2df1, 0x527540, set_view) &&
           redirect((BYTE *)0x41a86f, 0x416a40, draw_character) &&
           redirect((BYTE *)0x457c7f, 0x41a8f0, draw_characters) &&
           redirect((BYTE *)0x4812b0, 0x41a8f0, draw_characters) &&
           redirect((BYTE *)0x4bcc3b, 0x4b7a00, draw_model) &&
           redirect((BYTE *)0x4bcc84, 0x4b7a00, draw_reflection) &&
           redirect((BYTE *)0x4bd2c9, 0x4b79d0, draw_part) &&
           redirect((BYTE *)0x416c43, 0x4b62f0, draw_shadow);
}
