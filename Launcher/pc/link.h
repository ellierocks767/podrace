// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include "pad-word.h"

BOOL link_start(void);
void link_frame(PadWord pads[2]);
void link_step(int *flag);
BOOL link_settle(PadWord pads[2]);
// The two games stopped matching. Lasts until both restart.
BOOL link_desynced(void);
BOOL link_predicting(void);
BOOL link_replaying(void);
BOOL link_correction_pending(void);
BOOL link_retry(void);
BOOL link_room(void); // Just before the game builds a room.
unsigned link_current(void);
double link_sample_ms(unsigned frame);
void link_fallback(void);
int link_ping_ms(void);
int link_seat(void);
// Ends the run for a fast restart, telling the launcher "reset".
void link_reset(void);
// hooks.c runs this on the game's thread while it waits for the partner.
void link_waiting(void);
