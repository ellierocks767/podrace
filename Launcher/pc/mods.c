// SPDX-License-Identifier: GPL-2.0-or-later
#include "mods.h"
#include "added.h"
#include "code.h"
#include "link.h"
#include "pad-word.h"
#include "replay.h"
#include "smooth.h"
#include "stock.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

enum { MAX_MODS = 64, PAGE = 4096, CODE_START = 0x401000, CONSTANTS_END = 0x74f000 };
enum { HISTORY = 64 }; // No repair goes further back than this many frames.

// What a set of mods keeps from one step to the next: this, then each one's own memory.
typedef struct {
    DWORD started;
    PadWord before[2]; // The pads of the last step, for what is newly pressed.
    DWORD unused[2]; // The memory after it is aligned to 16 bytes.
} Kept;
typedef struct {
    BYTE *data;
    unsigned size;
} Set;
static Set shared, own; // Of the mods that change the game, and of those that don't.

static const ModEntry *on[MAX_MODS]; // Those that change the game come first.
static unsigned on_count, changing;

static BYTE *history; // own's data at the last HISTORY frames.
static unsigned history_frames[HISTORY];

static BOOL refuse(const char *format, ...) {
    char why[240];
    va_list args;
    va_start(args, format);
    vsnprintf(why, sizeof(why), format, args);
    va_end(args);
    fprintf(stderr, "Podrace PC: %s\n", why);
    fflush(stderr);
    tell_launcher("ended", "%s", why);
    return FALSE;
}

static const ModEntry *find_mod(const char *id) {
    for (const ModEntry *e = mod_entries; e->mod; ++e)
        if (!strcmp(e->id, id))
            return e;
    return NULL;
}

static int by_place(const void *a, const void *b) {
    const ModEntry *x = *(const ModEntry *const *)a, *y = *(const ModEntry *const *)b;
    return x->changes_game != y->changes_game ? y->changes_game - x->changes_game : strcmp(x->id, y->id);
}

static BOOL choose(void) {
    char list[4096];
    DWORD size = GetEnvironmentVariableA("PODRACE_PC_MODS", list, sizeof(list));
    if (size >= sizeof(list))
        return refuse("Too many mods are on");
    if (!size)
        return TRUE;
    for (char *id = strtok(list, ","); id; id = strtok(NULL, ",")) {
        char why[200];
        BOOL added = strchr(id, '@') != NULL;
        const ModEntry *entry = added ? added_load(id, why, sizeof(why)) : find_mod(id);
        if (!entry && added)
            return refuse("%s", why);
        if (!entry)
            return refuse("This Podrace doesn't have the mod %.60s", id);
        if (entry->mod->made_for != MOD_INTERFACE || entry->mod->memory_size > MOD_MEMORY_MAX)
            return refuse("The mod %s was made for a different version of Podrace", entry->name);
        BOOL twice = FALSE;
        for (unsigned i = 0; i < on_count; ++i)
            twice |= !strcmp(on[i]->id, entry->id);
        if (twice)
            continue;
        if (on_count == MAX_MODS)
            return refuse("Too many mods are on");
        on[on_count++] = entry;
        changing += entry->changes_game;
    }
    // The same order in both games, whatever order the ids came in.
    qsort(on, on_count, sizeof(*on), by_place);
    return TRUE;
}

// --- Its changes to the game --------------------------------------------------------------------------

static unsigned change_size(const ModChange *c) { return c->kind == MOD_KIND_CALL ? 5 : c->size; }

static BOOL fits(const ModChange *c) {
    const BYTE *site = (const BYTE *)c->address;
    unsigned size = change_size(c);
    if (!size || c->address < CODE_START || c->address >= CONSTANTS_END || CONSTANTS_END - c->address < size)
        return FALSE;
    switch (c->kind) {
    case MOD_KIND_BYTES:
        return !memcmp(site, c->stock, size);
    case MOD_KIND_CALL:
        return code_goes(site, c->target);
    case MOD_KIND_POINTER:
        return !memcmp(site, &c->target, 4);
    case MOD_KIND_WRAP:
        return !memcmp(site, c->stock, size) && code_movable(site, size);
    }
    return FALSE;
}

static const char *name_of(const char *id) {
    for (unsigned i = 0; i < on_count; ++i)
        if (!strcmp(on[i]->id, id))
            return on[i]->name;
    return id;
}

static BOOL write_change(const ModChange *c) {
    void *hook = (void *)c->hook;
    switch (c->kind) {
    case MOD_KIND_BYTES:
        return patch(c->address, c->stock, c->bytes, c->size);
    case MOD_KIND_CALL:
        return redirect((BYTE *)c->address, c->target, hook);
    case MOD_KIND_POINTER:
        return patch(c->address, (const BYTE *)&c->target, (const BYTE *)&hook, 4);
    case MOD_KIND_WRAP: {
        void *moved = wrap(c->address, c->stock, c->size, hook);
        if (moved && c->original)
            *(void **)c->original = moved;
        return moved != NULL;
    }
    }
    return FALSE;
}

// The game's threads aren't running yet, so a mod can go in one change at a time. One that doesn't fit
// ends the run, so what is already in doesn't matter.
static BOOL change_game(const ModEntry *entry) {
    code_owner(entry->id);
    for (unsigned i = 0; i < entry->mod->change_count; ++i) {
        const ModChange *c = &entry->mod->changes[i];
        const char *other = code_changed(c->address, change_size(c));
        if (other)
            return !strcmp(other, entry->id)
                       ? refuse("The mod %s changes %06x twice", entry->name, (unsigned)c->address)
                       : refuse("The mod %s can't be on with %s: both change %06x", entry->name, name_of(other),
                                (unsigned)c->address);
        if (!fits(c) || !write_change(c))
            return refuse("The mod %s doesn't fit this game at %06x", entry->name, (unsigned)c->address);
    }
    return TRUE;
}

static BOOL change_textures(const ModEntry *entry) {
    for (unsigned i = 0; i < entry->texture_count; ++i) {
        const char *other = texture_taken(&entry->textures[i]);
        if (other)
            return refuse("The mod %s can't be on with %s: both change the texture %s", entry->name, other,
                          entry->textures[i].name);
    }
    if (entry->texture_count && !textures_add(entry->textures, entry->texture_count, entry->name))
        return refuse("Too many mods are on");
    return TRUE;
}

// --- Its memory ---------------------------------------------------------------------------------------

static unsigned rounded(unsigned size) { return (size + 15) & ~15u; }

static BOOL needs_steps(const Mod *mod) { return mod->start || mod->step || mod->memory; }

// Points each mod at its part of a set's memory.
static void share_out(void) {
    BYTE *next[2] = {shared.data + sizeof(Kept), own.data + sizeof(Kept)};
    for (unsigned i = 0; i < on_count; ++i) {
        const Mod *mod = on[i]->mod;
        if (!mod->memory)
            continue;
        *(void **)mod->memory = next[i >= changing];
        next[i >= changing] += rounded(mod->memory_size);
    }
}

static BOOL make_room(void) {
    for (unsigned i = 0; i < on_count; ++i) {
        Set *set = i < changing ? &shared : &own;
        if (needs_steps(on[i]->mod))
            set->size += (set->size ? 0 : sizeof(Kept)) + rounded(on[i]->mod->memory_size);
    }
    shared.size = (shared.size + PAGE - 1) & ~(PAGE - 1);
    shared.data = calloc(1, shared.size + 1);
    own.data = calloc(1, own.size + 1);
    history = own.size ? malloc(HISTORY * own.size) : NULL;
    if (!shared.data || !own.data || (own.size && !history))
        return refuse("There is no memory left for the mods");
    share_out();
    return TRUE;
}

unsigned mods_shared_size(void) { return shared.size; }

void mods_place(BYTE *memory) {
    memcpy(memory, shared.data, shared.size);
    shared.data = memory;
    share_out();
}

uint32_t mods_hash(uint32_t hash) {
    for (unsigned i = 0; i < shared.size / 4; ++i)
        hash = (hash ^ ((const DWORD *)shared.data)[i]) * 16777619u;
    return hash;
}

void mods_save(unsigned frame) {
    if (!own.size)
        return;
    history_frames[frame % HISTORY] = frame;
    memcpy(history + frame % HISTORY * own.size, own.data, own.size);
}

void mods_load(unsigned frame) {
    if (!own.size)
        return;
    if (history_frames[frame % HISTORY] == frame)
        memcpy(own.data, history + frame % HISTORY * own.size, own.size);
    else
        memset(own.data, 0, own.size); // From before all that was kept, so they start again.
    for (unsigned i = 0; i < HISTORY; ++i)
        if (history_frames[i] > frame)
            history_frames[i] = 0;
}

// --- Its part in each step ----------------------------------------------------------------------------

BOOL mods_step_wanted(void) { return shared.size || own.size; }

static unsigned buttons(PadWord pad) {
    return (pad & PAD_BUTTONS & ~PAD_SWITCHES) | (pad & PAD_LEFT ? MOD_L : 0) | (pad & PAD_RIGHT ? MOD_R : 0);
}

static ModPad read(PadWord pad, PadWord before) {
    ModPad p = {.buttons = buttons(pad), .pressed = buttons(pad & ~before)};
    if (!pad_stick(pad, &p.x, &p.y)) {
        p.x = STICK_STEPS * ((int)(pad >> 1 & 1) - (int)(pad & 1));
        p.y = STICK_STEPS * ((int)(pad >> 3 & 1) - (int)(pad >> 2 & 1));
    }
    return p;
}

static void step_set(const Set *set, unsigned first, unsigned end, unsigned frame, const PadWord pads[2]) {
    if (!set->size)
        return;
    Kept *kept = (Kept *)set->data;
    ModStep step = {frame, {read(pads[0], kept->before[0]), read(pads[1], kept->before[1])}};
    BOOL starting = !kept->started;
    kept->started = 1;
    memcpy(kept->before, pads, sizeof(kept->before));
    for (unsigned i = first; starting && i < end; ++i)
        if (on[i]->mod->start)
            on[i]->mod->start();
    for (unsigned i = first; i < end; ++i)
        if (on[i]->mod->step)
            on[i]->mod->step(&step);
}

void mods_step(unsigned frame, const PadWord pads[2]) {
    step_set(&shared, 0, changing, frame, pads);
    step_set(&own, changing, on_count, frame, pads);
}

static void draw_mods(void) {
    // Where the last text ended, which the game keeps with its own memory.
    DWORD *measure = (DWORD *)0x334bb88, before[2] = {measure[0], measure[1]};
    static BOOL told;
    static BYTE *copy;
    if (!copy && !(copy = malloc(MOD_MEMORY_MAX)))
        return;
    for (unsigned i = 0; i < on_count; ++i) {
        const Mod *mod = on[i]->mod;
        if (!mod->draw)
            continue;
        void *memory = mod->memory ? *(void **)mod->memory : copy;
        unsigned size = mod->memory ? mod->memory_size : 0;
        memmove(copy, memory, size);
        mod->draw();
        // A step that is run again isn't drawn again, so the two games would come apart.
        if (memcmp(copy, memory, size)) {
            memcpy(memory, copy, size);
            if (!told)
                fprintf(stderr, "Podrace PC: the mod %s changed its memory in draw(), which was undone\n",
                        on[i]->name);
            told = TRUE;
        }
    }
    measure[0] = before[0];
    measure[1] = before[1];
}

// The panel: hearts, studs and all else in front of the scene. Menus come through here too.
static int draw_panel(void) {
    int result = ((int (*)(void))0x480760)();
    if (!link_replaying())
        draw_mods();
    return result;
}

BOOL mods_install(void) {
    if (!choose())
        return FALSE;
    if (!on_count)
        return TRUE;
    if (stock_timing())
        return refuse("Mods can't be on with the stock timing");
    BOOL draws = FALSE;
    for (unsigned i = 0; i < on_count; ++i)
        draws |= on[i]->mod->draw != NULL;
    if (draws && !redirect((BYTE *)0x458915, 0x480760, draw_panel))
        return refuse("The mods can't draw in this game");
    for (unsigned i = 0; i < on_count; ++i)
        if (!change_game(on[i]) || !change_textures(on[i]))
            return FALSE;
    code_owner(NULL);
    if (!textures_install())
        return refuse("The mods can't change the textures in this game");
    if (!make_room())
        return FALSE;
    for (unsigned i = 0; i < on_count; ++i)
        fprintf(stderr, "Podrace PC: mod %s is on\n", on[i]->id);
    fflush(stderr);
    return TRUE;
}

// --- What a mod can call ------------------------------------------------------------------------------

// The game's strings hold one byte for each character up to U+00FF, and 8 then two bytes for the rest.
// A ~ and a digit would change the colour.
static void game_text(char *out, unsigned size, const char *text) {
    const BYTE *at = (const BYTE *)text;
    unsigned used = 0;
    while (*at && used + 4 < size) {
        unsigned c = *at++, more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        c &= more ? 0x3f >> more : 0x7f;
        for (; more && (*at & 0xc0) == 0x80; --more)
            c = c << 6 | (*at++ & 0x3f);
        if (c < 0x20 || c > 0xffff || (c == '~' && *at >= '0' && *at <= '9'))
            continue;
        if (c > 0xff) {
            out[used++] = 8;
            out[used++] = (char)c;
            c >>= 8;
        }
        out[used++] = (char)c;
    }
    out[used] = 0;
}

void mod_text(float x, float y, float size, uint32_t colour, ModAlign align, const char *text) {
    static const int across[] = {[MOD_ALIGN_LEFT] = 2, [MOD_ALIGN_CENTRE] = 0, [MOD_ALIGN_RIGHT] = 8};
    char out[1024];
    game_text(out, sizeof(out), text);
    ((void (*)(void))0x4f34f0)();
    // 128 is solid, and the top byte of a colour is how much shows through.
    ((void (*)(const char *, float, float, float, float, float, float, int, int, int, int, int))0x4f29d0)(
        out, x / 320 - 1, 1 - y / 240, 1, size, size, size, across[align] | 1, colour >> 16 & 255, colour >> 8 & 255,
        colour & 255, (int)((255 - (colour >> 24)) * 128 / 255));
}

#define FONT (*(const BYTE *const *)0x2ee6304)

// What the game's own measuring (0x529ed0) comes to with the settings that mod_text draws with. That one
// goes by the scale that was last set, and setting it changes the game's memory.
float mod_text_width(float size, const char *text) {
    char out[1024];
    WORD glyphs[1024];
    const BYTE *font = FONT;
    if (!font)
        return 0;
    game_text(out, sizeof(out), text);
    ((void (*)(const char *, WORD *))0x4f2950)(out, glyphs);
    const float *widths = *(const float *const *)(font + 0x34); // Three numbers for each glyph.
    float width = 0;
    for (const WORD *g = glyphs; *g; ++g)
        width += (*g == ' ' ? 12 : widths[*g * 3 + 2]) + *(const float *)(font + 0x24);
    return width * size * *(const float *)0x77acb4 * 640 / *(const int *)0x77bfc4;
}

static BOOL drawable(unsigned c) {
    return c && c <= 0xffff && ((WORD (*)(const BYTE *, unsigned))0x5294a0)(FONT, c) != 0xffff;
}

// As the emulator's names are spelled (Shown in Lsw1/Nameplates.cpp), but this font has Japanese too.
const char *mod_player_name(int player) {
    static const WCHAR *const vars[] = {L"PODRACE_PC_NAME_P1", L"PODRACE_PC_NAME_P2"};
    static const char plain[64][3] = { // U+00C0 to U+00FF without their accents.
        "A", "A", "A", "A", "A", "A", "AE", "C", "E", "E", "E", "E", "I", "I", "I", "I",
        "D", "N", "O", "O", "O", "O", "O", "x", "O", "U", "U", "U", "U", "Y", "Th", "ss",
        "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
        "d", "n", "o", "o", "o", "o", "o", "", "o", "u", "u", "u", "u", "y", "th", "y"};
    static char names[2][24 * 3 + 1];
    char *name = names[player = !!player];
    WCHAR raw[128];
    DWORD length = GetEnvironmentVariableW(vars[player], raw, ARRAYSIZE(raw));
    unsigned used = 0, count = 0;
    for (unsigned i = 0; FONT && length < ARRAYSIZE(raw) && i < length && count < 24; ++i) {
        unsigned c = raw[i] == '~' ? '-' : raw[i] < 0x20 || raw[i] == 0x7f ? ' ' : raw[i];
        if (c == ' ' && (!used || name[used - 1] == ' '))
            continue;
        const char *letters = c >= 0xc0 && c <= 0xff ? plain[c - 0xc0] : "";
        if (c < 0x80) {
            name[used++] = (char)c;
        } else if (*letters) {
            memcpy(name + used, letters, strlen(letters));
            used += strlen(letters);
        } else if (c > 0xff && (c & 0xf800) != 0xd800 && drawable(c)) {
            used += WideCharToMultiByte(CP_UTF8, 0, raw + i, 1, name + used, 4, NULL, NULL);
        } else {
            continue;
        }
        ++count;
    }
    while (used && name[used - 1] == ' ')
        --used;
    name[used] = 0;
    if (!used)
        snprintf(name, sizeof(names[0]), "P%d", player + 1);
    return name;
}

void mod_drawn_at(const void *object, float place[3]) { smooth_drawn_at(object, place); }

void mod_box(float x, float y, float width, float height, uint32_t colour, float opacity) {
    // In sixteenths of a screen of 640 by 224, with red and blue the other way round. The material is the
    // game's plain one that mixes with what is behind it, as the fades use.
    const float down = 16 * 224 / 480.0f;
    DWORD alpha = (DWORD)((opacity < 0 ? 0 : opacity > 1 ? 1 : opacity) * 128); // 128 is solid.
    DWORD mixed = alpha << 24 | (colour & 255) << 16 | (colour & 0xff00) | (colour >> 16 & 255);
    ((void (*)(int, int, int, int, DWORD, DWORD))0x4f7750)((int)(x * 16), (int)(y * down), (int)(width * 16),
                                                            (int)(height * down), mixed, *(DWORD *)0x32956c0);
}

void mod_log(const char *text) {
    if (link_replaying())
        return;
    fprintf(stderr, "Podrace PC: %.400s\n", text);
    fflush(stderr);
}
