// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <string.h>

static unsigned big16(const uint8_t *p) {
    return p[0] * 256u + p[1];
}

// RFC 5389 Binding success response. Require the cookie, transaction ID and
// complete padded attributes before using an IPv4 XOR-MAPPED-ADDRESS.
static int mapped_address(const uint8_t request[20], const uint8_t *reply, unsigned size,
                          uint32_t *address, uint16_t *port) {
    if (size < 20 || big16(reply) != 0x101 || big16(reply + 2) != size - 20 ||
        memcmp(request + 4, reply + 4, 16))
        return 0;
    for (unsigned i = 20; i + 4 <= size;) {
        unsigned length = big16(reply + i + 2);
        unsigned next = i + 4 + ((length + 3) & ~3u);
        if (next > size)
            return 0;
        if (big16(reply + i) == 0x20 && length == 8 && reply[i + 5] == 1) {
            uint8_t decoded[4];
            for (int j = 0; j < 4; ++j)
                decoded[j] = reply[i + 8 + j] ^ request[4 + j];
            memcpy(address, decoded, 4);
            *port = big16(reply + i + 6) ^ 0x2112;
            return *port != 0;
        }
        i = next;
    }
    return 0;
}
