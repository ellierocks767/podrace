// SPDX-License-Identifier: GPL-2.0-or-later
#include "game-start.c"
#include "affinity.c"
#include <assert.h>

static void cpus(void) {
    SYSTEM_CPU_SET_INFORMATION sets[7] = {0};
    for (unsigned i = 0; i < ARRAYSIZE(sets); ++i) {
        sets[i].Size = sizeof(*sets);
        sets[i].Type = CpuSetInformation;
        sets[i].CpuSet.Id = 0x100 + i;
        sets[i].CpuSet.EfficiencyClass = i > 1;
    }
    sets[4].CpuSet.Allocated = TRUE; // to another program
    sets[5].CpuSet.Group = 1;
    const BYTE *data = (void *)sets;
    ULONG ids[7] = {0};
    assert(fast_cpus(data, sizeof(sets), 0, ids, 7) == 3);
    assert(ids[0] == 0x102 && ids[1] == 0x103 && ids[2] == 0x106);
    // One fast processor isn't a choice, and neither are processors that are all alike.
    assert(!fast_cpus(data, 3 * sizeof(*sets), 0, ids, 7));
    assert(!fast_cpus(data, 2 * sizeof(*sets), 0, ids, 7));
    assert(!fast_cpus(data, sizeof(sets), 1, ids, 7));
    sets[0].Size = 0;
    assert(!fast_cpus(data, sizeof(sets), 0, ids, 7));
    game_affinity();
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

// The game must take a d3d9.dll that a player put in its folder over the system's, although its
// executable is somewhere else. Wine only does that for the executable's own folder.
static void dlls(void) {
    WCHAR root[MAX_PATH], before[MAX_PATH], from[MAX_PATH], to[MAX_PATH], self[MAX_PATH];
    if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version"))
        return;
    assert(GetCurrentDirectoryW(MAX_PATH, before) && GetTempPathW(MAX_PATH, from));
    assert(GetTempFileNameW(from, L"pc", 0, root) && DeleteFileW(root) && CreateDirectoryW(root, NULL));
    assert(GetSystemDirectoryW(from, MAX_PATH) && GetModuleFileNameW(NULL, self, MAX_PATH));
    wcscat(from, L"\\d3d9.dll");
    swprintf(to, MAX_PATH, L"%ls\\d3d9.dll", root);
    assert(CopyFileW(from, to, FALSE) && SetCurrentDirectoryW(root));
    for (int on = 0; on < 2; ++on) {
        STARTUPINFOW startup = {.cb = sizeof(startup)};
        PROCESS_INFORMATION child;
        WCHAR command[] = L"test dlls";
        DWORD code;
        game_dlls(on);
        assert(CreateProcessW(self, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &child));
        game_dlls(FALSE);
        assert(WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0);
        assert(GetExitCodeProcess(child.hProcess, &code) && code == (on ? 40 : 41));
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
    assert(SetCurrentDirectoryW(before) && DeleteFileW(to) && RemoveDirectoryW(root));
}

// 40 if d3d9.dll came from the current folder, 41 if not.
static int which_dll(void) {
    WCHAR here[MAX_PATH], there[MAX_PATH];
    HMODULE dll = LoadLibraryW(L"d3d9.dll");
    if (!dll || !GetModuleFileNameW(dll, there, MAX_PATH) || !GetFullPathNameW(L"d3d9.dll", MAX_PATH, here, NULL))
        return 42;
    return _wcsicmp(here, there) ? 41 : 40;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "dlls"))
        return which_dll();
    cpus();
    cache();
    dlls();
    puts("game-start-test: all passed");
    return 0;
}
