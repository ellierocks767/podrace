// SPDX-License-Identifier: GPL-2.0-or-later
// GL5E4F. The loader fills the table before the game's first instruction. Keep the
// first 1024 bytes in sync with Core/Orca/Games/Lsw1/GameMods.cpp.
#include "../mod.h"

typedef struct {
    unsigned magic;
    const ModApi *api;
    void (*step)(void *);
    void (*draw)(void);
    unsigned count;
    const Mod *mods[64];
    ModStep input;
    unsigned started;
    char reserved[196];
    char log[512];
} Runtime;
_Static_assert(offsetof(Runtime, log) == 512, "runtime header");
static Runtime runtime;

// fn_80034BB8 indexes PADStatus by the seat-to-port map. PADClamp has already
// removed the dead zone and limited each axis to 72.
static int axis(int v)
{
    if (v < -72)
        return -22;
    if (v > 72)
        return 22;
    return (v * 22 + (v < 0 ? -36 : 36)) / 72;
}

static void read_pad(unsigned seat)
{
    ModPad *pad = &runtime.input.pads[seat];
    unsigned port = MOD_VALUE(unsigned, 0x8040a3c4 + 4 * seat);
    unsigned raw = port < 4 ? MOD_VALUE(unsigned, 0x802292c0 + 12 * port) : 0;
    unsigned triggers = port < 4 ? MOD_VALUE(unsigned, 0x802292c4 + 12 * port) : 0;
    // A, B, X, Y and Start are in the same order as the mod's buttons.
    unsigned buttons = (raw >> 20) & (MOD_JUMP | MOD_ATTACK | MOD_SPECIAL | MOD_TAG | MOD_PAUSE);
    if (raw & 0x100000)
        buttons |= MOD_Z;
    // fn_800395E8 ignores the triggers' digital bits. It acts once 127 * trigger / 255 is over 10.
    if (((triggers >> 8) & 255) > 22)
        buttons |= MOD_L;
    if ((triggers & 255) > 22)
        buttons |= MOD_R;
    pad->pressed = buttons & ~pad->buttons;
    pad->buttons = buttons;
    pad->x = axis((int8_t)(raw >> 8));
    pad->y = axis(-(int8_t)raw);
}

// In Menu_FullReset, before the branch which skips gameplay while streaming.
static void step(void *info)
{
    MOD_GAME(void, 0x8010bc08, (void *))(info);
    if (!runtime.started) {
        runtime.started = 1;
        for (unsigned i = 0; i < runtime.count; ++i)
            if (runtime.mods[i]->start)
                runtime.mods[i]->start();
    }
    ++runtime.input.frame;
    read_pad(0);
    read_pad(1);
    for (unsigned i = 0; i < runtime.count; ++i)
        if (runtime.mods[i]->step)
            runtime.mods[i]->step(&runtime.input);
}

static void draw(void)
{
    MOD_GAME(void, 0x800d8038, (void))();
    for (unsigned i = 0; i < runtime.count; ++i)
        if (runtime.mods[i]->draw)
            runtime.mods[i]->draw();
}

// The game's text renderer decodes UTF-8. It measures even offscreen. Restore
// its two result globals so a measurement never changes another caller's result.
static float line(float x, float y, float size, uint32_t colour, const char *text)
{
    // fn_8007AC80 uses a fixed 256-entry glyph buffer on the stack and
    // doesn't bound the number of entries. Leave room for the terminator.
    if (!text)
        return 0;
    unsigned glyphs = 0;
    for (const char *p = text; *p; ++p)
        if ((*p & 0xc0) != 0x80 && ++glyphs == 256)
            return 0;
    float old_h = MOD_VALUE(float, 0x8040af20);
    float old_w = MOD_VALUE(float, 0x8040af24);
    MOD_GAME(void, 0x8007ac80, (const char *, float, float, float, float, float, float,
                                int, int, int, int, int))(
        text, x / 320 - 1, 1 - y / 240, 1, size, size, size, 3, (colour >> 16) & 255,
        (colour >> 8) & 255, colour & 255, (256 - (colour >> 24)) / 2);
    float width = MOD_VALUE(float, 0x8040af24) * 320;
    MOD_VALUE(float, 0x8040af20) = old_h;
    MOD_VALUE(float, 0x8040af24) = old_w;
    return width;
}

static float width(float size, const char *text)
{
    return line(3520, 240, size, 0xff000000, text);
}

static void text(float x, float y, float size, uint32_t colour, ModAlign align, const char *s)
{
    if (align != MOD_ALIGN_LEFT)
        x -= width(size, s) * (align == MOD_ALIGN_RIGHT ? 1.0f : 0.5f);
    line(x, y, size, colour, s);
}

// The menu dimmer's untextured quad. Its coordinate system is 10240 by 3584,
// and its colour is ABGR with alpha doubled by the material.
static void box(float x, float y, float w, float h, uint32_t colour, float opacity)
{
    if (!(opacity > 0))
        return;
    unsigned alpha = opacity >= 1 ? 128 : (unsigned)(128 * opacity + 0.5f);
    unsigned abgr = (alpha << 24) | ((colour & 255) << 16) | (colour & 0xff00) |
                    ((colour >> 16) & 255);
    // Convert both endpoints so stacked single-pixel rows meet without gaps.
    int left = x * 16, top = y * (3584.0f / 480);
    int right = (x + w) * 16, bottom = (y + h) * (3584.0f / 480);
    MOD_GAME(void, 0x80025c38, (int, int, int, int, unsigned, void *))(
        left, top, right - left, bottom - top, abgr, MOD_VALUE(void *, 0x8040a638));
}

static const char *player_name(int player)
{
    if (MOD_VALUE(unsigned, 0x8010caf0) == 0x4e544147)
        return (const char *)(0x8010caf8 + 32 * (player == 1));
    return player == 1 ? "P2" : "P1";
}

static void log_message(const char *s)
{
    unsigned i = 0;
    while (i < sizeof(runtime.log) - 1 && runtime.log[i])
        ++i;
    if (i && i < sizeof(runtime.log) - 1)
        runtime.log[i++] = '\n';
    while (i < sizeof(runtime.log) - 1 && *s)
        runtime.log[i++] = *s++;
    runtime.log[i] = 0;
}

static const ModApi api = {MOD_INTERFACE, text, box, width, player_name, log_message};
__attribute__((section(".header"), used))
static Runtime runtime = {0x50475254, &api, step, draw};
