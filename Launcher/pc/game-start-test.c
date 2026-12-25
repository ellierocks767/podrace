// SPDX-License-Identifier: GPL-2.0-or-later
#include "game-start.c"
#include "affinity.c"
#include <assert.h>

static void cpus(void) {
    SYSTEM_CPU_SET_INFORMATION sets[7] = {0};
    for (unsigned i = 0; i < ARRAYSIZE(sets); ++i) {
        sets[i].Size = sizeof(*sets);
        sets[i].Type = CpuSetInformation;
        sets[i].CpuSet.LogicalProcessorIndex = i;
        sets[i].CpuSet.CoreIndex = i;
        sets[i].CpuSet.EfficiencyClass = i ? 1 : 0;
    }
    sets[2].CpuSet.CoreIndex = 1; // sibling of CPU 1
    sets[3].CpuSet.Parked = TRUE;
    sets[4].CpuSet.Allocated = TRUE;
    sets[5].CpuSet.Group = 1;
    sets[6].CpuSet.LogicalProcessorIndex = 33;
    GROUP_AFFINITY allowed = {.Mask = 0xff};
    PROCESSOR_NUMBER ideal = {0};
    const BYTE *data = (void *)sets;
    assert(choose_cpu(data, sizeof(sets), allowed, ideal, 0) == 2);
    ideal.Number = 2;
    assert(choose_cpu(data, sizeof(sets), allowed, ideal, 0) == 4);
    allowed.Mask = 1;
    assert(choose_cpu(data, sizeof(sets), allowed, ideal, 0) == 1);
    allowed.Mask = 0xf8;
    assert(!choose_cpu(data, sizeof(sets), allowed, ideal, 0));
    allowed.Group = 1;
    assert(choose_cpu(data, sizeof(sets), allowed, ideal, 0) == 32);
    sets[0].Size = 0;
    assert(!choose_cpu(data, sizeof(sets), allowed, ideal, 0));
}

static void cache(void) {
    static BYTE bytes[JP_SIZE];
    WCHAR parent[MAX_PATH];
    GameImage root = {0};
    assert(GetTempPathW(MAX_PATH, parent));
    assert(GetTempFileNameW(parent, L"pc", 0, root.path));
    assert(DeleteFileW(root.path) && CreateDirectoryW(root.path, NULL));
    GameImage first = root, second = root, recovered = root;
    cache_image(&first, bytes);
    assert(first.file && !first.fallback);
    cache_image(&second, bytes);
    assert(second.file && !wcscmp(first.path, second.path));
    // Even a full-size executable in the cache is never a valid source.
    static BYTE readback[JP_SIZE];
    assert(SetFilePointer(first.file, 0, NULL, FILE_BEGIN) == 0);
    assert(jp_image(first.file, readback) == WRONG);
    CloseHandle(first.file);
    CloseHandle(second.file);

    // Damage at the end of an otherwise correct copy must be detected too.
    bytes[JP_SIZE - 1] = 1;
    assert(!verified_copy(first.path, bytes));
    cache_image(&recovered, bytes);
    assert(recovered.file && !wcscmp(first.path, recovered.path));
    CloseHandle(recovered.file);
    assert(DeleteFileW(first.path));
    *wcsrchr(first.path, L'\\') = 0;
    assert(RemoveDirectoryW(first.path));
    *wcsrchr(first.path, L'\\') = 0;
    assert(RemoveDirectoryW(first.path) && RemoveDirectoryW(root.path));
}

int main(void) {
    cpus();
    cache();
    puts("game-start-test: all passed");
    return 0;
}
