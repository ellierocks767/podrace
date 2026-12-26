// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <windows.h>

// Each frame hashes one group, so the whole level is checked every AUDIT_GROUPS frames.
enum { AUDIT_GROUPS = 8 };
void audit_arena(void *base, unsigned size);
uint16_t audit_hash(unsigned frame);
// Whether every game keeps this word of the executable the same.
BOOL audit_counter(DWORD address);
BOOL audit_counter_overlaps(DWORD start, DWORD end);
const char *audit_name(unsigned frame);
void audit_test_drift(unsigned frame);
