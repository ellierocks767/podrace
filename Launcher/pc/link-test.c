// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
#include "lockstep.h"
#include "stun.h"

static void history(void) {
    assert(choose_delay(0, 0) == 1);
    assert(choose_delay(0, 60) == 2);
    assert(choose_delay(0, 500) == 6);
    assert(choose_delay(3, 500) == 3);
    Packet local = {.magic = 1, .run = "0123456789abcde", .delay = 6};
    Packet peer = {0}, sent = local;
    const uint32_t key[] = {123, 456};
    memcpy(sent.token, key, sizeof(key));
    sent.delay = 2;
    assert(accept_packet(&sent, &local, &peer, key));
    ++sent.run[3];
    assert(!accept_packet(&sent, &local, &peer, key));
    --sent.run[3];
    ++sent.token[1];
    assert(!accept_packet(&sent, &local, &peer, key));
    --sent.token[1];
    sent.last = 8;
    assert(!accept_packet(&sent, &local, &peer, key));
    sent.last = 0;
    sent.input[0] = 512;
    assert(!accept_packet(&sent, &local, &peer, key));
    sent.input[0] = 0;
    peer = sent;
    for (unsigned f = 1; f < 1000; ++f) {
        local.last = sent.last = f;
        sent.input[f % HISTORY] = f % 512;
        sent.hash[f % HISTORY] = 3 * f;
        if (!(f % 4)) {
            // Two lost packets must stall the third frame until it arrives.
            assert(!ready(&peer, f));
            assert(accept_packet(&sent, &local, &peer, key));
            Packet old = peer;
            peer = sent;
            assert(!accept_packet(&old, &local, &peer, key));
        } else if ((f % 4) == 1) {
            peer = sent;
        }
        assert(ready(&peer, f));
        assert(delayed(&peer, f) == (f <= 2 ? 0 : (f - 2) % 512));
        if (f > 2)
            assert(peer.hash[(f - 2) % HISTORY] == 3 * (f - 2));
    }
}

// Even with maximum delay on both seats, a peer at the far edge of the
// accepted window must still have the input and hash we're about to use.
static void maximum_lead(void) {
    Packet local = {.last = 24, .delay = MAX_DELAY};
    Packet peer = {.delay = MAX_DELAY};
    Packet sent = peer;
    unsigned needed = local.last - MAX_DELAY;
    assert(!ready(&peer, local.last));
    for (unsigned f = 1; f <= local.last + MAX_DELAY + 1; ++f) {
        sent.last = f;
        sent.input[f % HISTORY] = f;
        sent.hash[f % HISTORY] = f * 11;
    }
    assert(accept_packet(&sent, &local, &peer, local.token));
    assert(ready(&sent, local.last));
    assert(delayed(&sent, local.last) == needed);
    assert(sent.hash[needed % HISTORY] == needed * 11);
    ++sent.last;
    assert(!accept_packet(&sent, &local, &peer, local.token));
}

static void binding_response(void) {
    uint8_t request[20] = {0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42, 0xab};
    uint8_t reply[40] = {1, 1, 0, 20};
    memcpy(reply + 4, request + 4, 16);
    const uint8_t attributes[] = {0x80, 0x22, 0, 1, 42, 0, 0, 0,
                                  0, 0x20, 0, 8, 0, 1, 0x21, 0x13, 0x5e, 0x12, 0xa4, 0x43};
    memcpy(reply + 20, attributes, sizeof(attributes));
    uint32_t ip;
    uint16_t port;
    assert(mapped_address(request, reply, sizeof(reply), &ip, &port));
    assert(!memcmp(&ip, "\x7f\0\0\1", 4) && port == 1);
    assert(!mapped_address(request, reply, 39, &ip, &port));
    ++reply[8];
    assert(!mapped_address(request, reply, sizeof(reply), &ip, &port));
    --reply[8];
    reply[23] = 100;
    assert(!mapped_address(request, reply, sizeof(reply), &ip, &port));
}

int main(void) {
    history();
    maximum_lead();
    binding_response();
    return 0;
}
