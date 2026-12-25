// SPDX-License-Identifier: GPL-2.0-or-later
// Runs the mods that are turned on: PODRACE_PC_MODS holds their ids, with commas between.
#pragma once
#include <stdint.h>
#include <windows.h>
#include "mod.h"
#include "textures.h"

// mods.py writes this list from mods/ when it builds them. It ends with an entry without a mod.
typedef struct {
    const Mod *mod;
    const char *id, *name;
    BOOL changes_game;
    const ModTexture *textures;
    unsigned texture_count;
} ModEntry;
extern const ModEntry mod_entries[];

// Last of all the changes to the game. FALSE if it must not run, once the launcher has been told why.
BOOL mods_install(void);
BOOL mods_step_wanted(void); // Whether any that is on needs mods_step().
void mods_step(unsigned frame, const WORD pads[2]);

// The mods that change the game keep their memory at the end of the game's own, so whatever saves,
// compares, repairs or restores that covers them too. 0 when none of them keeps any.
unsigned mods_shared_size(void); // In bytes.
void mods_place(BYTE *memory);   // Where it goes, before the first step.
uint32_t mods_hash(uint32_t hash);

// The others can differ between the two games of a room, so theirs is kept apart.
void mods_save(unsigned frame);
void mods_load(unsigned frame);
