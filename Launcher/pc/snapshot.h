// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include "window.h"

void *snapshot_arena(unsigned size, const char *file, int line);
// Whether the next step, given Update's flag, can be undone. The opening menus, the pause menu, saves,
// cutscenes and fades between rooms can: link_retry() confirms each file operation inside them. A
// step with a load queued can't, and neither can one after a fade has finished, because the game may
// leave the room's loop there and replace the arena. Exact only once Update returns.
BOOL snapshot_undoable(const int *flag);
BOOL snapshot_allowed(const int *flag); // And saved, which takes an arena of ours.
void snapshot_reset(void);
BOOL snapshot_has(unsigned frame);
BOOL snapshot_save(unsigned frame, int flag);
void snapshot_load(unsigned frame, int *flag);
void snapshot_device_reset(BOOL done);
void snapshot_report(unsigned replayed, double replay_ms);

// For a desync repair. Pages count through the arena, then through the blocks of the globals.
unsigned snapshot_arena_pages(void);
unsigned snapshot_pages(void);
BYTE *snapshot_place(unsigned page, unsigned *size);
// Points at each page as it was at a kept frame, until the next save or load. Returns its flag.
int snapshot_view(unsigned frame, const BYTE **pages);
// Puts back every page that base() has, undoes what changed since the last save, and starts a
// new history.
BOOL snapshot_rebase(const BYTE *(*base)(unsigned page));
