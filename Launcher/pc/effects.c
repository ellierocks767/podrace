// SPDX-License-Identifier: GPL-2.0-or-later
#include "effects.h"
#include "link.h"
#include "window.h"
#include <dsound.h>

// JP's NewRumble and NewBuzz already end at the empty 51e5b0 stub.
// Capture audio requests after the game's choice of sample and pitch
// (which consumes RNG), before allocating or starting a DirectSound voice.
typedef struct {
    DWORD sample, volume;
    float *source;
    float position[3], inner, outer;
    BOOL looping;
} Sound;

// Music and cutscene speech stream from disc on a thread whose state isn't in the snapshots.
// Hold each request too, in order with the sounds, or a replay would start a track twice.
typedef struct {
    DWORD target; // 0 for a sound
    union {
        Sound sound;
        DWORD args[11];
    };
} Event;

enum { SOUNDS = 64 };
typedef struct {
    unsigned frame, count;
    Event events[SOUNDS + 32]; // the rest is kept for streams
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

// Cdecl, so a call can pass more arguments than its target reads.
static void request(const Event *e) {
    typedef void (*Request)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD,
                            DWORD);
    const DWORD *a = e->args;
    ((Request)e->target)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10]);
    pin_fpu();
}

void effects_commit(unsigned frame) {
    Events *e = &history[frame % ARRAYSIZE(history)];
    if (e->frame != frame)
        return;
    float *range = (float *)0x77ab60, outer = range[0], inner = range[1];
    for (unsigned i = 0; i < e->count; ++i) {
        if (e->events[i].target) {
            request(&e->events[i]);
            continue;
        }
        Sound *s = &e->events[i].sound;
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
    if (pending->count >= SOUNDS)
        return;
    Event *e = &pending->events[pending->count++];
    e->target = 0;
    Sound *s = &e->sound;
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

static void stream(Event e) {
    if (!pending || pending->count == ARRAYSIZE(pending->events))
        request(&e);
    else
        pending->events[pending->count++] = e;
}

static void stream_close(DWORD id) { stream((Event){.target = 0x4e6300, .args = {id}}); }
static void stream_play(DWORD id) { stream((Event){.target = 0x4e6340, .args = {id}}); }
static void stream_stop(DWORD id) { stream((Event){.target = 0x4e6380, .args = {id}}); }
static void stream_volume(DWORD id, DWORD volume) {
    stream((Event){.target = 0x4e63b0, .args = {id, volume}});
}
static void stream_close_all(void) { stream((Event){.target = 0x4e7120}); }

// Each track in the game's table has a kind: 0 for level music and ambience, 1 for a cutscene.
static BOOL is_music(DWORD track) {
    const DWORD *tracks = *(const DWORD **)0x2c13fec;
    return !tracks[track * 5 + 2];
}

// Takes tagged options, ending with a 1. The longest of its callers passes eleven words.
// All three pass the track as d. Music has trouble in co-op, so it never opens there. The game's
// own music state still advances, and every other stream call ignores an empty slot.
static void stream_open(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h,
                        DWORD i, DWORD j, DWORD k) {
    if (is_music(d))
        return;
    stream((Event){.target = 0x4e6420, .args = {a, b, c, d, e, f, g, h, i, j, k}});
}

static BOOL redirect_all(Redirect redirect, const DWORD *calls, unsigned count, DWORD target,
                         void *hook) {
    for (unsigned i = 0; i < count; ++i)
        if (!redirect((BYTE *)calls[i], target, hook))
            return FALSE;
    return TRUE;
}

static BOOL install_streams(Redirect redirect) {
    static const DWORD close[] = {0x4bed76, 0x4bede8, 0x4bf1f1, 0x4bf255,
                                  0x4bf25c, 0x4bf7ac, 0x4bfa88, 0x4bfbd9};
    static const DWORD start[] = {0x4bf41d, 0x4bf582, 0x4bf633, 0x4bf6f9,
                                  0x4bf7d0, 0x4bf8c3, 0x4bfbe6};
    static const DWORD stop[] = {0x4bf3c0, 0x4bf512, 0x4bf53a, 0x4bf5aa,
                                 0x4bf5f3, 0x4bf90e, 0x4bfa9e};
    static const DWORD volume[] = {0x4beeb2, 0x4bf3f1, 0x4bf44e, 0x4bf707, 0x4bf7fe, 0x4bf8fd,
                                   0x4bf91d, 0x4bf99b, 0x4bfb1f, 0x4bfb34, 0x4bfc1b};
    static const DWORD open[] = {0x4beda5, 0x4bee0c, 0x4bf212};
    static const DWORD close_all[] = {0x4bf2ba, 0x41e8db};
    return redirect_all(redirect, close, ARRAYSIZE(close), 0x4e6300, stream_close) &&
           redirect_all(redirect, start, ARRAYSIZE(start), 0x4e6340, stream_play) &&
           redirect_all(redirect, stop, ARRAYSIZE(stop), 0x4e6380, stream_stop) &&
           redirect_all(redirect, volume, ARRAYSIZE(volume), 0x4e63b0, stream_volume) &&
           redirect_all(redirect, open, ARRAYSIZE(open), 0x4e6420, stream_open) &&
           redirect_all(redirect, close_all, ARRAYSIZE(close_all), 0x4e7120, stream_close_all);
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

// The menu's "quit the game" entry sends WM_CLOSE, which can't be taken back.
static LRESULT WINAPI send_quit(HWND window, UINT message, WPARAM w, LPARAM l) {
    return link_retry() ? 0 : SendMessageA(window, message, w, l);
}

static BOOL redirect_quit(void) {
    BYTE *site = (BYTE *)0x45eb02;
    const BYTE stock[] = {0xff, 0x15, 0x74, 0x62, 0x64, 0x00}; // call [SendMessageA]
    BYTE hooked[] = {0xe8, 0, 0, 0, 0, 0x90};
    DWORD displacement = (DWORD)send_quit - (DWORD)(site + 5), old;
    memcpy(hooked + 1, &displacement, 4);
    if (memcmp(site, stock, sizeof(stock)) ||
        !VirtualProtect(site, sizeof(hooked), PAGE_EXECUTE_READWRITE, &old))
        return FALSE;
    memcpy(site, hooked, sizeof(hooked));
    VirtualProtect(site, sizeof(hooked), old, &old);
    return FlushInstructionCache(GetCurrentProcess(), site, sizeof(hooked));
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

// The game keeps a loop playing by asking for it every frame. One it stops asking for fades out
// over two seconds. It found the voice by the thing making the sound alone, so while a character
// asked for any loop, whichever one started first kept playing and the others stayed silent. It
// also never took a fading voice back: a loop that missed one frame played over its own fade.
typedef struct {
    IDirectSoundBuffer *buffer;
    BYTE *sample;
    BOOL looping;
    DWORD id;
    float *source;
    BYTE asked, fading;
    float inner, outer;
    DWORD volume;
} Voice;
_Static_assert(sizeof(Voice) == 0x24, "a voice in the game's table");

// As loud as the game would start it from here. Closer than inner, the game never sets it again.
static void end_fade(Voice *voice) {
    const float *from = (const float *)0x338f810, *to = voice->source;
    const float outer = *(const float *)0x77ab60, inner = *(const float *)0x77ab64;
    float x = to[0] - from[0], y = to[1] - from[1], z = to[2] - from[2];
    float distance = __builtin_sqrtf(x * x + y * y + z * z);
    int volume = voice->volume;
    if (distance > inner && distance < outer)
        volume -= (int)(volume * (distance - inner) / (outer - inner));
    IDirectSoundBuffer_SetVolume(voice->buffer, (LONG)((const float *)0x2c1c048)[volume]);
    voice->fading = FALSE;
}

static BYTE __fastcall find_loop(BYTE *sounds, DWORD unused, float *source, DWORD sample,
                                 int *found) {
    (void)unused;
    Voice *voices = (Voice *)(sounds + 0xc);
    const BYTE *wanted = sounds + 0x1c2c + sample * 0x40c;
    *found = -1;
    if (!*(DWORD *)0x775aa0) // no sound
        return FALSE;
    for (int i = 0; i < 200; ++i)
        if (voices[i].buffer && voices[i].source == source && voices[i].sample == wanted) {
            if (voices[i].fading)
                end_fade(&voices[i]);
            *found = i;
            return TRUE;
        }
    *found = ((int(__thiscall *)(BYTE *, DWORD))0x4e6c40)(sounds, sample);
    return FALSE;
}

// Without a sound device the game never reads its list of long sounds, then looks each one up in it
// and crashes. Everything else that needs the device already checks for it.
static void __fastcall load_long_sound(BYTE *sounds, DWORD unused, const char *name, DWORD sample) {
    (void)unused;
    if (*(IDirectSound8 **)(sounds + 0xcca60))
        ((void(__thiscall *)(BYTE *, const char *, DWORD))0x4e5f40)(sounds, name, sample);
}

BOOL effects_fix_sounds(Redirect redirect) {
    return redirect((BYTE *)0x4e72ba, 0x4e6db0, find_loop) &&
           redirect((BYTE *)0x4e70ca, 0x4e5f40, load_long_sound);
}

BOOL effects_install(Redirect redirect) {
    return install_streams(redirect) && redirect_quit() &&
           redirect((BYTE *)0x4bddfe, 0x4e71c0, positioned) &&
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
