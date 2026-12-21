// SPDX-License-Identifier: GPL-2.0-or-later
#include "effects.h"
#include "link.h"
#include "window.h"

// JP's NewRumble and NewBuzz already end at the empty 51e5b0 stub.
// Capture audio requests after the game's choice of sample and pitch
// (which consumes RNG), before allocating or starting a DirectSound voice.
typedef struct {
    DWORD sample, volume;
    float *source;
    float position[3], inner, outer;
    BOOL looping;
} Sound;

typedef struct {
    unsigned frame, count;
    Sound sounds[64];
} Events;
static Events history[WINDOW + 1], *pending;

void effects_begin(unsigned frame, BOOL defer) {
    pending = &history[frame % ARRAYSIZE(history)];
    pending->frame = frame;
    pending->count = 0;
    if (!defer)
        pending = NULL;
}

static void play(const Sound *s) {
    if (!s->source) {
        ((void (*)(DWORD, DWORD))0x4e7190)(s->sample, s->volume);
    } else {
        typedef void (*Play)(float *, DWORD, DWORD);
        Play start = (Play)(s->looping ? 0x4e72a0 : 0x4e71c0);
        start(s->source, s->sample, s->volume);
    }
    pin_fpu();
}

void effects_commit(unsigned frame) {
    Events *e = &history[frame % ARRAYSIZE(history)];
    if (e->frame != frame)
        return;
    float *range = (float *)0x77ab60, outer = range[0], inner = range[1];
    for (unsigned i = 0; i < e->count; ++i) {
        Sound *s = &e->sounds[i];
        range[0] = s->outer;
        range[1] = s->inner;
        play(s);
    }
    range[0] = outer;
    range[1] = inner;
    e->count = 0;
}

// JP uses cdecl. Only the source, sample and volume reach DirectSound.
// 4e7450 simply forwards these to 4e71c0 with extra unused arguments.
static void emit(Sound sound) {
    if (!pending) {
        play(&sound);
        return;
    }
    if (pending->count == ARRAYSIZE(pending->sounds))
        return;
    Sound *s = &pending->sounds[pending->count++];
    *s = sound;
    s->outer = *(float *)0x77ab60;
    s->inner = *(float *)0x77ab64;
    // Loops retain the original source pointer. One-shots may use a
    // stack temporary, so keep their position by value.
    if (s->source && !s->looping) {
        memcpy(s->position, s->source, sizeof(s->position));
        s->source = s->position;
    }
}

static void one_shot(DWORD sample, DWORD volume) {
    emit((Sound){.sample = sample, .volume = volume});
}

static void positioned(float *source, DWORD sample, DWORD volume) {
    emit((Sound){.source = source, .sample = sample, .volume = volume});
}

static void loop(float *source, DWORD sample, DWORD volume) {
    emit((Sound){.source = source, .sample = sample, .volume = volume, .looping = TRUE});
}

// Intercept saves before truncation or deletion, including the auxiliary
// slot and the config writer which go outside NuFileWrite.
static void save_game(int slot, void *data, int length, DWORD code) {
    if (!link_retry())
        ((void (*)(int, void *, int, DWORD))0x4fe8a0)(slot, data, length, code);
}

static void delete_game(int slot) {
    if (!link_retry())
        ((void (*)(int))0x4fe990)(slot);
}

static int save_aux(int slot, void *data, int length) {
    return link_retry() || ((int (*)(int, void *, int))0x4fe6c0)(slot, data, length);
}

static int delete_aux(int slot) { return link_retry() || ((int (*)(int))0x4fe750)(slot); }

static void *open_config(const char *name, const char *mode) {
    return link_retry() ? NULL : ((void *(*)(const char *, const char *))0x6335ee)(name, mode);
}

static int open_file(const char *name, int mode) {
    if (mode && link_retry())
        return -1;
    return ((int (*)(const char *, int))0x4fafe0)(name, mode);
}

static int write_file(int file, const void *data, int length) {
    if (link_retry())
        return length;
    return ((int (*)(int, const void *, int))0x4fb0c0)(file, data, length);
}

BOOL effects_install(Redirect redirect) {
    return redirect((BYTE *)0x4bddfe, 0x4e71c0, positioned) &&
           redirect((BYTE *)0x4bde34, 0x4e7450, positioned) &&
           redirect((BYTE *)0x4bdede, 0x4e7190, one_shot) &&
           redirect((BYTE *)0x4bdf16, 0x4e7190, one_shot) &&
           redirect((BYTE *)0x4bdf86, 0x4e72a0, loop) &&
           redirect((BYTE *)0x4fe162, 0x4fe8a0, save_game) &&
           redirect((BYTE *)0x4fea0f, 0x4fe8a0, save_game) &&
           redirect((BYTE *)0x4fe219, 0x4fe990, delete_game) &&
           redirect((BYTE *)0x50f4ff, 0x4fe6c0, save_aux) &&
           redirect((BYTE *)0x50f5c8, 0x4fe750, delete_aux) &&
           redirect((BYTE *)0x536c3a, 0x6335ee, open_config) &&
           redirect((BYTE *)0x4c0a86, 0x4fafe0, open_file) &&
           redirect((BYTE *)0x4c1d1e, 0x4fb0c0, write_file);
}
