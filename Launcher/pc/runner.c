// SPDX-License-Identifier: GPL-2.0-or-later
// The launcher validates the JP install and sets the game's working directory.
// Keep this helper 32-bit so the Wine and Windows loaders use the game's ABI.
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include "game-start.h"
#include "stock.h"
#include "watch.h"

int watch_pads(void);

// Kept distinct from ordinary game exits and fast reset in pc.rs.
enum { WINE_CRASH = 125, WINE_START_FAILED = 126 };

// The path of a file beside this helper.
static BOOL beside(WCHAR *path, DWORD size, const WCHAR *file) {
    DWORD n = GetModuleFileNameW(NULL, path, size);
    WCHAR *name = n && n < size ? wcsrchr(path, L'\\') : NULL;
    return name && !wcscpy_s(name + 1, size - (size_t)(name + 1 - path), file);
}

// Runs in a process of its own: DXVK ends the process, not the call, when there is no Vulkan
// driver, and a broken driver can crash or hang.
static int dxvk_probe(void) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    WCHAR path[4096];
    HMODULE dxvk = beside(path, ARRAYSIZE(path), L"podrace-dxvk.dll") ? LoadLibraryW(path) : NULL;
    IDirect3D9 *(WINAPI *create)(UINT) = dxvk ? (void *)GetProcAddress(dxvk, "Direct3DCreate9") : NULL;
    IDirect3D9 *api = create ? create(D3D_SDK_VERSION) : NULL;
    if (!api || !api->lpVtbl->GetAdapterCount(api))
        return 10;
    HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    D3DPRESENT_PARAMETERS display = {.BackBufferWidth = 64,
                                     .BackBufferHeight = 64,
                                     .BackBufferCount = 1,
                                     .SwapEffect = D3DSWAPEFFECT_DISCARD,
                                     .hDeviceWindow = window,
                                     .Windowed = TRUE,
                                     .EnableAutoDepthStencil = TRUE,
                                     .AutoDepthStencilFormat = D3DFMT_D24S8};
    IDirect3DDevice9 *device = NULL;
    HRESULT result = api->lpVtbl->CreateDevice(api, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                               D3DCREATE_HARDWARE_VERTEXPROCESSING, &display, &device);
    // Skip DXVK's own teardown, which nothing here needs.
    TerminateProcess(GetCurrentProcess(), FAILED(result) || !device ? 11 : 0);
    return 11;
}

// Leaves the game on system Direct3D (PODRACE_PC_DXVK=0) unless DXVK works on this PC.
static void check_dxvk(void) {
    WCHAR path[4096];
    if (!dxvk_wanted() ||
        !beside(path, ARRAYSIZE(path), L"podrace-dxvk.dll") ||
        GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        return;
    // By default DXVK writes its log into the game folder.
    if (!GetEnvironmentVariableA("DXVK_LOG_PATH", NULL, 0))
        SetEnvironmentVariableA("DXVK_LOG_PATH", "none");
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION probe;
    WCHAR command[] = L"podrace-pc.exe --dxvk-probe";
    DWORD code = 12, begin = GetTickCount();
    DWORD size = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (size && size < ARRAYSIZE(path) &&
        CreateProcessW(path, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &probe)) {
        if (WaitForSingleObject(probe.hProcess, 10000) == WAIT_OBJECT_0)
            GetExitCodeProcess(probe.hProcess, &code);
        else
            TerminateProcess(probe.hProcess, code = 13);
        CloseHandle(probe.hThread);
        CloseHandle(probe.hProcess);
    }
    fprintf(stderr, "Podrace PC: DXVK check %s (0x%lx, %lu ms)\n", code ? "failed, using system Direct3D" : "passed",
            code, GetTickCount() - begin);
    fflush(stderr);
    if (code)
        SetEnvironmentVariableA("PODRACE_PC_DXVK", "0");
}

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
    // If an import was missing, the loader thread may have exited with the process's
    // exception code instead of a module handle. Catch that before resuming the game.
    MEMORY_BASIC_INFORMATION region;
    if (!module || !VirtualQueryEx(game, (void *)module, &region, sizeof(region)) ||
        region.Type != MEM_IMAGE || region.AllocationBase != (void *)module) {
        fprintf(stderr, "Podrace PC: LoadLibraryW failed for podrace-pc.dll (0x%08lx)\n", module);
        fflush(stderr);
        return FALSE;
    }
    return TRUE;
}

int wmain(int argc, WCHAR **argv) {
    if (argc == 2 && !wcscmp(argv[1], L"--dxvk-probe"))
        return dxvk_probe();
    if (argc == 2 && !wcscmp(argv[1], L"--pads"))
        return watch_pads();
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
            return on_wine() ? WINE_START_FAILED : 1;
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
    if (!stock_timing())
        check_dxvk();

    BOOL replaying = !linked && GetEnvironmentVariableW(L"PODRACE_PC_REPLAY", NULL, 0) > 1;
    DWORD result = 2;
    const char *failure = NULL;

    GameImage image = {0};
    if (!prepare_image(&image)) {
        watch_log("LegoStarwars.exe does not match Japanese 1.0");
        if (linked)
            puts("lk {\"status\":\"ended\",\"detail\":\"Expected the Japanese 1.0 executable\"}");
        return on_wine() ? WINE_START_FAILED : 1;
    }
    for (;;) {
        // Pass the reason for using the original to the game's address-space diagnostic.
        char note[128];
        snprintf(note, sizeof(note), "original, %s (error %lu)", image.fallback ? image.fallback : "", image.error);
        SetEnvironmentVariableA("PODRACE_PC_IMAGE_NOTE", image.file ? NULL : note);
        PROCESS_INFORMATION child;
        WCHAR command[] = L"LegoStarwars.exe";
        HANDLE job = CreateJobObjectW(NULL, NULL);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION policy = {0};
        policy.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        BOOL started = job &&
                       SetInformationJobObject(job, JobObjectExtendedLimitInformation, &policy, sizeof(policy));
        if (started) {
            game_dlls(TRUE);
            started = CreateProcessW(image.file ? image.path : L".\\LegoStarwars.exe", command, NULL, NULL,
                                     inherit, CREATE_SUSPENDED, NULL, NULL, &startup, &child);
        }
        DWORD error = GetLastError();
        game_dlls(FALSE);
        if (!started) {
            if (job)
                CloseHandle(job);
            if (image.file) {
                CloseHandle(image.file);
                image.file = NULL;
                image.fallback = "cached launch failed";
                image.error = error;
                continue;
            }
            fprintf(stderr, "PC startup failed (%lu)\n", error);
            if (error == ERROR_ELEVATION_REQUIRED)
                fputs("LegoStarwars.exe is set to run as administrator. Turn that off in its Properties > "
                      "Compatibility.\n", stderr);
            fflush(stderr);
            if (linked) {
                puts("lk {\"status\":\"ended\",\"detail\":\"PC startup failed\"}");
                fflush(stdout);
            }
            return on_wine() ? WINE_START_FAILED : 1;
        }

        result = 2;
        failure = NULL;
        watch_open(child.hProcess, child.dwProcessId, child.dwThreadId);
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
            watch_log("game exited with code %lu (0x%08lX) before it started", result, result);
        } else {
            // A cutscene or XInput-only play can look idle to Windows. Keep the
            // request on the waiting thread so it expires even if the game crashes.
            BOOL keep_awake = !stock_timing();
            if (keep_awake) {
                keep_awake = SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) != 0;
                watch_log("scheduling: display and system idle inhibition %s", keep_awake ? "active" : "refused");
            }
            result = watch_run();
            if (keep_awake)
                SetThreadExecutionState(ES_CONTINUOUS);
        }
        watch_close();
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        CloseHandle(job);

        // A policy or missing import can also stop the cached executable during loader
        // initialization. Retry only before the game's main thread has ever run.
        if (failure && image.file) {
            CloseHandle(image.file);
            image.file = NULL;
            image.fallback = "cached startup failed";
            image.error = result;
            continue;
        }
        // Seamless backward cross-room seek: replay.c exits with 0x50000000 | (speed<<25) | (paused<<24) | target.
        if (replaying && !failure && (result & 0xf0000000u) == 0x50000000u) {
            DWORD target = result & 0x00ffffffu;
            DWORD was_paused = (result >> 24) & 1u;
            DWORD spd = (result >> 25) & 7u;
            char buf[32];
            snprintf(buf, sizeof(buf), "%lu", target ? target : 1ul);
            SetEnvironmentVariableA("PODRACE_PC_REPLAY_FROM", buf);
            SetEnvironmentVariableA("PODRACE_PC_REPLAY_PAUSED", was_paused ? "1" : "0");
            snprintf(buf, sizeof(buf), "%lu", spd);
            SetEnvironmentVariableA("PODRACE_PC_REPLAY_SPEED", buf);
            SetEnvironmentVariableA("PODRACE_PC_REPLAY_SEEKED", "1");
            continue;
        }
        break;
    }
    if (image.file)
        CloseHandle(image.file);
    if (result == 0xc0000135u)
        failure = "Missing game DLL. Check Bink and 32-bit DirectX or Wine components";
    else if (result == 0xc000007bu)
        failure = "Invalid game DLL. Check that Bink and DirectX components are 32-bit";
    if (failure)
        watch_log("%s", failure);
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
    // Unix keeps only the low byte. Never turn an exception into success
    // or the solo fast-reset request (4). watch_run logged the full code.
    if (on_wine()) {
        if (failure)
            return WINE_START_FAILED;
        if ((result >> 30) == 3)
            return WINE_CRASH;
    }
    return (int)result;
}
