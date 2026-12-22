// SPDX-License-Identifier: GPL-2.0-or-later
// The launcher validates the JP install and sets the game's working directory.
// Keep this helper 32-bit so the Wine and Windows loaders use the game's ABI.
#include <windows.h>
#include <stdio.h>

static BOOL load_hooks(HANDLE game) {
    WCHAR path[4096];
    DWORD n = GetModuleFileNameW(NULL, path, (DWORD)(sizeof(path) / sizeof(path[0])));
    if (!n || n >= (DWORD)(sizeof(path) / sizeof(path[0]))) {
        fprintf(stderr, "Podrace PC: could not locate runner path (%lu)\n", GetLastError());
        fflush(stderr);
        return FALSE;
    }
    WCHAR *name = wcsrchr(path, L'\\');
    WCHAR *slash = wcsrchr(path, L'/');
    if (slash && (!name || slash > name))
        name = slash;
    if (!name ||
        wcscpy_s(name + 1, (sizeof(path) / sizeof(path[0])) - (size_t)(name + 1 - path),
                 L"podrace-pc.dll")) {
        fprintf(stderr, "Podrace PC: runner path too long for podrace-pc.dll\n");
        fflush(stderr);
        return FALSE;
    }

    SIZE_T size = (wcslen(path) + 1) * sizeof(WCHAR);
    void *buffer = VirtualAllocEx(game, NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buffer) {
        fprintf(stderr, "Podrace PC: VirtualAllocEx failed (%lu)\n", GetLastError());
        fflush(stderr);
        return FALSE;
    }
    DWORD module = 0;
    if (WriteProcessMemory(game, buffer, path, size, NULL)) {
        HANDLE loader = CreateRemoteThread(game, NULL, 0,
                                           (LPTHREAD_START_ROUTINE)(void *)GetProcAddress(
                                               GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"),
                                           buffer, 0, NULL);
        if (loader) {
            if (WaitForSingleObject(loader, INFINITE) == WAIT_OBJECT_0)
                GetExitCodeThread(loader, &module);
            CloseHandle(loader);
        } else {
            fprintf(stderr, "Podrace PC: CreateRemoteThread failed (%lu)\n", GetLastError());
            fflush(stderr);
        }
    } else {
        fprintf(stderr, "Podrace PC: WriteProcessMemory failed (%lu)\n", GetLastError());
        fflush(stderr);
    }
    VirtualFreeEx(game, buffer, 0, MEM_RELEASE);
    if (!module) {
        fprintf(stderr, "Podrace PC: LoadLibraryW failed for podrace-pc.dll\n");
        fflush(stderr);
    }
    return module != 0;
}

int wmain(void) {
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    // Give the GUI child the launcher's handles explicitly so both linked `lk`
    // pipes and solo log redirection work on native Windows as well as Wine.
    char mode[2];
    BOOL linked = GetEnvironmentVariableA("PODRACE_PC_LINK", mode, sizeof(mode)) == 1 &&
                  mode[0] == '1';
    HANDLE std_in = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE std_out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE std_err = GetStdHandle(STD_ERROR_HANDLE);
    BOOL has_in = std_in && std_in != INVALID_HANDLE_VALUE;
    BOOL has_out = std_out && std_out != INVALID_HANDLE_VALUE;
    BOOL has_err = std_err && std_err != INVALID_HANDLE_VALUE;
    BOOL inherit = FALSE;
    if (linked) {
        if (!has_in || !has_out ||
            !SetHandleInformation(std_in, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) ||
            !SetHandleInformation(std_out, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) ||
            (has_err && !SetHandleInformation(std_err, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))) {
            fprintf(stderr, "Podrace PC: link stdio handles unavailable (%lu)\n", GetLastError());
            fflush(stderr);
            return 1;
        }
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = std_in;
        startup.hStdOutput = std_out;
        startup.hStdError = has_err ? std_err : std_out;
        inherit = TRUE;
        puts("lk {\"status\":\"connecting\",\"detail\":\"Starting PC link\"}");
        fflush(stdout);
    } else if (has_in || has_out || has_err) {
        if (has_in)
            SetHandleInformation(std_in, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        if (has_out)
            SetHandleInformation(std_out, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        if (has_err)
            SetHandleInformation(std_err, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = has_in ? std_in : NULL;
        startup.hStdOutput = has_out ? std_out : NULL;
        startup.hStdError = has_err ? std_err : NULL;
        inherit = TRUE;
    }
    // Wine starts its desktop process from the first program that needs one. From inside the job
    // below, that process would die with this game and take any other game on the desktop with it.
    GetDesktopWindow();
    PROCESS_INFORMATION child;
    WCHAR command[] = L"LegoStarwars.exe";
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION policy = {0};
    policy.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job ||
        !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &policy, sizeof(policy)) ||
        !CreateProcessW(L".\\LegoStarwars.exe", command, NULL, NULL, inherit, CREATE_SUSPENDED,
                        NULL, NULL, &startup, &child)) {
        fprintf(stderr, "PC startup failed (%lu)\n", GetLastError());
        fflush(stderr);
        if (job)
            CloseHandle(job);
        if (linked) {
            puts("lk {\"status\":\"ended\",\"detail\":\"PC startup failed\"}");
            fflush(stdout);
        }
        return 1;
    }

    DWORD result = 2;
    const char *failure = NULL;
    if (!AssignProcessToJobObject(job, child.hProcess)) {
        fprintf(stderr, "Podrace PC: AssignProcessToJobObject failed (%lu)\n", GetLastError());
        failure = "Could not put the PC game in a job";
    } else if (!load_hooks(child.hProcess)) {
        failure = "Could not load podrace-pc.dll. Check security software alerts and reinstall Podrace";
    } else if (ResumeThread(child.hThread) == (DWORD)-1) {
        fprintf(stderr, "Podrace PC: ResumeThread failed (%lu)\n", GetLastError());
        failure = "Could not resume the PC game";
    }
    if (failure) {
        // A missing game import can end the process before the hooks load.
        DWORD exit_code;
        if (GetExitCodeProcess(child.hProcess, &exit_code) && exit_code != STILL_ACTIVE)
            result = exit_code;
        else
            TerminateProcess(child.hProcess, result);
    } else {
        // A cutscene or XInput-only play can look idle to Windows. Keep the
        // request on the waiting thread so it expires even if the game crashes.
        if (linked && !SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED))
            fprintf(stderr, "Podrace PC: could not inhibit idle sleep (%lu)\n", GetLastError());
        WaitForSingleObject(child.hProcess, INFINITE);
        if (linked)
            SetThreadExecutionState(ES_CONTINUOUS);
        GetExitCodeProcess(child.hProcess, &result);
    }
    if (result == 0xc0000135u)
        failure = "Missing game DLL. Check Bink and 32-bit DirectX or Wine components";
    else if (result == 0xc000007bu)
        failure = "Invalid game DLL. Check that Bink and DirectX components are 32-bit";
    if (failure)
        fprintf(stderr, "Podrace PC: %s\n", failure);
    if ((result & 0xC0000000u) == 0xC0000000u)
        fprintf(stderr, "Podrace PC: game exited with exception 0x%08lX\n", result);
    else if (result)
        fprintf(stderr, "Podrace PC: game exited with code %lu\n", result);
    fflush(stderr);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    CloseHandle(job);
    if (linked) {
        if (result == 3 && !failure) {
            // The DLL already emitted its specific `ended` status line.
            result = 2;
        } else {
            printf("lk {\"status\":\"ended\",\"detail\":\"%s\"}\n",
                   failure ? failure : result ? "PC game failed. See pc-run.log" : "Game closed");
            fflush(stdout);
        }
    }
    return (int)result;
}
