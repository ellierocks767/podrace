// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

// The runner's side of crash and freeze reports. See crash.h.
extern DWORD watch_freeze_ms; // how long without a new picture counts as a freeze
void watch_open(HANDLE process, DWORD process_id, DWORD thread_id); // before the game's hooks load
DWORD watch_run(void); // until the game ends; logs how it did and returns its exit code
void watch_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
void watch_close(void);
