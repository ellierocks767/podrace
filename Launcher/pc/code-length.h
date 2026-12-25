// SPDX-License-Identifier: GPL-2.0-or-later
// How long one 32-bit x86 instruction is, for moving the start of a function elsewhere.
#pragma once
#include <stdint.h>

// The ModRM byte, what follows it for the address, and nothing else.
static inline unsigned modrm_length(const uint8_t *at) {
    unsigned mod = at[0] >> 6, rm = at[0] & 7, size = 1;
    if (mod == 3)
        return size;
    if (rm == 4) {
        size += 1;
        if (!mod && (at[1] & 7) == 5)
            size += 4;
    } else if (!mod && rm == 5) {
        size += 4;
    }
    return size + (mod == 1 ? 1 : mod == 2 ? 4 : 0);
}

// 0 for one that only works where it is, such as a relative jump, that leaves the function, or that
// this doesn't know.
static inline unsigned code_length(const uint8_t *code) {
    unsigned at = 0, word = 4;
    for (; code[at] == 0x66 || code[at] == 0xf2 || code[at] == 0xf3 || code[at] == 0x64; ++at) {
        if (at == 4)
            return 0;
        if (code[at] == 0x66)
            word = 2;
    }
    uint8_t op = code[at++];
    const uint8_t *next = code + at;
    if (op == 0x0f) {
        op = *next++;
        ++at;
        if ((op >= 0x10 && op <= 0x17) || (op >= 0x28 && op <= 0x2f) || (op >= 0x40 && op <= 0x6f) ||
            (op >= 0x74 && op <= 0x76) || op == 0x7e || op == 0x7f || (op >= 0x90 && op <= 0x9f) ||
            op == 0xa3 || op == 0xa5 || op == 0xab || op == 0xad || op == 0xaf || op == 0xb3 ||
            (op >= 0xb6 && op <= 0xb7) || (op >= 0xbb && op <= 0xbf) || (op >= 0xd0 && op != 0xff))
            return at + modrm_length(next);
        if ((op >= 0x70 && op <= 0x73) || op == 0xa4 || op == 0xac || op == 0xba || op == 0xc2 ||
            (op >= 0xc4 && op <= 0xc6))
            return at + modrm_length(next) + 1;
        return 0;
    }
    if (op < 0x40) {
        unsigned form = op & 7;
        if (form < 4)
            return at + modrm_length(next);
        return form == 4 ? at + 1 : form == 5 ? at + word : (op & 0x26) == 0x26 ? 0 : at;
    }
    if (op <= 0x61 || (op >= 0x90 && op <= 0x99) || (op >= 0x9b && op <= 0x9f) ||
        (op >= 0xa4 && op <= 0xa7) || (op >= 0xaa && op <= 0xaf) || op == 0xc9 || op == 0xfc || op == 0xfd)
        return at;
    if (op == 0x68)
        return at + word;
    if (op == 0x6a || op == 0xa8 || (op >= 0xb0 && op <= 0xb7))
        return at + 1;
    if (op == 0xa9 || (op >= 0xb8 && op <= 0xbf))
        return at + word;
    if (op >= 0xa0 && op <= 0xa3)
        return at + 4;
    if ((op >= 0x84 && op <= 0x8f) || (op >= 0xd0 && op <= 0xd3) || (op >= 0xd8 && op <= 0xdf) || op == 0xfe)
        return at + modrm_length(next);
    if (op == 0x6b || op == 0x80 || op == 0x83 || op == 0xc0 || op == 0xc1 || op == 0xc6)
        return at + modrm_length(next) + 1;
    if (op == 0x69 || op == 0x81 || op == 0xc7)
        return at + modrm_length(next) + word;
    if (op == 0xf6 || op == 0xf7) { // Only TEST has a value after it.
        unsigned test = (*next >> 3 & 7) < 2;
        return at + modrm_length(next) + (test ? op == 0xf6 ? 1 : word : 0);
    }
    if (op == 0xff) { // Not a jump away, which is its forms 4 and 5.
        unsigned form = *next >> 3 & 7;
        return form == 4 || form == 5 || form == 7 ? 0 : at + modrm_length(next);
    }
    return 0;
}
