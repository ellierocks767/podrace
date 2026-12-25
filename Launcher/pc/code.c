// SPDX-License-Identifier: GPL-2.0-or-later
#include "code.h"
#include "code-length.h"

enum { MAX_CHANGES = 512, JUMP = 5, MOVED_ROOM = 4096 };
static struct {
    DWORD address, size;
    const char *owner;
} changes[MAX_CHANGES];
static unsigned change_count;
static const char *owner = "Podrace";

void code_owner(const char *id) { owner = id ? id : "Podrace"; }

const char *code_changed(DWORD address, size_t size) {
    for (unsigned i = 0; i < change_count; ++i)
        if (address < changes[i].address + changes[i].size && changes[i].address < address + size)
            return changes[i].owner;
    return NULL;
}

static BOOL write_code(DWORD address, const void *data, size_t size) {
    BYTE *site = (BYTE *)address;
    DWORD old;
    if (change_count == MAX_CHANGES || !VirtualProtect(site, size, PAGE_EXECUTE_READWRITE, &old))
        return FALSE;
    memcpy(site, data, size);
    VirtualProtect(site, size, old, &old);
    changes[change_count].address = address;
    changes[change_count].size = size;
    changes[change_count++].owner = owner;
    return FlushInstructionCache(GetCurrentProcess(), site, size);
}

static void put_jump(BYTE *out, DWORD at, DWORD target) {
    DWORD displacement = target - (at + JUMP);
    *out = 0xe9;
    memcpy(out + 1, &displacement, 4);
}

BOOL code_goes(const BYTE *site, DWORD target) {
    DWORD displacement;
    memcpy(&displacement, site + 1, 4);
    return (*site == 0xe8 || *site == 0xe9) && (DWORD)(site + JUMP) + displacement == target;
}

BOOL patch(DWORD address, const BYTE *stock, const BYTE *patched, size_t size) {
    const BYTE *site = (const BYTE *)address;
    return !memcmp(site, patched, size) || (!memcmp(site, stock, size) && write_code(address, patched, size));
}

BOOL redirect(BYTE *site, DWORD target, void *hook) {
    BYTE code[JUMP];
    if (!code_goes(site, target))
        return FALSE;
    put_jump(code, (DWORD)site, (DWORD)hook);
    code[0] = *site;
    return write_code((DWORD)site, code, sizeof(code));
}

BOOL jump(DWORD address, const BYTE *stock, size_t size, void *target) {
    BYTE code[32];
    if (size < JUMP || size > sizeof(code) || memcmp((const BYTE *)address, stock, size))
        return FALSE;
    memset(code, 0x90, size);
    put_jump(code, address, (DWORD)target);
    return write_code(address, code, size);
}

BOOL code_movable(const BYTE *code, size_t size) {
    size_t at = 0;
    while (at < size) {
        unsigned length = code_length(code + at);
        if (!length)
            return FALSE;
        at += length;
    }
    return at == size && size >= JUMP;
}

void *wrap(DWORD address, const BYTE *stock, size_t size, void *hook) {
    static BYTE *room;
    static size_t used;
    if (!room)
        room = VirtualAlloc(NULL, MOVED_ROOM, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!room || used + size + JUMP > MOVED_ROOM || !code_movable(stock, size))
        return NULL;
    // The instructions the jump replaces, then on to the rest of the function.
    BYTE *moved = room + used;
    memcpy(moved, stock, size);
    put_jump(moved + size, (DWORD)(moved + size), address + size);
    used += size + JUMP;
    return jump(address, stock, size, hook) ? moved : NULL;
}
