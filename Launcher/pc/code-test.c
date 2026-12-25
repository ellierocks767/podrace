// SPDX-License-Identifier: GPL-2.0-or-later
// cc -O2 -Wall -Wextra -Werror Launcher/pc/code-test.c -o code-test && ./code-test [LISTING]
//
// LISTING is optional: lines that start with one instruction's bytes in hex, from a disassembly of the
// whole game, to check every length against the disassembler's.
#undef NDEBUG
#include "code-length.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define LENGTH(...) code_length((const uint8_t[16]){__VA_ARGS__})

int main(int argc, char **argv) {
    assert(LENGTH(0x55) == 1);                                                 // push ebp
    assert(LENGTH(0x8b, 0xec) == 2);                                           // mov ebp, esp
    assert(LENGTH(0x83, 0xec, 0x0c) == 3);                                     // sub esp, 12
    assert(LENGTH(0x81, 0xec, 0x90, 0, 0, 0) == 6);                            // sub esp, 0x90
    assert(LENGTH(0x8b, 0x44, 0x24, 0x34) == 4);                               // mov eax, [esp+0x34]
    assert(LENGTH(0x8b, 0x84, 0x24, 0, 1, 0, 0) == 7);                         // mov eax, [esp+0x100]
    assert(LENGTH(0xa1, 0xa0, 0x9d, 0x78, 0) == 5);                            // mov eax, [0x789da0]
    assert(LENGTH(0x81, 0x3d, 0xd0, 0x32, 0x77, 0, 0xcd, 0xcc, 0xcc, 0xbd) == 10); // cmp [0x7732d0], ...
    assert(LENGTH(0xd9, 0x04, 0x85, 0x20, 0xfc, 0x38, 0x03) == 7);             // fld [eax*4+0x338fc20]
    assert(LENGTH(0x66, 0xb8, 1, 0) == 4 && LENGTH(0x66, 0x8b, 0x78, 0xa) == 4);
    assert(LENGTH(0xf3, 0x0f, 0x10, 0x05, 0, 0, 0x65, 0) == 8);                // movss xmm0, [0x650000]
    assert(LENGTH(0xf7, 0xc1, 1, 0, 0, 0) == 6 && LENGTH(0xf7, 0xd8) == 2);    // test, neg
    assert(LENGTH(0xff, 0x35, 0, 0, 0x65, 0) == 6);                            // push [0x650000]
    // Only where they are.
    assert(!LENGTH(0xe8, 1, 2, 3, 4) && !LENGTH(0xe9, 1, 2, 3, 4) && !LENGTH(0xeb, 1) && !LENGTH(0x74, 1));
    assert(!LENGTH(0x0f, 0x84, 1, 2, 3, 4) && !LENGTH(0xc3) && !LENGTH(0xc2, 4, 0) && !LENGTH(0xcc));
    assert(!LENGTH(0xff, 0x25, 0, 0, 0x65, 0) && !LENGTH(0xff, 0x24, 0x85, 0, 0, 0x65, 0));

    if (argc > 1) {
        FILE *list = fopen(argv[1], "r");
        assert(list);
        char line[64];
        unsigned long checked = 0, wrong = 0, unknown = 0;
        while (fgets(line, sizeof(line), list)) {
            uint8_t code[24] = {0};
            unsigned size = 0, value;
            for (char *at = line; size < 15 && *at != ' ' && sscanf(at, "%2x", &value) == 1; at += 2)
                code[size++] = (uint8_t)value;
            unsigned found = code_length(code);
            ++checked;
            unknown += !found;
            if (found && found != size && wrong++ < 20)
                printf("%u instead of %u: %s", found, size, line);
        }
        fclose(list);
        printf("%lu instructions, %lu not movable or unknown, %lu wrong\n", checked, unknown, wrong);
        fflush(stdout);
        assert(checked && !wrong);
    }
    puts("code ok");
    return 0;
}
