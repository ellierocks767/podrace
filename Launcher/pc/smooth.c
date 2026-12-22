// SPDX-License-Identifier: GPL-2.0-or-later
#include <string.h>

#include "link.h"
#include "smooth.h"

// A corrected prediction puts characters somewhere else at once. Draw each one where the
// player last saw it and let it slide to its real place over the next few frames. Only what
// is queued for the renderer moves: positions, attachment points and everything else the
// game reads stay exact, so a correction can't change what the seats agree on.

enum { OBJECTS = 128, OBJECT_SIZE = 0x1080 };
// What's left of an offset a frame later. A tenth is left after ten frames.
static const float KEEP = 0.8f;
// A walking step is about 0.02 and the worst correction measured 0.6. Anything longer is a
// respawn or a warp, which should look like one.
static const float LONGEST = 1.0f, SHORTEST = 0.001f;

typedef struct {
    const void *model;
    float at[3];
} Place;

static Place before[OBJECTS];
static unsigned seen;
static float offsets[OBJECTS][3];
static const float *drawing;

static const BYTE *object(unsigned i) { return *(BYTE **)0x792bcc + (size_t)i * OBJECT_SIZE; }

static unsigned object_count(void) {
    int count = *(BYTE **)0x792bcc ? *(int *)0x329be00 : 0;
    return count < 0 ? 0 : count > OBJECTS ? OBJECTS : (unsigned)count;
}

static Place place(unsigned i) {
    Place p = {.model = *(const void **)(object(i) + 0x60)};
    memcpy(p.at, object(i) + 0x68, sizeof(p.at));
    return p;
}

static float length(const float *v) {
    return __builtin_sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

// The state still holds what was just drawn.
void smooth_before(void) {
    seen = object_count();
    for (unsigned i = 0; i < seen; ++i)
        before[i] = place(i);
}

// The same frame, corrected. Returns the longest move that is being smoothed.
float smooth_after(void) {
    float longest = 0;
    if (!seen)
        return 0;
    unsigned count = object_count();
    for (unsigned i = 0; i < OBJECTS; ++i) {
        float *offset = offsets[i], moved[3];
        Place now = {0};
        if (i < count && i < seen)
            now = place(i);
        if (!now.model || now.model != before[i].model) {
            memset(offset, 0, sizeof(offsets[i]));
            continue;
        }
        for (unsigned k = 0; k < 3; ++k) {
            moved[k] = before[i].at[k] - now.at[k];
            offset[k] += moved[k];
        }
        // Written so that a NaN is dropped too.
        if (!(length(offset) < LONGEST))
            memset(offset, 0, sizeof(offsets[i]));
        else if (length(moved) > longest)
            longest = length(moved);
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
    }
}

// Drawing fills these from the top down: a world matrix for every part and every joint.
#define FREE_MATRIX (*(const int *)0x779514)
#define MATRICES ((float (*)[16])0x7b9390)
// Glows attached to a model, each starting with its matrix.
#define GLOWS (*(const int *)0x3017854)
static float *glow(int i) { return (float *)(0x32e6300 + i * 0x68); }

static void move(float *at, float up) {
    at[0] += drawing[0];
    at[1] += drawing[1] * up;
    at[2] += drawing[2];
}

// Models are drawn where they really are and only what they queued is moved. Whether they were
// on screen is kept with the character and the game acts on it, so that must stay exact.
static void move_queued(int matrix, int glows, float up) {
    if (!drawing)
        return;
    for (int i = FREE_MATRIX; i < matrix; ++i)
        move(MATRICES[i] + 12, up);
    for (int i = glows; i < GLOWS; ++i)
        move(glow(i) + 12, up);
}

static int draw_character(int model, int anim, int matrix, int second, int mirror, int points,
                          const BYTE *who, int flags) {
    size_t i = (size_t)(who - object(0)) / OBJECT_SIZE;
    drawing = NULL;
    if (!link_replaying() && i < OBJECTS && (offsets[i][0] || offsets[i][1] || offsets[i][2]))
        drawing = offsets[i];
    return ((int (*)(int, int, int, int, int, int, const BYTE *, int))0x416a40)(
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

BOOL smooth_install(Redirect redirect) {
    return redirect((BYTE *)0x41a86f, 0x416a40, draw_character) &&
           redirect((BYTE *)0x457c7f, 0x41a8f0, draw_characters) &&
           redirect((BYTE *)0x4812b0, 0x41a8f0, draw_characters) &&
           redirect((BYTE *)0x4bcc3b, 0x4b7a00, draw_model) &&
           redirect((BYTE *)0x4bcc84, 0x4b7a00, draw_reflection) &&
           redirect((BYTE *)0x4bd2c9, 0x4b79d0, draw_part) &&
           redirect((BYTE *)0x416c43, 0x4b62f0, draw_shadow);
}
