// SPDX-License-Identifier: GPL-2.0-or-later
#include "replayed.h"
#include "link.h"
#include "window.h"

// A replayed frame still runs the game's drawing code, because gameplay reads some of what it
// leaves behind: what was on screen, where a character's joints are, the RNG. None of it is
// shown, though, so leave out the parts that only feed the renderer.
//
// Drawing a model tests it against the view, then copies its matrix, its lights and all the
// shader settings into a queue entry for each of its meshes. The end of the scene walks that
// queue to draw it. Keep the test and its answer, and never fill the queue.

// 4b65d0 draws a rigid model. The answer is at 0x14(%esp) before it takes its matrix.
__attribute__((naked)) static void rigid(void) {
    __asm__("call _link_replaying\n"
            "test %eax, %eax\n"
            "jnz 1f\n"
            "mov 0x779514, %eax\n" // what the jump replaced
            "push $0x4b66df\n"
            "ret\n"
            "1: mov 0x14(%esp), %eax\n"
            "push $0x4b6c04\n"
            "ret\n");
}

// 4b7a00 draws a skinned one. EAX is its matrices, or 0 if it was off screen. Its two queues
// (4b6c10 and 4b6ed0) return the answer they were given, from 0x20(%esp), to add to 0x10(%esp).
__attribute__((naked)) static void skinned(void) {
    __asm__("test %eax, %eax\n"
            "jz 2f\n"
            "push %eax\n"
            "call _link_replaying\n"
            "test %eax, %eax\n"
            "pop %eax\n"
            "jnz 1f\n"
            "push $0x4b7d9d\n"
            "ret\n"
            "1: mov 0x20(%esp), %eax\n"
            "or %eax, 0x10(%esp)\n"
            "2: push $0x4b7e6f\n"
            "ret\n");
}

// The glows on a skinned model go in a queue of their own.
__attribute__((naked)) static void glows(void) {
    __asm__("call _link_replaying\n"
            "test %eax, %eax\n"
            "jnz 1f\n"
            "mov 0x3c(%ebp), %ebx\n"
            "cmp %eax, %ebx\n"
            "push $0x4b7a3d\n"
            "ret\n"
            "1: push $0x4b7b8c\n"
            "ret\n");
}

// Text, sprites and other single polygons fill in their own entry first.
static void queue(BYTE *material, void *entry) {
    // While it records a list to draw again later, keep everything.
    if (!link_replaying() || *(DWORD *)0x2fc94cc)
        ((void (*)(BYTE *, void *))0x519580)(material, entry);
}

// 519990 draws and empties the queues. Leave the counters as it does.
static void draw_queues(void) {
    if (!link_replaying()) {
        ((void (*)(void))0x519990)();
        return;
    }
    *(DWORD *)0x7795e4 = 100;                        // materials left for single polygons (4b5c6d)
    *(DWORD *)0x2c006a8 = 0;                         // and their vertices
    *(DWORD *)0x3017854 = 0;                         // glows (52f8c0)
    *(DWORD *)0x3173bd8 = *(DWORD *)0x3173bdc = 0;   // text (530aa4)
    *(DWORD *)0x2f519f0 = *(DWORD *)0x2f519e8 = 0;   // flat rectangles (4f6754)
    *(DWORD *)0x77bfb4 = 0x400;                      // queue entries left (519a2e)
    *(DWORD *)0x77bfb0 = 0x708;
    *(DWORD *)0x2fc94ac = 0;
}

// The window's messages wait for the next frame that is shown. Each look for one is a trip to
// the server in Wine, and a lost focus should not land halfway through a replay.
static int pump(void) { return link_replaying() || ((int (*)(void))0x528870)(); }

// Update hands every playing sound its volume and position here, taking DirectSound's lock for
// each. None of that is in the snapshots, and the next frame that is shown does it again.
static void update_sounds(void) {
    if (!link_replaying())
        ((void (*)(void))0x4e7110)();
}

static BOOL jump(DWORD address, const BYTE *stock, unsigned size, void *target) {
    BYTE *site = (BYTE *)address;
    DWORD old, displacement = (DWORD)target - (address + 5);
    if (memcmp(site, stock, size) || !VirtualProtect(site, size, PAGE_EXECUTE_READWRITE, &old))
        return FALSE;
    memset(site, 0x90, size);
    *site = 0xe9;
    memcpy(site + 1, &displacement, 4);
    VirtualProtect(site, size, old, &old);
    return FlushInstructionCache(GetCurrentProcess(), site, size);
}

BOOL replayed_install(Redirect redirect) {
    return jump(0x4b66da, (const BYTE[]){0xa1, 0x14, 0x95, 0x77, 0x00}, 5, rigid) &&
           jump(0x4b7d95, (const BYTE[]){0x85, 0xc0, 0x0f, 0x84, 0xd2, 0x00, 0x00, 0x00}, 8, skinned) &&
           jump(0x4b7a38, (const BYTE[]){0x8b, 0x5d, 0x3c, 0x3b, 0xd8}, 5, glows) &&
           redirect((BYTE *)0x4b6008, 0x519580, queue) &&
           redirect((BYTE *)0x4b766d, 0x519580, queue) &&
           redirect((BYTE *)0x4b78b9, 0x519580, queue) &&
           redirect((BYTE *)0x4b7eaa, 0x519990, draw_queues) &&
           redirect((BYTE *)0x4572f2, 0x4e7110, update_sounds) &&
           redirect((BYTE *)0x458767, 0x528870, pump);
}
