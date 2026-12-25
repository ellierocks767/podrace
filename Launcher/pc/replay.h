// SPDX-License-Identifier: GPL-2.0-or-later
// Replays of the PC game: replay.c plays them and replay-write.c records them, in the format of
// replay-format.h. A frame is one step of the game's main loop, counted from 1. What a file says
// about frame N is about the game as that step begins.
#pragma once
#include <stdint.h>
#include <windows.h>
#include "replay-format.h"

BOOL replay_init(BOOL linked); // FALSE if the game must not run.
BOOL replay_recording(void);
BOOL replay_recording_alone(void);
BOOL replay_playing(void);
unsigned replay_current(void); // The step being played, or being recorded outside co-op.
BOOL replay_fast(void);
// A line for the launcher. The status "ended" gives the reason a game stops.
void tell_launcher(const char *status, const char *format, ...);
void replay_ended(void); // The game is closing. Gives the result if that was the file's last step.

// The words every check of the game's state covers, and their hash, which also covers what the mods
// that change the game keep.
uint32_t game_state(uint32_t words[STATE_WORDS]);
extern const uintptr_t replay_seeds[ROOM_SEEDS]; // Where the game keeps its random seeds.

// A game's last `length` steps, each at its frame modulo that. Those up to `confirmed` are final.
typedef struct {
    unsigned confirmed, cursor, length;
    const WORD (*used)[2];
    const uint32_t *hashes;
    const uint32_t (*states)[STATE_WORDS];
    const double *times;
} ReplayHistory;
void replay_confirm(const ReplayHistory *history); // Once the step at the cursor has been saved.
void replay_leave(const ReplayHistory *history);   // Before the saved steps are forgotten.

// Cause is what differed: bits 0 to 17 are the words of the game's state (see repair.c)
// and bit 18 is a mod's memory.
enum { REPLAY_DESYNC = 1, REPLAY_REPAIRED, REPLAY_GAVE_UP };
void replay_event(unsigned kind, unsigned seat, unsigned mismatch, unsigned at, unsigned through,
                  uint32_t cause);
void replay_note(unsigned kind, unsigned frame); // EVENT_*
void replay_room_built(unsigned frame, BOOL reseeded); // As a room's world is about to be built.

// Playing or recording outside co-op. The flag is update's argument, NULL once it has run.
void replay_step(int *flag);
void replay_leaving(void); // The game is about to load something.
void replay_play_frame(WORD pads[2]);
void replay_record_step(WORD pads[2]);

void replay_close(void);

// Between replay.c and replay-write.c.
BOOL replay_record(const WCHAR *path, BOOL alone);
void replay_record_flag(const int *flag);
void replay_record_leave(void);
void replay_room(unsigned frame, BOOL reseeded);
unsigned replay_recorded(void);
