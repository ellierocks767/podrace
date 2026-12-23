// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>

// Both the runner's DXVK probe and the game's hooks must make the same choice.
static inline BOOL on_wine(void) {
    return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != NULL;
}

// Only on Wine, whose own Direct3D paces frames worse. On Windows DXVK's frames went through the
// desktop compositor even in fullscreen (NVIDIA 621.47), which showed some late and skipped others.
// PODRACE_PC_DXVK=0 turns it off.
static inline BOOL dxvk_wanted(void) {
    char value[4];
    return on_wine() &&
           !(GetEnvironmentVariableA("PODRACE_PC_DXVK", value, sizeof(value)) == 1 && value[0] == '0');
}

static inline BOOL stock_timing(void) {
    char value[2];
    return GetEnvironmentVariableA("PODRACE_PC_STOCK", value, sizeof(value)) == 1 &&
           value[0] == '1' &&
           !(GetEnvironmentVariableA("PODRACE_PC_LINK", value, sizeof(value)) == 1 &&
             value[0] == '1') &&
           GetEnvironmentVariableW(L"PODRACE_PC_REPLAY", NULL, 0) <= 1;
}
