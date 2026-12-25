// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

// Held open without write or delete sharing until CreateProcess has mapped the verified file.
typedef struct {
    WCHAR path[MAX_PATH];
    HANDLE file;
    const char *fallback;
    DWORD error;
} GameImage;

// FALSE only for a positively identified wrong executable.
BOOL prepare_image(GameImage *image);

// In the game, once the display driver has started its workers.
void game_affinity(void);
