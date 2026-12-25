// SPDX-License-Identifier: GPL-2.0-or-later
// Pictures that mods show in place of the game's own textures.
#pragma once
#include <windows.h>

// mods.py makes one of these for each file in a mod's textures/ folder. The file's name is the stock
// texture's: its size, and the start of the SHA-256 of its image.
typedef struct {
    unsigned width, height;
    BYTE hash[8];
    const char *name;
    const BYTE *png;
    unsigned size;
} ModTexture;

// The name of the mod that already replaces this texture, or NULL.
const char *texture_taken(const ModTexture *texture);
// `count` textures of the mod called `mod`. FALSE when there are too many mods.
BOOL textures_add(const ModTexture *list, unsigned count, const char *mod);
// Once they are all in. FALSE if this isn't the game they are for.
BOOL textures_install(void);
