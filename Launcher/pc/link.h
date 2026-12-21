// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

BOOL link_start(void);
void link_frame(WORD pads[2]);
void link_step(int *flag);
BOOL link_settle(WORD pads[2]);
BOOL link_predicting(void);
BOOL link_replaying(void);
BOOL link_retry(void);
unsigned link_current(void);
unsigned link_confirmed(void);
double link_sample_ms(unsigned frame);
BOOL link_verifying(void);
void link_fallback(void);
int link_ping_ms(void);
// Ends the run for a fast restart, telling the launcher "reset".
void link_reset(void);
