// SPDX-License-Identifier: GPL-2.0-or-later
// The runner's side of crash and freeze reports. See crash.h.
#include "watch.h"
#include "crash.h"
#include "stock.h"
#include <dbghelp.h>
#include <stdio.h>
#include <wchar.h>

#define DUMP_LIMIT (8 * 1024 * 1024) // what the launcher's Export logs keeps of one file
#define RECENT_MS 5000               // an exception this close to the end may have caused it

DWORD watch_freeze_ms = 5000;

static HANDLE game, memory, crashed, reported;
static DWORD first_thread;
static Watch *watch;
static WCHAR log_path[4096];
static HANDLE log_file = INVALID_HANDLE_VALUE;

// To the launcher, or straight to its log once Podrace has closed and the pipe with it.
void watch_log(const char *format, ...) {
    char line[2112] = "Podrace PC: ";
    size_t start = strlen(line);
    va_list args;
    va_start(args, format);
    int length = vsnprintf(line + start, sizeof(line) - start - 1, format, args);
    va_end(args);
    if (length < 0)
        return;
    length = (int)min(start + (size_t)length, sizeof(line) - 2);
    line[length++] = '\n';
    DWORD written;
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if ((!err || err == INVALID_HANDLE_VALUE || !WriteFile(err, line, length, &written, NULL)) &&
        log_file != INVALID_HANDLE_VALUE)
        WriteFile(log_file, line, length, &written, NULL);
}

// Executable parts of the game's modules. Kept so an exception still has names after the game ended.
static struct {
    DWORD start, end, base;
    char name[40];
} code[1024];
static unsigned code_count;

typedef struct {
    USHORT length, size;
    WCHAR *text;
    WCHAR buffer[1024];
} SectionName;

// Only the file's name: a path can hold the player's.
static void module_name(void *base, char *name, size_t size) {
    typedef LONG(NTAPI * Query)(HANDLE, const void *, int, void *, SIZE_T, SIZE_T *);
    Query query = (Query)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryVirtualMemory");
    static SectionName section;
    const WCHAR *file = L"unknown";
    if (query && query(game, base, 2 /* MemorySectionName */, &section, sizeof(section) - 2, NULL) >= 0 &&
        section.text) {
        section.text[section.length / 2] = 0;
        file = wcsrchr(section.text, L'\\');
        file = file ? file + 1 : section.text;
    }
    size_t i = 0;
    for (; file[i] && i + 1 < size; ++i)
        name[i] = file[i] > 0x20 && file[i] < 0x7f ? (char)file[i] : '?';
    name[i] = 0;
}

static void find_modules(void) {
    MEMORY_BASIC_INFORMATION region;
    unsigned count = 0;
    void *named = NULL;
    char name[sizeof(code[0].name)];
    for (DWORD at = 0; VirtualQueryEx(game, (void *)at, &region, sizeof(region)) && count < ARRAYSIZE(code);) {
        DWORD start = (DWORD)region.BaseAddress, end = start + region.RegionSize;
        if (region.State == MEM_COMMIT && region.Type == MEM_IMAGE && region.Protect & 0xf0) {
            if (region.AllocationBase != named)
                module_name(named = region.AllocationBase, name, sizeof(name));
            code[count].start = start;
            code[count].end = end;
            code[count].base = (DWORD)region.AllocationBase;
            memcpy(code[count++].name, name, sizeof(name));
        }
        if (end <= at)
            break;
        at = end;
    }
    if (count)
        code_count = count;
}

static int find_code(DWORD address) {
    for (unsigned i = 0; i < code_count; ++i)
        if (address >= code[i].start && address < code[i].end)
            return (int)i;
    return -1;
}

static const char *place(DWORD address, char *out, size_t size) {
    int i = find_code(address);
    if (i < 0)
        snprintf(out, size, "0x%08lx", address);
    else
        snprintf(out, size, "%s+0x%lx", code[i].name, address - code[i].base);
    return out;
}

// Whether a call ends at `address`. TRUE if its code can't be read, once the game has ended.
static BOOL after_call(DWORD address) {
    BYTE b[7];
    if (!ReadProcessMemory(game, (void *)(address - 7), b, 7, NULL))
        return TRUE;
    if (b[2] == 0xe8)
        return TRUE;
    // call r/m32: ff /2, then an optional SIB byte and displacement.
    static const BYTE sizes[] = {2, 3, 4, 6, 7};
    for (unsigned i = 0; i < ARRAYSIZE(sizes); ++i) {
        const BYTE *op = b + 7 - sizes[i];
        if (op[0] != 0xff || (op[1] & 0x38) != 0x10)
            continue;
        BYTE mode = op[1] >> 6, rm = op[1] & 7;
        BOOL sib = mode != 3 && rm == 4;
        DWORD size = 2 + sib + (mode == 1 ? 1 : mode == 2 || (!mode && rm == 5) ? 4 : 0);
        if (!mode && sib && (op[2] & 7) == 5)
            size += 4;
        if (size == sizes[i])
            return TRUE;
    }
    return FALSE;
}

static void log_fault(const char *kind, const Fault *f) {
    watch_log("%s: eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx esp=%08lx "
              "eip=%08lx eflags=%08lx", kind, f->eax, f->ebx, f->ecx, f->edx, f->esi, f->edi, f->ebp, f->esp,
              f->eip, f->eflags);
    char line[700];
    size_t length = 0;
    unsigned found = 0;
    // Every value on the stack that follows a call: newest first, with some left over from old calls.
    for (DWORD i = 0; i + 4 <= min(f->stack_bytes, (DWORD)WATCH_STACK_BYTES) && found < 40; i += 4) {
        DWORD value;
        char at[64];
        memcpy(&value, f->stack + i, 4);
        if (find_code(value) < 0 || !after_call(value))
            continue;
        length += snprintf(line + length, sizeof(line) - length, " %s", place(value, at, sizeof(at)));
        if (++found % 8 == 0) {
            watch_log("%s: stack%s", kind, line);
            length = 0;
        }
    }
    if (length)
        watch_log("%s: stack%s", kind, line);
    else if (!found)
        watch_log("%s: stack unreadable", kind);
}

static const char *exception_name(DWORD number) {
    switch (number) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_IN_PAGE_ERROR: return "page read error";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "division by zero";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    case 0xc0000374: return "heap corruption";
    case 0xc0000409: return "stack corruption or abort";
    case 0xe06d7363: return "C++ exception";
    default: return "exception";
    }
}

static BOOL is_main(DWORD thread) {
    return thread == (watch->main_thread ? (DWORD)watch->main_thread : first_thread);
}

static void log_exception(const char *kind, const Fault *f) {
    char at[64], access[40] = "";
    if (f->code == EXCEPTION_ACCESS_VIOLATION || f->code == EXCEPTION_IN_PAGE_ERROR)
        snprintf(access, sizeof(access), " %s 0x%08lx",
                 f->access == 1 ? "writing" : f->access == 8 ? "running" : "reading", f->access_address);
    watch_log("%s: %s 0x%08lx at %s%s, thread %lu (%s)", kind, exception_name(f->code), f->code,
              place(f->address, at, sizeof(at)), access, f->thread, is_main(f->thread) ? "main" : "not main");
    log_fault(kind, f);
}

// Windows' own memory filter leaves old text on the stacks, which can hold paths and so the player's
// name. Keeps only what a stack trace needs: return addresses and pointers into the same stack.
static void scrub_memory(BYTE *dump, DWORD size, const MINIDUMP_MEMORY_DESCRIPTOR *m) {
    DWORD start = (DWORD)m->StartOfMemoryRange, bytes = m->Memory.DataSize;
    if (m->Memory.Rva > size || bytes > size - m->Memory.Rva || find_code(start) >= 0)
        return;
    BYTE *data = dump + m->Memory.Rva;
    DWORD i = min(-start & 3, bytes);
    memset(data, 0, i);
    for (; i + 4 <= bytes; i += 4) {
        DWORD value;
        memcpy(&value, data + i, 4);
        if (value - start >= bytes && (find_code(value) < 0 || !after_call(value)))
            memset(data + i, 0, 4);
    }
    memset(data + i, 0, bytes - i);
}

static BOOL scrub_dump(HANDLE file, DWORD size) {
    HANDLE mapping = CreateFileMappingW(file, NULL, PAGE_READWRITE, 0, 0, NULL);
    BYTE *dump = mapping ? MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0) : NULL;
    if (mapping)
        CloseHandle(mapping);
    if (!dump)
        return FALSE;
    void *stream;
    ULONG length;
    typedef BOOL(WINAPI * Read)(void *, ULONG, MINIDUMP_DIRECTORY **, void **, ULONG *);
    Read read = (Read)(void *)GetProcAddress(GetModuleHandleW(L"dbghelp.dll"), "MiniDumpReadDumpStream");
    BOOL ok = read != NULL;
    if (ok && read(dump, MemoryListStream, NULL, &stream, &length)) {
        MINIDUMP_MEMORY_LIST *list = stream;
        for (ULONG i = 0; i < list->NumberOfMemoryRanges; ++i)
            scrub_memory(dump, size, &list->MemoryRanges[i]);
    }
    if (ok && read(dump, ThreadListStream, NULL, &stream, &length)) {
        MINIDUMP_THREAD_LIST *list = stream;
        for (ULONG i = 0; i < list->NumberOfThreads; ++i)
            scrub_memory(dump, size, &list->Threads[i].Stack);
    }
    // Later versions append the time zone and the exact Windows build.
    DWORD zone = sizeof(MINIDUMP_MISC_INFO_2);
    if (ok && read(dump, MiscInfoStream, NULL, &stream, &length) && length > zone)
        memset((BYTE *)stream + zone, 0, length - zone);
    UnmapViewOfFile(dump);
    return ok;
}

// Beside the log, so Export logs takes it along. Wine's are unreliable.
static void write_dump(const char *kind, BOOL crash) {
    if (on_wine())
        return;
    WCHAR path[ARRAYSIZE(log_path)];
    size_t length = wcslen(log_path);
    if (length < 4 || _wcsicmp(log_path + length - 4, L".log"))
        return;
    wcscpy(path, log_path);
    wcscpy(path + length - 4, L".dmp");
    HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    typedef BOOL(WINAPI * Write)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, MINIDUMP_EXCEPTION_INFORMATION *, void *,
                                 void *);
    Write write = dbghelp ? (Write)(void *)GetProcAddress(dbghelp, "MiniDumpWriteDump") : NULL;
    if (!write)
        return;
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    MINIDUMP_EXCEPTION_INFORMATION exception = {watch->crash.thread, (void *)(ULONG_PTR)watch->pointers, TRUE};
    BOOL ok = write(game, GetProcessId(game), file,
                    MiniDumpWithUnloadedModules | MiniDumpFilterMemory | MiniDumpFilterModulePaths,
                    crash ? &exception : NULL, NULL, NULL);
    DWORD error = GetLastError(), size = GetFileSize(file, NULL);
    ok = ok && size && size <= DUMP_LIMIT && scrub_dump(file, size);
    CloseHandle(file);
    if (ok) {
        watch_log("%s: minidump written, %lu KB", kind, (size + 1023) / 1024);
        return;
    }
    DeleteFileW(path);
    watch_log("%s: no minidump (error 0x%lx, %lu KB)", kind, error, size / 1024);
}

// Copies the main thread's registers and stack. Only system calls while it's stopped.
static BOOL sample_main(HANDLE thread, Fault *f) {
    CONTEXT c = {.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER};
    MEMORY_BASIC_INFORMATION region;
    memset(f, 0, sizeof(*f));
    if (SuspendThread(thread) == (DWORD)-1)
        return FALSE;
    BOOL ok = GetThreadContext(thread, &c);
    if (ok && VirtualQueryEx(game, (void *)c.Esp, &region, sizeof(region)) && region.State == MEM_COMMIT) {
        DWORD left = (DWORD)region.BaseAddress + region.RegionSize - c.Esp;
        f->stack_bytes = min(left, (DWORD)WATCH_STACK_BYTES);
        if (!ReadProcessMemory(game, (void *)c.Esp, f->stack, f->stack_bytes, NULL))
            f->stack_bytes = 0;
    }
    ResumeThread(thread);
    f->eax = c.Eax;
    f->ebx = c.Ebx;
    f->ecx = c.Ecx;
    f->edx = c.Edx;
    f->esi = c.Esi;
    f->edi = c.Edi;
    f->ebp = c.Ebp;
    f->esp = c.Esp;
    f->eip = c.Eip;
    f->eflags = c.EFlags;
    return ok;
}

static double cpu_seconds(HANDLE thread) {
    FILETIME created, exited, kernel, user;
    if (!thread || !GetThreadTimes(thread, &created, &exited, &kernel, &user))
        return 0;
    return (kernel.dwLowDateTime + user.dwLowDateTime) / 1e7 +
           (kernel.dwHighDateTime + user.dwHighDateTime) * (4294967296.0 / 1e7);
}

static struct {
    LONG pictures, skipped;
    ULONGLONG since; // the last new picture
    double cpu;
    BOOL logged;
    unsigned dumps;
    DWORD thread_id;
    HANDLE thread;
} frozen;

static void log_freeze(double seconds) {
    static Fault now;
    LONG flags = watch->flags, skipped = watch->skipped - frozen.skipped;
    DWORD front = 0;
    char at[64], busy[48] = "", looping[80] = "";
    GetWindowThreadProcessId(GetForegroundWindow(), &front);
    BOOL focus = front == GetProcessId(game);
    const char *why = !frozen.pictures          ? "before the first picture"
                      : flags & WATCH_PARTNER   ? "waiting for the partner"
                      : flags & WATCH_RESET     ? "the display is being reset"
                      : flags & WATCH_LOAD      ? "loading"
                      : !focus                  ? "another window is in front"
                      : !(flags & WATCH_ROOM)   ? "last seen in a menu, movie, load or fade"
                                                : NULL;
    BOOL ok = frozen.thread && sample_main(frozen.thread, &now);
    if (frozen.thread)
        snprintf(busy, sizeof(busy), ", using %.0f%% of a core",
                 100 * (cpu_seconds(frozen.thread) - frozen.cpu) / seconds);
    if (skipped)
        snprintf(looping, sizeof(looping), "; the game still runs, %ld frames without a picture", skipped);
    find_modules();
    watch_log("freeze: no new picture for %.1f s (%s%s), main thread %lu at %s%s, %ld shown, focus %s", seconds,
              why ? why : "no known reason", looping, frozen.thread_id, ok ? place(now.eip, at, sizeof(at)) : "?", busy,
              watch->shown, focus ? "yes" : "no");
    if (ok)
        log_fault("freeze", &now);
    if (watch->exceptions) {
        static Fault last;
        last = watch->last;
        watch_log("freeze: %ld exceptions handled earlier, the last %.1f s ago: 0x%08lx at %s", watch->exceptions,
                  (GetTickCount() - last.tick) / 1000.0, last.code, place(last.address, at, sizeof(at)));
    }
    // A start, a load, a wait or a game left in the background explains itself. The last dump stays.
    BOOL expected = !frozen.pictures || flags & (WATCH_PARTNER | WATCH_LOAD) ||
                    (!focus && (skipped || flags & WATCH_RESET));
    if (!expected && frozen.dumps < 3) {
        ++frozen.dumps;
        write_dump("freeze", FALSE);
    }
}

static void check_freeze(ULONGLONG now) {
    LONG pictures = watch->shown + watch->others;
    DWORD id = watch->main_thread ? (DWORD)watch->main_thread : first_thread;
    if (id != frozen.thread_id) {
        if (frozen.thread)
            CloseHandle(frozen.thread);
        frozen.thread_id = id;
        frozen.thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
        frozen.cpu = cpu_seconds(frozen.thread);
    }
    if (pictures != frozen.pictures) {
        if (frozen.logged)
            watch_log("freeze: over after %.1f s", (now - frozen.since) / 1000.0);
        frozen.pictures = pictures;
        frozen.skipped = watch->skipped;
        frozen.since = now;
        frozen.cpu = cpu_seconds(frozen.thread);
        frozen.logged = FALSE;
    } else if (!frozen.logged && now - frozen.since >= watch_freeze_ms) {
        frozen.logged = TRUE;
        log_freeze((now - frozen.since) / 1000.0);
    }
}

static HANDLE make_event(DWORD process_id, const WCHAR *what) {
    WCHAR name[64];
    watch_name(name, process_id, what);
    return CreateEventW(NULL, FALSE, FALSE, name);
}

void watch_open(HANDLE process, DWORD process_id, DWORD thread_id) {
    game = process;
    first_thread = thread_id;
    DWORD length = GetEnvironmentVariableW(L"PODRACE_PC_LOG", log_path, ARRAYSIZE(log_path));
    if (length >= ARRAYSIZE(log_path))
        log_path[0] = 0;
    // Opened now, so it stays this run's log when the launcher renames it for the next.
    if (log_path[0])
        log_file = CreateFileW(log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, 0, NULL);
    WCHAR name[64];
    watch_name(name, process_id, L"watch");
    memory = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(Watch), name);
    crashed = make_event(process_id, L"crashed");
    reported = make_event(process_id, L"reported");
    if (memory && crashed && reported)
        watch = MapViewOfFile(memory, FILE_MAP_WRITE, 0, 0, sizeof(Watch));
    if (!watch)
        watch_log("freeze and crash reports unavailable (%lu)", GetLastError());
}

DWORD watch_run(void) {
    ULONGLONG begin = GetTickCount64(), last = begin, modules = begin;
    DWORD poll = max(watch_freeze_ms / 10, 10ul), result = 2;
    LONG resumed = 0, seen = 0;
    DWORD main = 0;
    BOOL reported_crash = FALSE;
    HANDLE waits[] = {game, crashed};
    frozen.since = begin;
    while (watch) {
        DWORD woke = WaitForMultipleObjects(2, waits, FALSE, poll);
        if (woke != WAIT_OBJECT_0 + 1 && woke != WAIT_TIMEOUT)
            break;
        ULONGLONG now = GetTickCount64();
        if (woke == WAIT_OBJECT_0 + 1) {
            find_modules();
            log_exception("crash", &watch->crash);
            write_dump("crash", TRUE);
            reported_crash = TRUE;
            SetEvent(reported);
            continue;
        }
        // This process stood still too, as when the PC sleeps.
        if (now - last > poll + 2000)
            frozen.since += now - last;
        last = now;
        if (watch->resumed != resumed) {
            resumed = watch->resumed;
            reported_crash = FALSE;
            InterlockedExchange(&watch->unhandled, 0);
            watch_log("crash: the game handled it and went on");
        }
        // Drivers load in the first seconds. Later changes are rare.
        if (watch->exceptions != seen || (DWORD)watch->main_thread != main ||
            now - modules > (now - begin < 20000 ? 2000u : 30000u)) {
            seen = watch->exceptions;
            main = watch->main_thread;
            modules = now;
            find_modules();
        }
        // The game's own handler may show a message while it's crashing.
        if (!reported_crash)
            check_freeze(now);
    }
    WaitForSingleObject(game, INFINITE);
    double seconds = (GetTickCount64() - begin) / 1000.0;
    GetExitCodeProcess(game, &result);
    if (watch && !reported_crash) {
        DWORD age = GetTickCount() - watch->last.tick;
        if (watch->unhandled) {
            log_exception("crash", &watch->crash);
        } else if (watch->exceptions && (age < RECENT_MS || (result >> 30) == 3) &&
                   (watch->last.code != watch->crash.code || watch->last.address != watch->crash.address)) {
            watch_log("last exception, %.1f s before the end (the game may have handled it):", age / 1000.0);
            log_exception("last exception", &watch->last);
        }
        if (frozen.logged)
            watch_log("freeze: the game ended without a new picture for %.1f s",
                      (GetTickCount64() - frozen.since) / 1000.0);
    }
    if (watch && watch->summary) {
        char *text = watch->summaries[watch->summary == 1 ? 0 : 1];
        text[sizeof(watch->summaries[0]) - 1] = 0;
        for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n"))
            watch_log("%s", line);
    }
    char pictures[48] = "";
    if (watch)
        snprintf(pictures, sizeof(pictures), ", %ld pictures shown", watch->shown);
    if ((result >> 30) == 3)
        watch_log("game exited with exception 0x%08lX (%s) after %.1f s%s", result, exception_name(result), seconds,
                  pictures);
    else
        watch_log("game exited with code %lu after %.1f s%s", result, seconds, pictures);
    return result;
}

// A loader fallback or backward seek starts a fresh child in this runner.
void watch_close(void) {
    if (watch)
        UnmapViewOfFile(watch);
    watch = NULL;
    if (memory)
        CloseHandle(memory);
    if (crashed)
        CloseHandle(crashed);
    if (reported)
        CloseHandle(reported);
    if (log_file != INVALID_HANDLE_VALUE)
        CloseHandle(log_file);
    log_file = INVALID_HANDLE_VALUE;
    if (frozen.thread)
        CloseHandle(frozen.thread);
    memset(&frozen, 0, sizeof(frozen));
    code_count = 0;
}
