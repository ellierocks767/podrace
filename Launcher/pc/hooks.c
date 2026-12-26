// SPDX-License-Identifier: GPL-2.0-or-later
#include <windows.h>
#include <stdio.h>
#include "stock.h"

static BOOL trace;

#include "code.h"
#include "crash.h"
#include "link.h"
#include "snapshot.h"
#include "effects.h"
#include "mods.h"
#include "pacing.h"
#include "present.h"
#include "repair.h"
#include "replay.h"
#include "replayed.h"
#include "smooth.h"
#include "stats.h"
#include "tour.h"
static BOOL linked;
#include "input.h"

// JP 1.0 samples QueryPerformanceCounter at these four simulation call sites.
// The first argument is the game's nominal step (1/60), the second a stall cap.
// Keep real time for presentation and the network. The call also set the last step's length, which
// only the fade of a looping sound still reads: left at 0, no loop ever ended.
static float fixed_step(float nominal, float cap) {
    (void)cap;
    *(float *)0x3017528 = nominal;
    return nominal;
}

// The intro Binks poll the physical keyboard outside ReadPads and use a
// wall clock. Take the normal missing-movie path on both seats.
static int skip_movie(const char *name) {
    (void)name;
    return 0;
}

// JP posts four kinds of asset load to one named BGWorkToDo event.
// Another copy can steal that wakeup, and the frame when a character
// appears changes both RNG streams. All four jobs ignore the job pointer
// and have no payload. Finish them and their callbacks on this frame.
static void skip_worker(void) {
}

// Match D3D9's default x87 precision. Restore round-to-nearest, masked exceptions
// and gradual underflow after device changes and before every simulation step.
void pin_fpu(void) {
    static BOOL reported;
    const WORD wanted = 0x007f;
    const DWORD wanted_sse = 0x1f80;
    WORD control;
    DWORD sse;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    __asm__ volatile("stmxcsr %0" : "=m"(sse));
    if ((control & 0x0f3f) == (wanted & 0x0f3f) && (sse & 0xffc0) == wanted_sse)
        return;
    __asm__ volatile("fldcw %0" : : "m"(wanted));
    __asm__ volatile("ldmxcsr %0" : : "m"(wanted_sse));
    if (!reported) {
        reported = TRUE;
        fprintf(stderr, "Podrace PC: floating point state was %04x/%04lx, set to %04x/%04lx\n", control,
                sse, wanted, wanted_sse);
        fflush(stderr);
    }
}

// JP reloads the same character animations when leaving the diner. Keep only
// raw bytes: the caller still builds each instance in its own game heap.
// With the worker disabled these calls run serially on the game thread.
static BYTE animation_bytes[2 * 1024 * 1024];
static struct {
    char path[96];
    int offset, size;
} animations[512];
static unsigned animation_count;
static int animation_used;

// NuFileLoadBuffer reports the file size even after a short read. Only keep
// loose assets that NuFileRead actually filled in full.
static _Thread_local void *read_destination;
static _Thread_local int read_size;
static int read_buffer(int file, void *dst, int size) {
    int n = ((int (*)(int, void *, int))0x4c1820)(file, dst, size);
    read_destination = dst;
    read_size = n == size ? n : 0;
    return n;
}

static int load_animation(const char *path, void *dst, int capacity) {
    int (*load)(const char *, void *, int) = (void *)0x4c1510;
    // Leave archive and alternate loader modes to JP.
    if (*(DWORD *)0x2c1b560 || *(DWORD *)0x2c1b56c || strncmp(path, "chars\\", 6))
        return load(path, dst, capacity);

    for (unsigned i = 0; i < animation_count; ++i) {
        if (strcmp(animations[i].path, path) == 0) {
            if (capacity < animations[i].size)
                return load(path, dst, capacity);
            memcpy(dst, animation_bytes + animations[i].offset, animations[i].size);
            return animations[i].size;
        }
    }

    read_destination = NULL;
    int size = load(path, dst, capacity);
    if (size <= 0 || size > capacity || read_destination != dst || read_size != size ||
        (size_t)size > sizeof(animation_bytes) || strlen(path) >= sizeof(animations[0].path))
        return size;

    if (animation_count == ARRAYSIZE(animations) ||
        animation_used + size > (int)sizeof(animation_bytes)) {
        animation_count = 0;
        animation_used = 0;
    }
    unsigned i = animation_count++;
    strcpy(animations[i].path, path);
    animations[i].offset = animation_used;
    animations[i].size = size;
    memcpy(animation_bytes + animation_used, dst, size);
    animation_used += size;
    return size;
}

typedef void (*Load)(void);
static void load_now(Load load, Load done, void *data, DWORD size) {
    (void)data;
    (void)size;
    if (linked && link_retry())
        return;
    unsigned frame = linked ? link_current() : replay_current();
    if (!linked)
        replay_leaving();
    replay_note(EVENT_LOAD, frame);
    crash_state(WATCH_LOAD, TRUE);
    load();
    if (done)
        done();
    crash_state(WATCH_LOAD, FALSE);
    replay_note(EVENT_LOADED, frame);
    pin_fpu();
}

static void build_room(void *world) {
    BOOL reseeded = linked && link_room();
    replay_room_built(linked ? link_current() : replay_current(), reseeded);
    ((void (*)(void *))0x453f00)(world);
}

// ReadPads and the in-level drop-out loop both call ReadPad once per port.
static int linked_pad(int port) {
    if (!port && !sampled)
        sample_frame();
    return ((int (*)(int))0x456590)(port);
}

// The step that pushes characters apart (0x4d2e10, or 0x4d38c0 in some levels) takes 64 flags for who
// stays put when shoved. Its caller at 0x432a80 never fills them in, here or on the GameCube, so the
// game uses whatever is left on the stack. The game's own leftovers are the same in every room: all set
// but the first and seventh, so Player 1 gives way and Player 2 doesn't. The fifth is whatever drawing
// left there, or our own calls: set in co-op, clear in a replay. Pass what co-op has always had.
static void push_apart(DWORD target, void *ai, int count, void **list, float dt) {
    DWORD fixed[64];
    for (int i = 0; i < 64; ++i)
        fixed[i] = i != 0 && i != 6;
    ((void (*)(void *, int, void **, DWORD *, float))target)(ai, count, list, fixed, dt);
}
static void push_apart_2d(void *ai, int count, void **list, DWORD *fixed, float dt) {
    (void)fixed;
    push_apart(0x4d2e10, ai, count, list, dt);
}
static void push_apart_other(void *ai, int count, void **list, DWORD *fixed, float dt) {
    (void)fixed;
    push_apart(0x4d38c0, ai, count, list, dt);
}

// Drawing a character works out a matrix for each joint in 0x416a40's 16 KB of stack, then keeps the
// places of its hands and other attachment points. Some models have points on joints that never get a
// matrix, so the character would keep whatever was on the stack: not the same after a replayed step,
// or on the other seat.
typedef struct { DWORD values[17]; } DrawArgs;
static int clear_joints(DrawArgs args) {
    memset((void *)args.values[14], 0, 0x4000);
    return ((int (*)(DrawArgs))0x4bc590)(args);
}

static void update(int *flag) {
    if (!linked) {
        replay_step(flag);
        if (!sampled)
            sample_frame();
        mods_step(replay_current(), frame_input);
        pin_fpu();
        ((void (*)(int *))0x457220)(flag);
        tour_door(replay_current(), 0);
        replay_step(NULL);
        return;
    }
    link_step(flag);
    if (!sampled)
        sample_frame();
    do {
        mods_step(link_current(), frame_input);
        pin_fpu();
        ((void (*)(int *))0x457220)(flag);
    } while (link_settle(frame_input));
    link_step(NULL);
}

// Outside co-op and replays, only for the mods.
static void update_mods(int *flag) {
    static unsigned frame;
    if (!sampled)
        sample_frame();
    mods_step(++frame, frame_input);
    pin_fpu();
    ((void (*)(int *))0x457220)(flag);
}

// Measure pad sampling to Present even when PODRACE_PC_INPUT is unset.
static int trace_pad(BYTE *pad) {
    present_note_sample();
    return ((int (*)(BYTE *))0x4faaa0)(pad);
}

// Present the completed frame first, then pace the start of the next frame.
// Waiting after Present instead of before it lets the next frame's PeekMessage
// and ReadPads sample input right before simulation and rendering, shortening
// press-to-present latency by nearly a full refresh without changing simulation.
// Ctrl+Shift+R in the game's window closes it for a fast restart: linked, both launchers start
// the run again; solo, exit code 4 asks the launcher to start the game again. The combo has to
// be let go once first, so one still held from the last reset doesn't end the next game.
static void reset_hotkey(void) {
    BOOL down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) &&
                (GetAsyncKeyState('R') & 0x8000);
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (!take_reset(down, pid == GetCurrentProcessId()))
        return;
    replay_close();
    if (linked)
        link_reset();
    stats_finish("reset");
    TerminateProcess(GetCurrentProcess(), 4);
}

// JP 1.0's movie pump can consume WM_QUIT and carry on drawing to the
// destroyed window. Let the normal quit path run first. If the game comes
// back for more messages, finish just as we do on a linked Stop. Never
// infer closure from focus, visibility or a graphics error.
static void finish_closed_game(const char *reason) {
    replay_close();
    stats_finish(reason);
    replay_ended();
    TerminateProcess(GetCurrentProcess(), 0);
}

static BOOL WINAPI wine_peek(MSG *msg, HWND window, UINT first, UINT last, UINT remove) {
    static HWND closing;
    HWND game = *(HWND *)0x3014d4c;
    if (closing) {
        if (game == closing && !IsWindow(closing))
            finish_closed_game("window closed");
        closing = NULL;
    }
    BOOL got = PeekMessageA(msg, window, first, last, remove);
    if (got && msg->message == WM_QUIT && (remove & PM_REMOVE))
        closing = game;
    return got;
}

// For playback sessions the pipe only carries Stop. EOF means Podrace
// itself went away. Solo games play on without it. Linked games have their own
// command thread in link.c which already finishes on either event.
static DWORD WINAPI local_commands(void *input) {
    char command;
    DWORD size;
    ReadFile(input, &command, 1, &size, NULL);
    HWND game = *(HWND *)0x3014d4c;
    if (game && PostMessageW(game, WM_CLOSE, 0, 0))
        Sleep(2500); // Give the game's usual save and exit path first chance.
    finish_closed_game("stop");
    return 0;
}

static BOOL take_message(HWND window, UINT message, MSG *msg) {
    if (!PeekMessageW(msg, window, message, message, PM_REMOVE))
        return FALSE;
    if (msg->message != WM_QUIT)
        return TRUE;
    PostQuitMessage((int)msg->wParam);
    return FALSE;
}

// The game's own pump doesn't run during a wait, so its X and Alt+F4 would do nothing. Look at every
// queued message: Alt's own comes before F4's. Other system keys and clicks on the frame are dropped,
// as handling one here would drag the window from inside the wait. The rest, such as a minimise,
// go back for the game's pump.
static BOOL asked_to_close(HWND game) {
    MSG msg, later[8];
    int count = 0;
    BOOL close = FALSE;
    if (PeekMessageW(&msg, game, WM_CLOSE, WM_CLOSE, PM_NOREMOVE) && msg.message == WM_CLOSE)
        return TRUE;
    while (!close && take_message(game, WM_SYSKEYDOWN, &msg))
        close = msg.wParam == VK_F4 && msg.lParam >> 29 & 1;
    while (!close && take_message(game, WM_NCLBUTTONDOWN, &msg))
        close = msg.wParam == HTCLOSE;
    while (!close && count < (int)ARRAYSIZE(later) && take_message(game, WM_SYSCOMMAND, &msg)) {
        close = (msg.wParam & 0xfff0) == SC_CLOSE;
        later[count++] = msg;
    }
    for (int i = 0; !close && i < count; ++i)
        PostMessageW(game, later[i].message, later[i].wParam, later[i].lParam);
    return close;
}

// PeekMessage also tells Windows the window still responds.
void link_waiting(void) {
    MSG msg;
    HWND game = *(HWND *)0x3014d4c;
    if (on_wine()) {
        // Initial connection waits precede stats_wait_begin. The next frame
        // clears this hint. A close must work even with no partner to wake us.
        crash_state(WATCH_PARTNER, TRUE);
        if (game && PeekMessageW(&msg, game, WM_CLOSE, WM_CLOSE, PM_REMOVE)) {
            if (msg.message == WM_QUIT)
                PostQuitMessage((int)msg.wParam);
            else
                DispatchMessageW(&msg);
        }
        if (game && !IsWindow(game))
            finish_closed_game("window closed");
    } else if (game && asked_to_close(game)) {
        finish_closed_game("window closed");
    }
    // Let the same WH_GETMESSAGE hook see taps between 100 ms network polls.
    while (PeekMessageW(&msg, NULL, WM_KEYDOWN, WM_KEYUP, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
    }
    reset_hotkey();
    stats_maybe_report(pacing_now_ms());
}

// A minimized game can run a frame without calling Direct3D Present.
static int stock_frame(int a, int b) {
    int result = ((int (*)(int, int))0x51f160)(a, b);
    present_clear_sample();
    return result;
}

static int present(int a, int b) {
    BOOL live_step = !linked || !link_replaying();
    if (live_step && !replay_playing()) {
        reset_hotkey();
        pacing_test_hitch();
    }
    if (live_step) {
        stats_step_begin();
        present_begin_render();
    }
    int result = ((int (*)(int, int))0x51f160)(a, b);
    sampled = FALSE;
    if (live_step) {
        present_end_render();
        stats_step_end(pacing_now_ms());
    } else {
        present_clear_sample();
    }
    if (live_step && !present_fast_pair() && !replay_fast())
        pacing_wait(linked ? link_correction_pending : NULL);
    if (replay_playing())
        replay_pause_loop();
    pin_fpu();
    return result;
}

// The game resets a lost device here, such as after leaving fullscreen and coming back.
static int __attribute__((fastcall)) reset_device(void *device) {
    snapshot_device_reset(FALSE);
    present_recovering(TRUE);
    crash_state(WATCH_RESET, TRUE);
    int result = ((int(__attribute__((fastcall)) *)(void *))0x53a210)(device);
    crash_state(WATCH_RESET, FALSE);
    present_recovering(FALSE);
    snapshot_device_reset(TRUE);
    return result;
}

// WM_ACTIVATE normally suppresses drawing and the swap in the background.
// Drawing also consumes game RNG, and the swap clears the input latch.
// Keep the active flag set. Local keyboard focus is still checked by sample().
static BOOL keep_active(void) {
    return patch(0x5283a5, (const BYTE[]){0x0f, 0x95, 0xc0, 0xa3, 0xa0, 0x5a, 0x77, 0x00},
                 (const BYTE[]){0xb0, 0x01, 0x90, 0xa3, 0xa0, 0x5a, 0x77, 0x00}, 8); // setnz al -> mov al, 1
}

// Stands in for the panel's sprintf of "fps: %d" (0x480acd, format 0x650818),
// so the game draws the round trip to the partner where its FPS readout goes,
// at the bottom right. Empty until the first half second of samples, or with the
// ping setting off. A desync always shows: playing on would waste the run.
static BOOL ping_shown;
static int __cdecl ping_text(char *out, const char *format, int fps) {
    (void)format;
    (void)fps;
    if (link_desynced())
        return snprintf(out, 16, "DESYNC");
    int ping = ping_shown ? link_ping_ms() : -1;
    const char *notice = repair_notice(ping);
    if (notice)
        return snprintf(out, 16, "%s", notice);
    if (ping < 0) {
        out[0] = '\0';
        return 0;
    }
    return snprintf(out, 16, "ping %d ms", ping > 9999 ? 9999 : ping);
}

// FPSDISPLAY at 0x79961c stays 0: the jump past the readout becomes two NOPs.
// The text draw touches no game RNG or simulated state, so seats may differ.
static BOOL show_ping(void) {
    return redirect((BYTE *)0x480acd, 0x632291, ping_text) &&
           patch(0x480aaf, (const BYTE[]){0x74, 0x5d}, (const BYTE[]){0x90, 0x90}, 2);
}

// Every graphics effect for every GPU. At boot JP 1.0 asks DxDiag for the
// display adapter (DXDiagNVUtil, 0x53d010), which enumerates the whole machine
// and is slow, then opens effects only for NVIDIA cards in its table
// (0x77ef08): other GPUs get none, and the menu hides them. The function
// becomes: mark the query done and answer the table's "NVIDIA NEW" entry
// (0x77ffc8, all six effect bits). Shader tier and render target checks from
// the Direct3D caps still apply. COM init and release were balanced inside it.
static BOOL all_effects(void) {
    return patch(0x53d010,
                 (const BYTE[]){0x51, 0xa1, 0xa0, 0x9d, 0x78, 0x00, 0x56, 0x57, 0xb9, 0xc8, 0x58, 0x28,
                                0x03, 0x89, 0x44, 0x24, 0x08, 0x33, 0xff, 0xc7, 0x05, 0xc0, 0x58},
                 (const BYTE[]){0xc7, 0x05, 0xc0, 0x58, 0x28, 0x03, 0x01, 0x00, 0x00, 0x00, // done = 1
                                0xc7, 0x05, 0xc4, 0x58, 0x28, 0x03, 0xc8, 0xff, 0x77, 0x00, // card = NVIDIA NEW
                                0x33, 0xc0, 0xc3},                                          // return 0
                 23);
}

// JP builds its gameplay sine table with FSIN (4a5e28). Keep its rounded
// float angle, including the small nonzero sine at index 16384. Evaluate
// on [-pi/2, pi/2] in SSE2 doubles without x87 transcendentals or host libm.
static const double pi = 0x1.921fb54442d18p+1;

static double sine(double x) {
    double term = x, sum = x;
    for (int n = 2; n <= 18; n += 2) {
        term *= -x * x / (n * (n + 1));
        sum += term;
    }
    return sum;
}

static void fill_table(float *table) {
    for (int i = 0; i < 32768; ++i) {
        float angle = i * 0x1.921fb6p-13f; // 0x653bb4
        int half_turns = (i + 8192) / 16384;
        double value = sine(angle - half_turns * pi);
        table[i] = (float)(half_turns == 1 ? -value : value);
    }
}

static void trig_table(void) {
    pin_fpu();
    fill_table((float *)0x338fc20);
}

// NuCameraTransformClip feeds character updates (430f71, 43140f). The
// sole caller of 4b2950 always passes the projection matrix in ESI = 7a0b00.
// The same half-angle also sets the frustum slopes used by 4b1e70.
static double half_tangent;
static double perspective(float *matrix, float fov, float aspect, float front, float back) {
    double half = fov * 0.5;
    double s = sine(half), c = sine(pi * 0.5 - half);
    memset(matrix, 0, 16 * sizeof(float));
    matrix[5] = (float)(c / s);
    matrix[0] = aspect * matrix[5];
    matrix[10] = back / (back - front);
    matrix[11] = 1;
    matrix[14] = -front * matrix[10];
    return s / c;
}

static void projection(float fov, float aspect, float front, float back) {
    half_tangent = perspective((float *)0x7a0b00, fov, aspect, front, back);
}

static BOOL camera_math(void) {
    // Load the computed tangent instead of half the FOV. Replace FPTAN
    // with FLD1 to leave the original two results on the x87 stack.
    BYTE load[] = {0xdd, 0x05, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    double *value = &half_tangent;
    memcpy(load + 2, &value, sizeof(value));
    return redirect((BYTE *)0x4b2d0d, 0x4b2950, projection) &&
           patch(0x4b2d93, (const BYTE[]){0xd9, 0x05, 0x20, 0xf8, 0x38, 0x03,
                                         0xd8, 0x0d, 0xb4, 0x63, 0x64, 0x00}, load, sizeof(load)) &&
           patch(0x4b2dae, (const BYTE[]){0xd9, 0xf2}, (const BYTE[]){0xd9, 0xe8}, 2);
}

// Only the save and video confirmation menus need a common millisecond
// clock. The rollback cursor rewinds along with their saved start times.
static DWORD menu_ticks(void) {
    unsigned frame = linked ? link_current() : replay_current();
    return (DWORD)((uint64_t)frame * 1000 / 60);
}

static DWORD menu_elapsed(DWORD start) { return menu_ticks() - start; }

static BOOL menu_clocks(void) {
    // The save code calls GetTickCount directly through the import table.
    static DWORD (*const ticks)(void) = menu_ticks;
    const void *slot = &ticks;
    BYTE call[] = {0xff, 0x15, 0, 0, 0, 0};
    memcpy(call + 2, &slot, sizeof(slot));
    const BYTE stock[] = {0xff, 0x15, 0xb8, 0x60, 0x64, 0x00};
    return patch(0x4fe81c, stock, call, sizeof(call)) &&
           patch(0x4fe859, stock, call, sizeof(call)) &&
           patch(0x4fe8f0, stock, call, sizeof(call)) &&
           redirect((BYTE *)0x45e0bf, 0x529080, menu_ticks) &&
           redirect((BYTE *)0x45e5b0, 0x529080, menu_ticks) &&
           redirect((BYTE *)0x45e1a5, 0x5290a0, menu_elapsed) &&
           redirect((BYTE *)0x45e226, 0x5290a0, menu_elapsed);
}

// Space skips a cutscene and Escape opens a menu outside the pad reader.
// Keep the synchronized pad checks and skip the physical rebinding dialog.
static const BYTE *no_keys(void) {
    static const BYTE empty[256];
    return empty;
}

static BOOL synced_controls(void) {
    return redirect((BYTE *)0x41e7b2, 0x4f9a70, no_keys) &&
           redirect((BYTE *)0x45dbc0, 0x4f9a70, no_keys) &&
           patch(0x4b475a, (const BYTE[]){0x74, 0x17}, (const BYTE[]){0xeb, 0x17}, 2);
}

// All seven callers test only for 2 (stream still priming). The sound
// thread clears that flag at 4e688f after reading the DirectSound cursor.
// Let the cutscene and music state machines proceed on the requesting
// frame. The worker still fills and plays the buffers on its own clock.
static BOOL stream_ready(void) {
    return patch(0x4e63e0, (const BYTE[]){0x8b, 0x44, 0x24, 0x04, 0x8a, 0x88},
                 (const BYTE[]){0xb8, 1, 0, 0, 0, 0xc3}, 6);
}

// Test the renderer's D3DX dispatch separately. JP uses its own matrices
// for simulation. --unlike makes one seat use the scalar D3DX routines.
static BOOL plain_d3dx(void) {
    return patch(0x54a59d, (const BYTE[]){0x0f, 0x84}, (const BYTE[]){0x90, 0xe9}, 2);
}

// JP strips the file name and changes directory at 5287d6/5287e1. Keep the launcher's
// working directory for data, options and saves, including an install with a non-ANSI path.
// Leave the C runtime's other GetModuleFileNameA calls alone.
static DWORD WINAPI game_path(HMODULE module, char *path, DWORD size) {
    static const char name[] = ".\\LegoStarwars.exe";
    if (path != (char *)0x3014d88 || size < sizeof(name))
        return GetModuleFileNameA(module, path, size);
    memcpy(path, name, sizeof(name));
    return sizeof(name) - 1;
}

static BOOL large_address_aware(void) {
    IMAGE_DOS_HEADER *base = (void *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *pe = (void *)((BYTE *)base + base->e_lfanew);
    return (pe->FileHeader.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) != 0;
}

// Test from inside the game. On Wine a remote allocation by an LAA runner can be
// above the game's own limit, and Proton can raise that limit even for the original.
static void report_image(void) {
    char note[128];
    DWORD n = GetEnvironmentVariableA("PODRACE_PC_IMAGE_NOTE", note, sizeof(note));
    volatile DWORD *page = VirtualAlloc(NULL, 4096, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_READWRITE);
    DWORD error = page ? 0 : GetLastError();
    if (page) {
        *page = 1;
        VirtualFree((void *)page, 0, MEM_RELEASE);
    }
    fprintf(stderr, "Podrace PC: large addresses %s (PE LAA %s, probe 0x%08lx, error %lu, %s)\n",
            (DWORD)page >= 0x80000000u ? "on" : page ? "off" : "unknown", large_address_aware() ? "on" : "off",
            (DWORD)page, error, n && n < sizeof(note) ? note : "cached JP");
    fflush(stderr);
}

static BOOL install(void) {
    if ((uintptr_t)GetModuleHandleW(NULL) != 0x400000)
        return FALSE;
    // JP 1.0 calls the renderer here after preparing the frame. Refuse any
    // build where the call no longer targets 0x51f160.
    BYTE *site = (BYTE *)0x4b55bc;
    const BYTE expected[] = {0xe8, 0x9f, 0x9b, 0x06, 0x00};
    if (memcmp(site, expected, sizeof(expected)))
        return FALSE;
    if (large_address_aware() &&
        !replace_import("kernel32.dll", "GetModuleFileNameA", (void *)game_path))
        return FALSE;
    if (on_wine() && !replace_import("user32.dll", "PeekMessageA", (void *)wine_peek))
        return FALSE;
    if (stock_timing()) {
        stats_init(FALSE, FALSE);
        stats_hook_exit();
        return present_hook_stock() &&
               redirect(site, 0x51f160, stock_frame) &&
               redirect((BYTE *)0x45665a, 0x4faaa0, trace_pad) &&
               redirect((BYTE *)0x4b48f3, 0x4faaa0, trace_pad) && mods_install();
    }
    BOOL use_window = GetEnvironmentVariableW(L"PODRACE_WINDOWED", NULL, 0) != 0 ||
                      GetEnvironmentVariableW(L"PODRACE_PC_REPLAY", NULL, 0) != 0;
    UINT width = 0, height = 0;
    char size[16];
    DWORD length = GetEnvironmentVariableA("PODRACE_PC_RESOLUTION", size, sizeof(size));
    if (length && (length >= sizeof(size) || sscanf(size, "%4ux%4u", &width, &height) != 2 ||
                   width < 640 || width > 3840 || height < 480 || height > 2160))
        return FALSE;
    trace = GetEnvironmentVariableW(L"PODRACE_PC_TRACE", NULL, 0) != 0;
    pacing_init(trace);
    if (!present_hook_display(use_window, width, height, trace))
        return FALSE;
    char input[4 * (1 + ACTIONS) + 1];
    DWORD n = GetEnvironmentVariableA("PODRACE_PC_INPUT", input, sizeof(input));
    if (n && (n >= sizeof(input) || !parse_input(input)))
        return FALSE;
    // Fixed 1/60 s simulation step solo and linked: a slow frame never moves
    // things further in one step; hitch catch-up makes up the missed steps instead.
    if (!redirect((BYTE *)0x453be6, 0x51f430, fixed_step) ||
        !redirect((BYTE *)0x454f8b, 0x51f430, fixed_step) ||
        !redirect((BYTE *)0x4587ff, 0x51f430, fixed_step) ||
        !redirect((BYTE *)0x48ebd1, 0x51f430, fixed_step))
        return FALSE;
    // Optional: an exe patched here already still runs, with its own check.
    if (!all_effects() && trace) {
        fprintf(stderr, "PC effects unlock unavailable\n");
        fflush(stderr);
    }
    if (GetEnvironmentVariableW(L"PODRACE_PC_TEST_PLAIN_D3DX", NULL, 0) && !plain_d3dx())
        return FALSE;
    if (!effects_fix_sounds(redirect))
        return FALSE;
    char mode[2];
    linked = GetEnvironmentVariableA("PODRACE_PC_LINK", mode, sizeof(mode)) == 1 && mode[0] == '1';
    if (!replay_init(linked))
        return FALSE;
    stats_init(linked, replay_playing());
    stats_hook_exit();
    // What makes a run the same every time it's played.
    BOOL steady = linked || replay_playing() || replay_recording();
    if (((linked || replay_recording()) && !n) ||
        (linked && (!effects_install(redirect) || !smooth_install(redirect))) ||
        ((linked || replay_playing()) && !replayed_install(redirect)) ||
        (steady && !redirect((BYTE *)0x480c20, 0x528920, snapshot_arena)))
        return FALSE;
    // Solo too: Alt+Tab out of fullscreen can lose the device again while the game recovers.
    if (!redirect((BYTE *)0x51eab8, 0x53a210, reset_device) ||
        !redirect((BYTE *)0x51eb42, 0x53a210, reset_device) ||
        !redirect((BYTE *)0x51eb6e, 0x53a210, reset_device) ||
        !redirect((BYTE *)0x52175f, 0x53a210, reset_device) ||
        !redirect((BYTE *)0x53a34e, 0x539f30, present_find_mode))
        return FALSE;
    if (steady &&
        (!keep_active() || !synced_controls() || !stream_ready() || !menu_clocks() ||
         !redirect((BYTE *)0x528f58, 0x4a5e10, trig_table) || !camera_math() ||
         !redirect((BYTE *)0x433959, 0x4d38c0, push_apart_other) ||
         !redirect((BYTE *)0x433982, 0x4d2e10, push_apart_2d) ||
         !redirect((BYTE *)0x416b0c, 0x4bc590, clear_joints) ||
         !redirect((BYTE *)0x458859, 0x457220, update) ||
         !redirect((BYTE *)0x456834, 0x456590, linked_pad) ||
         !redirect((BYTE *)0x456b27, 0x456590, linked_pad) ||
         !redirect((BYTE *)0x53cee1, 0x53e4d0, skip_movie) ||
         !redirect((BYTE *)0x457fb2, 0x401190, skip_worker) ||
         !redirect((BYTE *)0x480e65, 0x453f00, build_room) ||
         !redirect((BYTE *)0x4f5480, 0x4c1510, load_animation) ||
         !redirect((BYTE *)0x4c15ca, 0x4c1820, read_buffer) ||
         !redirect((BYTE *)0x4188c5, 0x401010, load_now) ||
         !redirect((BYTE *)0x41df4a, 0x401010, load_now) ||
         !redirect((BYTE *)0x451c63, 0x401010, load_now) ||
         !redirect((BYTE *)0x45382d, 0x401010, load_now)))
        return FALSE;
    // Only a readout: an unexpected exe still runs, without it.
    ping_shown = GetEnvironmentVariableW(L"PODRACE_PC_SHOW_PING", NULL, 0) != 0;
    if (linked && !show_ping() && trace) {
        fprintf(stderr, "PC ping readout unavailable\n");
        fflush(stderr);
    }
    if ((n || replay_playing()) && (!redirect((BYTE *)0x45665a, 0x4faaa0, read_pad) ||
                                    !redirect((BYTE *)0x4b48f3, 0x4faaa0, read_pad)))
        return FALSE;
    if (!n && !replay_playing() &&
        (!redirect((BYTE *)0x45665a, 0x4faaa0, trace_pad) ||
         !redirect((BYTE *)0x4b48f3, 0x4faaa0, trace_pad)))
        return FALSE;
    // The mods go in after everything of Podrace's own, so that one that touches the same place is refused.
    return redirect(site, 0x51f160, present) && mods_install() &&
           (steady || !mods_step_wanted() || redirect((BYTE *)0x458859, 0x457220, update_mods)) &&
           (!linked || link_start());
}

BOOL WINAPI DllMain(HINSTANCE dll, DWORD event, LPVOID reserved) {
    (void)reserved;
    if (event == DLL_PROCESS_DETACH) {
        stats_finish("exit");
        return TRUE;
    }
    if (event != DLL_PROCESS_ATTACH)
        return TRUE;
    DisableThreadLibraryCalls(dll);
    HANDLE input = NULL;
    if (on_wine() && GetEnvironmentVariableW(L"PODRACE_PC_LOCAL_PIPE", NULL, 0)) {
        input = GetStdHandle(STD_INPUT_HANDLE);
        // Only one reader. Otherwise replay.c also waits for a Stop command.
        if (GetFileType(input) != FILE_TYPE_PIPE || !SetStdHandle(STD_INPUT_HANDLE, NULL))
            return FALSE;
    }
    if (!install())
        return FALSE;
    if (input) {
        HANDLE thread = CreateThread(NULL, 0, local_commands, input, 0, NULL);
        if (!thread)
            return FALSE;
        CloseHandle(thread);
    }
    // Last, because Windows unloads this DLL again if anything above fails.
    report_image();
    crash_install();
    return TRUE;
}
