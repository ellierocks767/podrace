// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

// The game's cameras, menus and movies are all made for 4:3 and fill whatever size it draws at.
// So it always draws at 4:3, and bars fill the rest of the screen.

// The largest 4:3 size within the chosen one. Even, so a bar is the same on both sides.
static inline void picture_size(UINT *width, UINT *height) {
    if (*width * 3 > *height * 4)
        *width = *height * 4 / 3 & ~1u;
    else
        *height = *width * 3 / 4 & ~1u;
}

// Where that picture goes on the screen.
static inline RECT picture_on(LONG width, LONG height) {
    LONG w = min(width, MulDiv(height, 4, 3)), h = min(height, MulDiv(width, 3, 4));
    LONG x = (width - w) / 2, y = (height - h) / 2;
    return (RECT){x, y, x + w, y + h};
}
