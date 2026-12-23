// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include "window.h"

void *snapshot_arena(unsigned size, const char *file, int line);
void snapshot_reset(void);
BOOL snapshot_has(unsigned frame);
BOOL snapshot_save(unsigned frame, int flag);
void snapshot_load(unsigned frame, int *flag);
void snapshot_device_reset(BOOL done);
void snapshot_report(unsigned replayed, LONGLONG elapsed);

// For a desync repair. Pages count through the arena, then through the blocks of the globals.
unsigned snapshot_arena_pages(void);
unsigned snapshot_pages(void);
BYTE *snapshot_place(unsigned page, unsigned *size);
// Points at each page as it was at a kept frame, until the next save or load. Returns its flag.
int snapshot_view(unsigned frame, const BYTE **pages);
// Puts back every page that base() has, undoes what changed since the last save, and starts a
// new history.
BOOL snapshot_rebase(const BYTE *(*base)(unsigned page));
