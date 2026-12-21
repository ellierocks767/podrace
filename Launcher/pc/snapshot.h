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
