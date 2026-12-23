// SPDX-License-Identifier: GPL-2.0-or-later
//
// Tells a system object's address from a number that happens to look like one.
#pragma once
#include <windows.h>

static struct {
    DWORD start, end;
    BOOL readable, image, code;
} region; // The last one asked about. Forgotten before each message, as memory comes and goes.

static void find_region(DWORD address) {
    if (address >= region.start && address <= region.end)
        return;
    MEMORY_BASIC_INFORMATION about;
    memset(&region, 0, sizeof(region));
    if (!VirtualQuery((void *)address, &about, sizeof(about)))
        return;
    region.start = (DWORD)about.BaseAddress;
    region.end = region.start + (about.RegionSize - 1);
    region.readable = about.State == MEM_COMMIT && !(about.Protect & (PAGE_NOACCESS | PAGE_GUARD));
    region.image = about.Type == MEM_IMAGE;
    region.code = region.readable && (about.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                                                       PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

// A Direct3D object is on a heap and starts with the address of a table in a library, which starts
// with the addresses of its QueryInterface, AddRef and Release. The game also packs floats at odd
// places, so a word of one can be any number, including an address inside a library. Everything is
// read through the system, as another thread may be freeing it.
static BOOL system_object(DWORD value) {
    DWORD table, methods[3];
    find_region(value);
    if (!region.readable || region.image ||
        !ReadProcessMemory(GetCurrentProcess(), (void *)value, &table, sizeof(table), NULL))
        return FALSE;
    find_region(table);
    if (!region.readable || !region.image ||
        !ReadProcessMemory(GetCurrentProcess(), (void *)table, methods, sizeof(methods), NULL))
        return FALSE;
    for (unsigned i = 0; i < ARRAYSIZE(methods); ++i) {
        find_region(methods[i]);
        if (!region.code)
            return FALSE;
    }
    return TRUE;
}
