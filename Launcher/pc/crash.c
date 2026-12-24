// SPDX-License-Identifier: GPL-2.0-or-later
// The game's side of crash and freeze reports. See crash.h.
#include "crash.h"
#include "stock.h"

// How long a crashing game waits for the runner to write its report.
#define REPORT_WAIT_MS 15000

static Watch *watch;
static BOOL wine;
static HANDLE crashed, reported;
static LPTOP_LEVEL_EXCEPTION_FILTER volatile game_filter;

// Runs inside a crash: only system calls, no heap, no locks and little stack.
static void capture(Fault *fault, const EXCEPTION_POINTERS *info) {
    const EXCEPTION_RECORD *record = info->ExceptionRecord;
    const CONTEXT *c = info->ContextRecord;
    fault->tick = GetTickCount();
    fault->thread = GetCurrentThreadId();
    fault->code = record->ExceptionCode;
    fault->flags = record->ExceptionFlags;
    fault->address = (DWORD)(ULONG_PTR)record->ExceptionAddress;
    BOOL access = (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
                   record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
                  record->NumberParameters >= 2;
    fault->access = access ? (DWORD)record->ExceptionInformation[0] : 0;
    fault->access_address = access ? (DWORD)record->ExceptionInformation[1] : 0;
    fault->eax = c->Eax;
    fault->ebx = c->Ebx;
    fault->ecx = c->Ecx;
    fault->edx = c->Edx;
    fault->esi = c->Esi;
    fault->edi = c->Edi;
    fault->ebp = c->Ebp;
    fault->esp = c->Esp;
    fault->eip = c->Eip;
    fault->eflags = c->EFlags;
    // Up to the stack's end. Unlike a plain copy, this can't fault on a bad esp.
    DWORD size = WATCH_STACK_BYTES;
    MEMORY_BASIC_INFORMATION region;
    if (!VirtualQuery((void *)c->Esp, &region, sizeof(region)) || region.State != MEM_COMMIT)
        size = 0;
    else if ((DWORD)region.BaseAddress + region.RegionSize - c->Esp < size)
        size = (DWORD)region.BaseAddress + region.RegionSize - c->Esp;
    fault->stack_bytes = 0;
    if (size && ReadProcessMemory(GetCurrentProcess(), (void *)c->Esp, fault->stack, size, NULL))
        fault->stack_bytes = size;
}

// Direct3D, drivers and the C++ runtime raise exceptions they handle themselves, so this only keeps
// the last one. The runner logs it if the game then ends or freezes.
static LONG CALLBACK first_chance(EXCEPTION_POINTERS *info) {
    static volatile LONG busy;
    if ((info->ExceptionRecord->ExceptionCode & 0xc0000000u) != 0xc0000000u)
        return EXCEPTION_CONTINUE_SEARCH;
    DWORD error = GetLastError();
    if (!InterlockedExchange(&busy, 1)) {
        capture(&watch->last, info);
        InterlockedExchange(&busy, 0);
    }
    InterlockedIncrement(&watch->exceptions);
    SetLastError(error);
    return EXCEPTION_CONTINUE_SEARCH;
}

// Nothing handled this one. The game's own filter still decides what happens.
static LONG WINAPI unhandled(EXCEPTION_POINTERS *info) {
    static volatile LONG reporting;
    LONG self = (LONG)GetCurrentThreadId();
    LONG owner = InterlockedCompareExchange(&reporting, self, 0);
    // A library that put its filter on top of this one can call back into it.
    if (owner == self)
        return EXCEPTION_CONTINUE_SEARCH;
    if (!owner) {
        capture(&watch->crash, info);
        watch->pointers = (DWORD)(ULONG_PTR)info;
        InterlockedExchange(&watch->unhandled, 1);
        ResetEvent(reported);
        SetEvent(crashed);
        WaitForSingleObject(reported, REPORT_WAIT_MS);
    }
    LPTOP_LEVEL_EXCEPTION_FILTER next = game_filter;
    LONG result = next ? next(info) : EXCEPTION_CONTINUE_SEARCH;
    if (!owner) {
        if (result == EXCEPTION_CONTINUE_EXECUTION)
            InterlockedIncrement(&watch->resumed);
        InterlockedExchange(&reporting, 0);
    }
    // Wine otherwise starts its debugger and holds the game (and its
    // saves) open behind a dialog. A filter that recovered still wins.
    if (wine && result == EXCEPTION_CONTINUE_SEARCH)
        return EXCEPTION_EXECUTE_HANDLER;
    return result;
}

// Keeps `unhandled` first. The game's filter runs after it and reads back as if it were alone.
static LPTOP_LEVEL_EXCEPTION_FILTER WINAPI set_filter(LPTOP_LEVEL_EXCEPTION_FILTER filter) {
    return (LPTOP_LEVEL_EXCEPTION_FILTER)InterlockedExchangePointer((void *volatile *)&game_filter,
                                                                    (void *)filter);
}

void crash_install(void) {
    WCHAR name[64];
    watch_name(name, GetCurrentProcessId(), L"watch");
    HANDLE memory = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
    if (!memory)
        return;
    Watch *view = MapViewOfFile(memory, FILE_MAP_WRITE, 0, 0, sizeof(Watch));
    CloseHandle(memory);
    watch_name(name, GetCurrentProcessId(), L"crashed");
    crashed = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    watch_name(name, GetCurrentProcessId(), L"reported");
    reported = OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, name);
    if (!view || !crashed || !reported)
        return;
    wine = on_wine();
    watch = view;
    AddVectoredExceptionHandler(0, first_chance);
    game_filter = SetUnhandledExceptionFilter(unhandled);
    replace_import("kernel32.dll", "SetUnhandledExceptionFilter", (void *)set_filter);
}

void crash_frame(BOOL shown) {
    if (!watch)
        return;
    if (!watch->main_thread) {
        // Room to report a stack overflow. It only sets aside more of the stack's end.
        ULONG reserve = 0x8000;
        SetThreadStackGuarantee(&reserve);
        InterlockedExchange(&watch->main_thread, (LONG)GetCurrentThreadId());
    }
    if (wine && (watch->flags & WATCH_PARTNER))
        crash_state(WATCH_PARTNER, FALSE);
    InterlockedIncrement(shown ? &watch->shown : &watch->skipped);
}

void crash_summary(const char *text) {
    if (!watch)
        return;
    LONG next = text ? watch->summary == 1 ? 2 : 1 : 0;
    if (next)
        lstrcpynA(watch->summaries[next - 1], text, sizeof(watch->summaries[0]));
    InterlockedExchange(&watch->summary, next);
}

void crash_other_picture(void) {
    if (watch)
        InterlockedIncrement(&watch->others);
}

void crash_state(LONG flag, BOOL on) {
    if (!watch)
        return;
    if (on)
        InterlockedOr(&watch->flags, flag);
    else
        InterlockedAnd(&watch->flags, ~flag);
}
