// SPDX-License-Identifier: GPL-2.0-or-later
// Replays of the PC game: replay.c plays them and replay-write.c records them, in the format of
// replay-format.h. A frame is one step of the game's main loop, counted from 1. What a file says
// about frame N is about the game as that step begins.
#pragma once
#include <stdint.h>
#include <windows.h>
#include "pad-word.h"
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

// Fast-forward, seeking, speed and pause hooks (used by link.c, hooks.c, replayed.c, present.c).
BOOL replay_skip_render(void);
void replay_pump_seek(void);
BOOL replay_paused(void);
void replay_pause_loop(void);

// Timeline markers & UI state snapshot for replay-ui.c.
enum {
    REPLAY_MARKER_LEVEL = 1,
    REPLAY_MARKER_LOAD = 2,
    REPLAY_MARKER_PAUSE = 3,
    REPLAY_MARKER_DESYNC = 4,
};

typedef struct {
    uint32_t frame;
    uint8_t kind;
    int32_t value;
} ReplayMarker;

typedef struct {
    uint32_t start_frame;
    uint32_t end_frame;
    int32_t level;
    uint8_t kind;
    uint8_t flags;
    char name[64];
} ReplayRoom;

typedef struct {
    uint32_t frame;
    uint32_t total;
    uint32_t target; // 0 when not seeking
    int seek_percent;
    uint32_t max_cached;
    BOOL paused;
    BOOL seeking;
    BOOL seeked;
    int speed_index;
    const ReplayMarker *markers;
    uint32_t marker_count;
    const ReplayRoom *rooms;
    uint32_t room_count;
} ReplayUiState;

void replay_ui_snapshot(ReplayUiState *out);
const char *replay_level_name(int32_t level);

// Interactive controls called by replay-ui.c (from the window thread / pause loop).
void replay_toggle_pause(void);
void replay_request_seek(uint32_t target);
void replay_request_relative(int delta_frames);
void replay_step_frame(int delta);
void replay_adjust_speed(int delta);
void replay_cycle_speed(void);
void replay_reset_speed(void);
void replay_jump_level(int direction);
void replay_stop_now(void);

// The words every check of the game's state covers, and their hash, which also covers what the mods
// that change the game keep.
uint32_t game_state(uint32_t words[STATE_WORDS]);
extern const uintptr_t replay_seeds[ROOM_SEEDS]; // Where the game keeps its random seeds.

// A game's last `length` steps, each at its frame modulo that. Those up to `confirmed` are final.
typedef struct {
    unsigned confirmed, cursor, length;
    const PadWord (*used)[2];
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
void replay_note(unsigned kind, unsigned frame);       // EVENT_*
void replay_room_built(unsigned frame, BOOL reseeded); // As a room's world is about to be built.

// Playing or recording outside co-op. The flag is update's argument, NULL once it has run.
void replay_step(int *flag);
void replay_leaving(void); // The game is about to load something.
void replay_play_frame(PadWord pads[2]);
void replay_record_step(PadWord pads[2]);

void replay_close(void);

// Between replay.c and replay-write.c.
BOOL replay_record(const WCHAR *path, BOOL alone);
void replay_record_flag(const int *flag);
void replay_record_leave(void);
void replay_room(unsigned frame, BOOL reseeded);
unsigned replay_recorded(void);
