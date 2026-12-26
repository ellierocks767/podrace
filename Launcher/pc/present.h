// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

size_t present_format(char *line, size_t cap, BOOL reset);
void present_report(void);
BOOL present_fast_pair(void);
BOOL present_hook_stock(void);
BOOL present_hook_display(BOOL use_window, UINT width, UINT height, BOOL trace);
void present_note_sample(void);
void present_begin_render(void);
void present_end_render(void);
void present_clear_sample(void);
// The display mode for the resolution the game wants, in place of 0x539f30.
void *__attribute__((thiscall)) present_find_mode(void *device, UINT width, UINT height);
// While the game resets a lost device.
void present_recovering(BOOL now);
// Redraws the frozen last game frame + live replay controls while paused.
void present_replay_redraw(void);
