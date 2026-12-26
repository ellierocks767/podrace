// SPDX-License-Identifier: GPL-2.0-or-later
// What a mod for the PC game is made of. docs/pc-modding.md explains it. A mod includes this and the
// headers here, nothing else, and its folder's name is its id.
//
//     MOD_ORIGINAL(int, original, (int level));
//     static int hook(int level) { return original(level) + 1; }
//
//     static const ModChange changes[] = {
//         MOD_WRAP(0x401234, hook, &original, 0x55, 0x8b, 0xec, 0x6a, 0x00),
//     };
//     const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes)};
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Rises when a mod written or packed for the one before would no longer work.
#define MOD_INTERFACE 1

// --- Changes to the game's code ---------------------------------------------------------------------

// One place in the game's code or constants. Podrace checks that each holds the stock bytes and that
// nothing else changes it before it writes any.
typedef struct {
    enum { MOD_KIND_BYTES = 1, MOD_KIND_CALL, MOD_KIND_WRAP, MOD_KIND_POINTER } kind;
    uint32_t address, target;
    const uint8_t *stock, *bytes;
    unsigned size;
    const void *hook;
    void *original; // Where to put a pointer to the stock function, or NULL.
} ModChange;

// Calls to the function at ADDRESS go to HOOK, which needs the same arguments and return value.
// ORIGINAL is the address of a MOD_ORIGINAL to call the stock function through, or NULL. The rest is
// how the function starts: whole instructions, at least 5 bytes of them, and no jumps or calls.
#define MOD_WRAP(ADDRESS, HOOK, ORIGINAL, ...)                                                        \
    {.kind = MOD_KIND_WRAP, .address = ADDRESS, .hook = HOOK, .original = ORIGINAL,                   \
     .stock = (const uint8_t[]){__VA_ARGS__}, .size = sizeof((const uint8_t[]){__VA_ARGS__})}
// Only the call (or tail jump) at ADDRESS, which goes to TARGET in the stock game.
#define MOD_CALL(ADDRESS, TARGET, HOOK) \
    {.kind = MOD_KIND_CALL, .address = ADDRESS, .target = TARGET, .hook = HOOK}
// MOD_BYTES(0x401234, (0x74, 0x16), (0x90, 0x90)): the stock bytes, then as many new ones.
#define MOD_BYTES(ADDRESS, STOCK, NEW)                                                                \
    {.kind = MOD_KIND_BYTES, .address = ADDRESS, .stock = (const uint8_t[]){MOD_LIST STOCK},          \
     .bytes = (const uint8_t[]){MOD_LIST NEW},                                                        \
     .size = sizeof(struct {                                                                          \
         uint8_t list[sizeof((const uint8_t[]){MOD_LIST STOCK})];                                     \
         _Static_assert(sizeof((const uint8_t[]){MOD_LIST STOCK}) ==                                  \
                            sizeof((const uint8_t[]){MOD_LIST NEW}),                                  \
                        "MOD_BYTES needs as many new bytes as stock ones");                           \
     })}
#define MOD_LIST(...) __VA_ARGS__
// The four bytes at ADDRESS hold the address STOCK, and will hold DATA's. Where DATA is differs from
// one run to the next, so only for an address that the game uses at once and never stores.
#define MOD_POINTER(ADDRESS, STOCK, DATA) \
    {.kind = MOD_KIND_POINTER, .address = ADDRESS, .target = STOCK, .size = 4, .hook = DATA}

// Pointers that Podrace fills in. Everything else a mod keeps goes in its memory.
#define MOD_FILLED_IN static __attribute__((section(".modptr")))
#define MOD_ORIGINAL(RETURN, NAME, ARGUMENTS) MOD_FILLED_IN RETURN(*NAME) ARGUMENTS

// A function of the game's: MOD_GAME(int, 0x401234, (int, float))(1, 2.0f)
#define MOD_GAME(RETURN, ADDRESS, ARGUMENTS) ((RETURN(*) ARGUMENTS)(ADDRESS))
// A value of the game's: MOD_VALUE(uint32_t, 0x7731fc) = 1
#define MOD_VALUE(TYPE, ADDRESS) (*(TYPE volatile *)(ADDRESS))

// --- While the game runs ----------------------------------------------------------------------------

enum { MOD_JUMP = 0x10, MOD_ATTACK = 0x20, MOD_SPECIAL = 0x40, MOD_TAG = 0x80, MOD_PAUSE = 0x100 };
enum { MOD_L = 0x200, MOD_R = 0x400 }; // Free Play's switch left and right, L and R on GameCube.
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
// In the game's own font. The screen is 640 by 480 from its top left corner, whatever its real size,
// and `size` 1 is the size of the game's menus. The text is UTF-8.
void mod_text(float x, float y, float size, uint32_t colour, ModAlign align, const char *text);
// A flat box. `opacity` is 0 to 1.
void mod_box(float x, float y, float width, float height, uint32_t colour, float opacity);
// Moves PLACE, a point in the game's world, to where the player sees it. For a moment after a correction in
// a room, Podrace draws the characters and the camera away from where the game has them. OBJECT is the
// character that the point goes with, or NULL.
void mod_drawn_at(const void *object, float place[3]);

// --- Anywhere ---------------------------------------------------------------------------------------

// How wide mod_text would draw this, on its screen of 640. 0 before the game has its font.
float mod_text_width(float size, const char *text);
// What the launcher calls Player 1 (0) or Player 2 (1), in letters that the game's font has. "P1" or "P2"
// without a name. Only for showing: it holds until the next call.
const char *mod_player_name(int player);

// One line in the game's log. Not from a step that is run again.
void mod_log(const char *text);

extern const Mod mod;
