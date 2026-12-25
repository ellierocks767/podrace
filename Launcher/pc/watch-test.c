// SPDX-License-Identifier: GPL-2.0-or-later
// Starts itself as a stand-in for the game, once per way to end or hang, and checks what the runner
// logs. No window. Needs Windows or Wine:
//   i686-w64-mingw32-clang -O2 -Wall -Wextra -Werror watch-test.c watch.c crash.c -o watch-test.exe
#include "crash.h"
#include "watch.h"
#include <stdio.h>
#include <string.h>

#define CHECK(ok) \
    do { \
        if (!(ok)) { \
            printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #ok); \
            exit(1); \
        } \
    } while (0)


static LONG WINAPI own_filter(EXCEPTION_POINTERS *info) {
    (void)info;
    TerminateProcess(GetCurrentProcess(), 77); // a game that ends itself its own way
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI fix(EXCEPTION_POINTERS *info) {
    if (info->ExceptionRecord->ExceptionCode != 0xc0001234)
        return EXCEPTION_CONTINUE_SEARCH;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static __attribute__((noinline)) void break_memory(volatile int *at) { *at = 1; }
static __attribute__((noinline)) int overflow(int n) {
    volatile char fill[4096];
    fill[n % 4096] = (char)n;
    return n < 0 ? 0 : overflow(n + 1) + fill[0];
}

static void frames(int count) {
    crash_state(WATCH_ROOM, TRUE);
    for (int i = 0; i < count; ++i) {
        crash_frame(TRUE);
        Sleep(10);
    }
}

static DWORD WINAPI worker(void *unused) {
    (void)unused;
    break_memory((int *)0x18);
    return 0;
}

static int game(const char *what) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    crash_install();
    // Set after, as the game's C runtime does.
    if (!strcmp(what, "filter"))
        SetUnhandledExceptionFilter(own_filter);
    if (!strcmp(what, "goes-on"))
        SetUnhandledExceptionFilter(fix);
    frames(5);
    if (!strcmp(what, "killed")) {
        crash_summary("oldest\n");
        crash_summary("newest\nsecond line\n");
    }
    if (!strcmp(what, "crash") || !strcmp(what, "filter")) {
        break_memory((int *)0x14);
    } else if (!strcmp(what, "thread")) {
        WaitForSingleObject(CreateThread(NULL, 0, worker, NULL, 0, NULL), INFINITE);
    } else if (!strcmp(what, "overflow")) {
        return overflow(0);
    } else if (!strcmp(what, "handled") || !strcmp(what, "swallowed")) {
        // As a driver or the C++ runtime does.
        PVOID handler = AddVectoredExceptionHandler(0, fix);
        RaiseException(0xc0001234, 0, 0, NULL);
        RemoveVectoredExceptionHandler(handler);
        Sleep(600); // so a poll sees it
        if (!strcmp(what, "swallowed"))
            TerminateProcess(GetCurrentProcess(), 0xc0001234);
        Sleep(5000);
        frames(5);
    } else if (!strcmp(what, "goes-on")) {
        RaiseException(0xc0001234, 0, 0, NULL);
        Sleep(200);
    } else if (!strcmp(what, "freeze")) {
        Sleep(1500);
        frames(10);
    } else if (!strcmp(what, "partner")) {
        crash_state(WATCH_PARTNER, TRUE);
        Sleep(1500);
        crash_state(WATCH_PARTNER, FALSE);
        frames(20);
    } else if (!strcmp(what, "no-picture")) {
        for (int i = 0; i < 100; ++i) {
            crash_frame(FALSE);
            Sleep(10);
        }
    } else if (!strcmp(what, "movie")) {
        for (int i = 0; i < 100; ++i) {
            crash_other_picture();
            Sleep(10);
        }
    } else if (!strcmp(what, "killed")) {
        TerminateProcess(GetCurrentProcess(), 1);
    }
    return 0;
}

static char text[65536];
static WCHAR log_name[MAX_PATH], dump_name[MAX_PATH];

static DWORD play(const char *what, DWORD freeze_ms) {
    WCHAR self[MAX_PATH], command[128];
    CHECK(GetModuleFileNameW(NULL, self, MAX_PATH));
    swprintf(command, 128, L"watch-test %hs", what);
    DeleteFileW(dump_name);
    HANDLE log = CreateFileW(log_name, GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, 0, NULL);
    CHECK(log != INVALID_HANDLE_VALUE);
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    // "killed" has no launcher left to read stderr, so it must reach the log file by itself.
    SetStdHandle(STD_ERROR_HANDLE, strcmp(what, "killed") ? log : NULL);
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION child;
    CHECK(CreateProcessW(self, command, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &startup, &child));
    watch_freeze_ms = freeze_ms;
    watch_open(child.hProcess, child.dwProcessId, child.dwThreadId);
    ResumeThread(child.hThread);
    DWORD code = watch_run();
    watch_close();
    SetStdHandle(STD_ERROR_HANDLE, err);
    SetFilePointer(log, 0, NULL, FILE_BEGIN);
    DWORD size = 0;
    CHECK(ReadFile(log, text, sizeof(text) - 1, &size, NULL));
    text[size] = 0;
    CloseHandle(log);
    printf("--- %s\n%s", what, text);
    fflush(stdout);
    return code;
}

static BOOL has(const char *part) { return strstr(text, part) != NULL; }

// 0 without a dump. One must never hold the path of the game's folder.
static DWORD dump_size(void) {
    static BYTE dump[8 * 1024 * 1024];
    WCHAR path[MAX_PATH];
    CHECK(GetModuleFileNameW(NULL, path, MAX_PATH));
    *wcsrchr(path, L'\\') = 0;
    const WCHAR *folder = wcschr(path, L'\\');
    HANDLE file = CreateFileW(dump_name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    DWORD size = 0, length = (DWORD)(wcslen(folder) * sizeof(WCHAR));
    CHECK(ReadFile(file, dump, sizeof(dump), &size, NULL) && size < sizeof(dump));
    CloseHandle(file);
    for (DWORD i = 0; length > 2 && i + length <= size; ++i)
        CHECK(memcmp(dump + i, folder, length));
    return size;
}

// Keep the output and dumps separate for each crash scenario.
static int check(const char *what) {
    WCHAR folder[MAX_PATH];
    CHECK(GetTempPathW(MAX_PATH, folder));
    swprintf(log_name, MAX_PATH, L"%lspodrace-watch-%lu.log", folder, GetCurrentProcessId());
    swprintf(dump_name, MAX_PATH, L"%lspodrace-watch-%lu.dmp", folder, GetCurrentProcessId());
    SetEnvironmentVariableW(L"PODRACE_PC_LOG", log_name);
    BOOL wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != NULL;
    if (!strcmp(what, "crash")) {
        CHECK(play(what, 5000) == 0xc0000005);
        CHECK(has("crash: access violation 0xc0000005 at watch-test.exe+0x") && has("writing 0x00000014"));
        CHECK(has("(main)") && has("crash: eax=") && has("crash: stack watch-test.exe+0x"));
        CHECK(wine || (has("crash: minidump written") && dump_size()));
        CHECK(has("game exited with exception 0xC0000005 (access violation) after ") && !has("last exception"));
    } else if (!strcmp(what, "thread")) {
        CHECK(play(what, 5000) == 0xc0000005 && has("writing 0x00000018") && has("(not main)"));
    } else if (!strcmp(what, "filter")) {
        CHECK(play(what, 5000) == 77 && has("crash: access violation") && has("game exited with code 77 after "));
    } else if (!strcmp(what, "overflow")) {
        CHECK(play(what, 5000) == 0xc00000fd && has("crash: stack overflow 0xc00000fd at watch-test.exe+0x"));
    } else if (!strcmp(what, "handled")) {
        CHECK(play(what, 20000) == 0 && !has("crash") && !has("exception") && !has("freeze"));
        CHECK(has("game exited with code 0 after ") && has("10 pictures shown"));
    } else if (!strcmp(what, "swallowed")) {
        CHECK(play(what, 5000) == 0xc0001234 && !has("crash:"));
        CHECK(has("the game may have handled it") && has("last exception: exception 0xc0001234 at "));
        CHECK(has("last exception: stack ") && has("watch-test.exe+0x"));
    } else if (!strcmp(what, "goes-on")) {
        CHECK(play(what, 500) == 0 && has("crash: the game handled it and went on"));
        CHECK(!has("last exception"));
    } else if (!strcmp(what, "freeze")) {
        CHECK(play(what, 500) == 0 && !has("crash:"));
        CHECK(has("freeze: no new picture for ") && has("main thread ") && has("freeze: stack ") && has("watch-test.exe+0x"));
        CHECK(wine || (has("freeze: minidump written") && dump_size()));
        CHECK(has("freeze: over after 1.") && has("game exited with code 0"));
        CHECK(strstr(strstr(text, "no new picture") + 1, "no new picture") == NULL);
    } else if (!strcmp(what, "partner")) {
        CHECK(play(what, 500) == 0 && has("waiting for the partner") && !dump_size());
    } else if (!strcmp(what, "no-picture")) {
        CHECK(play(what, 300) == 0 && has("the game still runs"));
    } else if (!strcmp(what, "movie")) {
        CHECK(play(what, 300) == 0 && !has("freeze"));
    } else {
        CHECK(play("killed", 5000) == 1 && has("game exited with code 1 after ") && !has("exception") &&
              has("PC: second line") && has("PC: newest") && !has("oldest"));
    }
    DeleteFileW(log_name);
    DeleteFileW(dump_name);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2)
        return game(argv[1]);
    if (argc == 3)
        return check(argv[2]);
    static const char *cases[] = {"crash",   "thread",  "filter",  "overflow",   "handled", "swallowed",
                                  "goes-on", "freeze",  "partner", "no-picture", "movie",   "killed"};
    char self[MAX_PATH], command[MAX_PATH + 32];
    CHECK(GetModuleFileNameA(NULL, self, MAX_PATH));
    for (unsigned i = 0; i < ARRAYSIZE(cases); ++i) {
        STARTUPINFOA startup = {.cb = sizeof(startup)};
        PROCESS_INFORMATION child;
        DWORD code = 1;
        snprintf(command, sizeof(command), "watch-test check %s", cases[i]);
        CHECK(CreateProcessA(self, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &child));
        WaitForSingleObject(child.hProcess, 60000);
        GetExitCodeProcess(child.hProcess, &code);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        CHECK(code == 0);
    }
    puts("watch-test: all passed");
    return 0;
}
