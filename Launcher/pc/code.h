// SPDX-License-Identifier: GPL-2.0-or-later
// Every change to the game's own code goes through here, so that no two can touch the same place.
#pragma once
#include <windows.h>

// The changes that follow belong to this mod. NULL is Podrace itself.
void code_owner(const char *id);
// Who has changed any of these bytes, or NULL. Podrace's own changes answer "Podrace".
const char *code_changed(DWORD address, size_t size);

// Each of these is FALSE, having written nothing, when the place isn't as expected. Bytes that are
// already as wanted pass.
BOOL patch(DWORD address, const BYTE *stock, const BYTE *patched, size_t size);
// Whether this is a call to `target`, or a jump there.
BOOL code_goes(const BYTE *site, DWORD target);
// A call to `target`, or a jump there, goes to `hook` instead.
BOOL redirect(BYTE *site, DWORD target, void *hook);
// Jumps to `target` in place of `size` bytes of whole instructions.
BOOL jump(DWORD address, const BYTE *stock, size_t size, void *target);
// Whether `size` bytes hold whole instructions that also work elsewhere, and enough of them for a jump.
BOOL code_movable(const BYTE *code, size_t size);
// Calls to the function at `address` go to `hook`. Returns the function without the change, or NULL.
void *wrap(DWORD address, const BYTE *stock, size_t size, void *hook);
