// SPDX-License-Identifier: GPL-2.0-or-later
// The launcher validates the JP install and sets the game's working directory.
// Keep this helper 32-bit so the Wine and Windows loaders use the game's ABI.
#include <windows.h>
#include <stdio.h>

static BOOL load_hooks(HANDLE game) {
    WCHAR path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!n || n == MAX_PATH)
        return FALSE;
    WCHAR *name = wcsrchr(path, L'\\');
    if (!name || wcscpy_s(name + 1, MAX_PATH - (name + 1 - path), L"podrace-pc.dll"))
        return FALSE;

    SIZE_T size = (wcslen(path) + 1) * sizeof(WCHAR);
    void *buffer = VirtualAllocEx(game, NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buffer)
        return FALSE;
    DWORD module = 0;
    if (WriteProcessMemory(game, buffer, path, size, NULL)) {
        HANDLE loader = CreateRemoteThread(game, NULL, 0,
                                           (LPTHREAD_START_ROUTINE)(void *)GetProcAddress(
                                               GetModuleHandleW(L"kernel32"), "LoadLibraryW"),
                                           buffer, 0, NULL);
        if (loader) {
            if (WaitForSingleObject(loader, INFINITE) == WAIT_OBJECT_0)
                GetExitCodeThread(loader, &module);
            CloseHandle(loader);
        }
    }
    VirtualFreeEx(game, buffer, 0, MEM_RELEASE);
    return module != 0;
}

int wmain(void) {
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    // Give the GUI child the launcher's pipes explicitly. No line buffering,
    // address logging, or second relay thread in the runner.
    char mode[2];
    BOOL linked = GetEnvironmentVariableA("PODRACE_PC_LINK", mode, sizeof(mode)) == 1 &&
                  mode[0] == '1';
    if (linked) {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        HANDLE pipes[] = {startup.hStdInput, startup.hStdOutput, startup.hStdError};
        for (unsigned i = 0; i < 3; ++i)
            if (!SetHandleInformation(pipes[i], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
                return 1;
        puts("lk {\"status\":\"connecting\",\"detail\":\"Starting PC link\"}");
        fflush(stdout);
    }
    PROCESS_INFORMATION child;
    WCHAR command[] = L"LegoStarwars.exe";
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION policy = {0};
    policy.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job ||
        !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &policy, sizeof(policy)) ||
        !CreateProcessW(L".\\LegoStarwars.exe", command, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL,
                        NULL, &startup, &child)) {
        fprintf(stderr, "PC startup failed (%lu)\n", GetLastError());
        if (linked)
            puts("lk {\"status\":\"ended\",\"detail\":\"PC startup failed\"}");
        return 1;
    }

    DWORD result = 2;
    if (!AssignProcessToJobObject(job, child.hProcess) || !load_hooks(child.hProcess) ||
        ResumeThread(child.hThread) == (DWORD)-1) {
        fprintf(stderr, "Could not initialize Podrace PC hooks (%lu)\n", GetLastError());
        TerminateProcess(child.hProcess, result);
    } else {
        WaitForSingleObject(child.hProcess, INFINITE);
        GetExitCodeProcess(child.hProcess, &result);
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    CloseHandle(job);
    if (linked)
        printf("lk {\"status\":\"ended\",\"detail\":\"%s\"}\n",
               result ? "PC link failed" : "Game closed");
    return (int)result;
}
