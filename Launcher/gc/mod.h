// SPDX-License-Identifier: GPL-2.0-or-later
// What a mod for the GameCube game (GL5E4F) is made of. docs/gc-modding.md explains it. A mod includes this
// and the headers in its own folder, nothing else, and its folder's name is its id.
//
// It is the interface of Launcher/pc/mod.h, so a mod for one version ports to the other by changing the
// game's addresses, the offsets in its structures and the changes to its code. What differs here:
//   - The CPU is a big-endian 32-bit PowerPC. Every instruction is 4 bytes and starts on a multiple of 4.
//   - In a room both players run the same mods, those that only change the look too, because Podrace
//     compares all of the game's memory. Everything a mod keeps is part of rollback, states and replays.
//   - The functions at the end are reached through `mod_api`, which Podrace fills in.
//
//     MOD_ORIGINAL(int, original, (int level));
//     static int hook(int level) { return original(level) + 1; }
//
//     static const ModChange changes[] = {
//         MOD_WRAP(0x80012344, hook, &original, 0x9421ffe0),
//     };
//     const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Rises when a mod written or packed for the one before would no longer work.
#define MOD_INTERFACE 1

// --- Changes to the game's code ---------------------------------------------------------------------

// One place in the game's code or constants. Podrace checks that each holds the stock words and that
// nothing else changes it before it writes any. Addresses and sizes are multiples of 4.
typedef struct {
    enum { MOD_KIND_WORDS = 1, MOD_KIND_CALL, MOD_KIND_WRAP, MOD_KIND_POINTER } kind;
    uint32_t address, target;
    const uint32_t *stock, *words;
    unsigned size; // In bytes.
    const void *hook;
    void *original; // Where to put a pointer to the stock function, or NULL.
} ModChange;

// Calls to the function at ADDRESS go to HOOK, which needs the same arguments and return value.
// ORIGINAL is the address of a MOD_ORIGINAL to call the stock function through, or NULL. STOCK is the
// function's first instruction, which can't be a branch.
#define MOD_WRAP(ADDRESS, HOOK, ORIGINAL, STOCK)                                                      \
    {.kind = MOD_KIND_WRAP, .address = ADDRESS, .hook = HOOK, .original = ORIGINAL,                   \
     .stock = (const uint32_t[]){STOCK}, .size = 4}
// Only the call (or tail jump) at ADDRESS, which goes to TARGET in the stock game.
#define MOD_CALL(ADDRESS, TARGET, HOOK) \
    {.kind = MOD_KIND_CALL, .address = ADDRESS, .target = TARGET, .hook = HOOK}
// MOD_WORDS(0x80012344, (0x41820010), (0x60000000)): the stock words, then as many new ones.
#define MOD_WORDS(ADDRESS, STOCK, NEW)                                                                \
    {.kind = MOD_KIND_WORDS, .address = ADDRESS, .stock = (const uint32_t[]){MOD_LIST STOCK},         \
     .words = (const uint32_t[]){MOD_LIST NEW},                                                       \
     .size = sizeof(struct {                                                                          \
         uint32_t list[sizeof((const uint32_t[]){MOD_LIST STOCK}) / 4];                               \
         _Static_assert(sizeof((const uint32_t[]){MOD_LIST STOCK}) ==                                 \
                            sizeof((const uint32_t[]){MOD_LIST NEW}),                                 \
                        "MOD_WORDS needs as many new words as stock ones");                           \
     })}
#define MOD_LIST(...) __VA_ARGS__
// The four bytes at ADDRESS hold the address STOCK, and will hold DATA's. Where DATA is differs from
// one set of mods to the next. An address that the code builds from two halves needs a hook instead.
#define MOD_POINTER(ADDRESS, STOCK, DATA) \
    {.kind = MOD_KIND_POINTER, .address = ADDRESS, .target = STOCK, .size = 4, .hook = DATA}

// Pointers that Podrace fills in. Everything else a mod keeps goes in its memory.
#define MOD_FILLED_IN static __attribute__((section(".modptr")))
#define MOD_ORIGINAL(RETURN, NAME, ARGUMENTS) MOD_FILLED_IN RETURN(*NAME) ARGUMENTS

// A function of the game's: MOD_GAME(int, 0x80012344, (int, float))(1, 2.0f)
#define MOD_GAME(RETURN, ADDRESS, ARGUMENTS) ((RETURN(*) ARGUMENTS)(ADDRESS))
// A value of the game's: MOD_VALUE(uint32_t, 0x80401234) = 1
#define MOD_VALUE(TYPE, ADDRESS) (*(TYPE volatile *)(ADDRESS))

// --- While the game runs ----------------------------------------------------------------------------

enum { MOD_JUMP = 0x10, MOD_ATTACK = 0x20, MOD_SPECIAL = 0x40, MOD_TAG = 0x80, MOD_PAUSE = 0x100 };
// On a GameCube controller those are A, B, X, Y and Start. The game has no setting to change them.
// Only here: the triggers, held as far as the game needs before it acts on them, and Z.
enum { MOD_L = 0x200, MOD_R = 0x400, MOD_Z = 0x800 };
typedef struct {
    unsigned buttons, pressed; // MOD_JUMP and so on: held, and new since the step before.
    int x, y;                  // The direction, -22 to 22 with right and down positive.
} ModPad;
typedef struct {
    unsigned frame; // Rises by 1 or more each step.
    ModPad pads[2]; // Player 1 and Player 2, the same in both games of a room.
} ModStep;

typedef struct {
    unsigned made_for;        // MOD_INTERFACE
    const ModChange *changes; // MOD_CHANGES(array)
    unsigned change_count;
    void *memory;             // MOD_MEMORY(name)
    unsigned memory_size;
    // Once, just before the first step. The memory is zeroed and the game has loaded.
    void (*start)(void);
    // Just before each step of the game. In a room a step can be taken back and run again with other
    // pads, so everything it goes by has to be in the game's memory, the mod's or `step`.
    void (*step)(const ModStep *step);
    // Each time a step is shown, after the game has drawn its own panel. It must change nothing.
    void (*draw)(void);
} Mod;

#define MOD_CHANGES(ARRAY) .changes = ARRAY, .change_count = sizeof(ARRAY) / sizeof(*(ARRAY))

// The mod's memory: MOD_KEEP(State, state) at the top, MOD_MEMORY(state) in the Mod, then state->...
// Podrace keeps it with every step it may have to go back to, so no variable outside it works, and no
// pointer to anything of the mod's own belongs in it.
#define MOD_KEEP(TYPE, NAME) MOD_FILLED_IN TYPE *NAME
#define MOD_MEMORY(NAME) .memory = &NAME, .memory_size = sizeof(*NAME)
enum { MOD_MEMORY_MAX = 64 << 10 };

// --- Drawing, only from draw() ----------------------------------------------------------------------

#define MOD_RGB(R, G, B) ((uint32_t)(R) << 16 | (uint32_t)(G) << 8 | (uint32_t)(B))
// The same colour for mod_text, seen through: OPACITY is 0 to 1.
#define MOD_FADE(COLOUR, OPACITY) (((COLOUR) & 0xffffff) | (uint32_t)(255 - (int)((OPACITY) * 255)) << 24)
typedef enum { MOD_ALIGN_LEFT, MOD_ALIGN_CENTRE, MOD_ALIGN_RIGHT } ModAlign;
// What Podrace gives a mod. Use the functions below instead.
typedef struct {
    unsigned interface; // MOD_INTERFACE
    void (*text)(float x, float y, float size, uint32_t colour, ModAlign align, const char *text);
    void (*box)(float x, float y, float width, float height, uint32_t colour, float opacity);
    float (*text_width)(float size, const char *text);
    const char *(*player_name)(int player);
    void (*log)(const char *text);
} ModApi;
__attribute__((weak, section(".modptr"))) const ModApi *mod_api;

// In the game's own font. The screen is 640 by 480 from its top left corner, whatever its real size,
// and `size` 1 is the size of the game's menus. The text is UTF-8.
static inline void mod_text(float x, float y, float size, uint32_t colour, ModAlign align, const char *text)
{
    mod_api->text(x, y, size, colour, align, text);
}
// The game's button prompts, for mod_text. The font draws them as the pad's own coloured buttons,
// tinted by `colour`, so use white. From the prompts at 0x8019e608 to 0x8019e68c in main.dol.
#define MOD_GLYPH_A "\xC3\xBD"
#define MOD_GLYPH_B "\xC3\xBB"
#define MOD_GLYPH_X "\xC3\xBE"
#define MOD_GLYPH_Y "\xC3\xBF"

// A flat box. `opacity` is 0 to 1.
static inline void mod_box(float x, float y, float width, float height, uint32_t colour, float opacity)
{
    mod_api->box(x, y, width, height, colour, opacity);
}
// Does nothing here: the GameCube game always draws things where it has them. For mods made for both.
static inline void mod_drawn_at(const void *object, float place[3])
{
    (void)object, (void)place;
}

// --- Anywhere ---------------------------------------------------------------------------------------

// How wide mod_text would draw this, on its screen of 640. 0 before the game has its font.
static inline float mod_text_width(float size, const char *text) { return mod_api->text_width(size, text); }
// What the launcher calls Player 1 (0) or Player 2 (1), in letters that the game's font has. "P1" or "P2"
// without a name. Only for showing: it holds until the next call.
static inline const char *mod_player_name(int player) { return mod_api->player_name(player); }

// One line in the game's log. Not from a step that is run again.
static inline void mod_log(const char *text) { mod_api->log(text); }

extern const Mod mod;
