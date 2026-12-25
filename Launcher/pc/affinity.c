// SPDX-License-Identifier: GPL-2.0-or-later
#define _WIN32_WINNT 0x0a00
#include "game-start.h"
#include "stock.h"
#include <stdio.h>

// One logical processor for the simulation only. JP's loader waits on an event and sound
// sleeps between updates. Neither needs to contend with a frame, nor do pads, link or DXVK.
// Keep the OS's ideal processor on a tie, otherwise spread games over physical cores.
static DWORD choose_cpu(const BYTE *info, DWORD size, GROUP_AFFINITY allowed, PROCESSOR_NUMBER ideal,
                        DWORD seed) {
    DWORD cores[256] = {0};
    unsigned best = 0;
    for (DWORD at = 0; at < size;) {
        const SYSTEM_CPU_SET_INFORMATION *set = (const void *)(info + at);
        if (size - at < sizeof(*set) || set->Size < sizeof(*set) || set->Size > size - at)
            return 0;
        at += set->Size;
        if (set->Type != CpuSetInformation || set->CpuSet.Group != allowed.Group ||
            set->CpuSet.Parked || (set->CpuSet.Allocated && !set->CpuSet.AllocatedToTargetProcess))
            continue;
        unsigned cpu = set->CpuSet.LogicalProcessorIndex, efficiency = set->CpuSet.EfficiencyClass;
        // WOW64 masks cannot express processors 32-63. Never fold them onto lower bits.
        if (cpu >= 32 || !(allowed.Mask & (1ul << cpu)) || efficiency < best)
            continue;
        if (efficiency > best) {
            best = efficiency;
            memset(cores, 0, sizeof(cores));
        }
        DWORD *core = &cores[set->CpuSet.CoreIndex];
        if (!*core || (ideal.Group == allowed.Group && cpu == ideal.Number))
            *core = 1ul << cpu;
    }
    unsigned count = 0;
    for (unsigned i = 0; i < ARRAYSIZE(cores); ++i) {
        if (!cores[i])
            continue;
        if (ideal.Group == allowed.Group && ideal.Number < 32 && cores[i] == (1ul << ideal.Number))
            return cores[i];
        cores[count++] = cores[i];
    }
    return count ? cores[seed % count] : 0;
}

void game_affinity(void) {
    HANDLE game = GetCurrentProcess(), thread = GetCurrentThread();
    GROUP_AFFINITY affinity;
    if (!GetThreadGroupAffinity(thread, &affinity)) {
        fprintf(stderr, "Podrace PC: affinity unknown (thread query failed, error %lu)\n", GetLastError());
        return;
    }
    PROCESSOR_NUMBER ideal = {.Number = 255};
    // Wine reports CPU zero even for simultaneous games.
    if (!on_wine() && !GetThreadIdealProcessorEx(thread, &ideal))
        ideal.Number = 255;
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    // Older Wine builds lack some CPU set APIs. Leave an explicit CPU set alone.
    typedef BOOL(WINAPI *Selected)(HANDLE, ULONG *, ULONG, ULONG *);
    Selected defaults = (void *)GetProcAddress(kernel, "GetProcessDefaultCpuSets");
    Selected selected = (void *)GetProcAddress(kernel, "GetThreadSelectedCpuSets");
    typedef BOOL(WINAPI *Query)(SYSTEM_CPU_SET_INFORMATION *, ULONG, ULONG *, HANDLE, ULONG);
    Query query = (void *)GetProcAddress(kernel, "GetSystemCpuSetInformation");
    ULONG count = 0, size = 0;
    DWORD error = 0;
    const char *status = "CPU information unavailable";
    if ((defaults && (!defaults(game, NULL, 0, &count) || count)) ||
        (selected && (!selected(thread, NULL, 0, &count) || count))) {
        status = "keeping existing CPU sets";
    } else if (query) {
        query(NULL, 0, &size, game, 0);
        BYTE *info = size ? malloc(size) : NULL;
        if (info && query((void *)info, size, &size, game, 0)) {
            DWORD seed = (GetCurrentProcessId() * 2654435769u) >> 16;
            DWORD cpu = choose_cpu(info, size, affinity, ideal, seed);
            if (!cpu) {
                status = "no suitable CPU";
            } else if (!SetThreadAffinityMask(thread, cpu)) {
                error = GetLastError();
                status = "set failed";
            } else if (!GetThreadGroupAffinity(thread, &affinity)) {
                fprintf(stderr, "Podrace PC: affinity unknown (readback failed, error %lu)\n", GetLastError());
                free(info);
                return;
            } else {
                status = affinity.Mask == cpu ? "simulation only" : "requested mask not in effect";
            }
        } else {
            error = info || !size ? GetLastError() : ERROR_OUTOFMEMORY;
        }
        free(info);
    }
    fprintf(stderr, "Podrace PC: affinity main group=%u mask=0x%08lx (%s, error %lu)\n",
            affinity.Group, affinity.Mask, status, error);
}
