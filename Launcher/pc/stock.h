// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

// Both the runner's DXVK probe and the game's hooks must make the same choice.
static inline BOOL stock_timing(void) {
    char value[2];
    return GetEnvironmentVariableA("PODRACE_PC_STOCK", value, sizeof(value)) == 1 &&
           value[0] == '1' &&
           !(GetEnvironmentVariableA("PODRACE_PC_LINK", value, sizeof(value)) == 1 &&
             value[0] == '1') &&
           GetEnvironmentVariableW(L"PODRACE_PC_REPLAY", NULL, 0) <= 1;
}
