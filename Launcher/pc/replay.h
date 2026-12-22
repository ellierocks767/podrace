// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <windows.h>

// Initialize PC replay recording (PODRACE_PC_RECORD) or playback (PODRACE_PC_REPLAY).
// Returns FALSE if the requested replay mode cannot be initialized (e.g. invalid file).
BOOL replay_init(BOOL linked);
BOOL replay_recording(void);
BOOL replay_playing(void);
unsigned replay_current(void);
BOOL replay_fast(void);

// Record newly confirmed linked frames from link.c's ring buffers (non-blocking).
void replay_confirm(unsigned confirmed, unsigned cursor, unsigned history_len,
                    const WORD (*used)[2], const uint32_t *hashes);

// Feed the next recorded frame's inputs and verify periodic state hashes.
void replay_play_frame(WORD pads[2]);

// Flush any buffered recording frames and append the footer before process exit.
void replay_close(void);
