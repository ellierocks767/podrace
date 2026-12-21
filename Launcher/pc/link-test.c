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

static void prediction(void) {
    Packet local = {.delay = 1, .rollback = 1, .last = 150, .confirmed = 146};
    Packet peer = {.delay = 1, .rollback = 1};
    local.observed = 146;
    peer.last = 146;
    peer.observed = 142;
    assert(lead(&local, &peer) == 0);
    peer.observed = 144;
    assert(lead(&local, &peer) == 2 && lead(&peer, &local) == -2);
    peer.last = peer.observed = 0;
    peer.input[0] = 7;
    assert(!predict(&peer, 2));
    peer.last = 149;
    peer.input[149 % HISTORY] = 32;
    assert(ready(&peer, 150) && delayed(&peer, 150) == 32);
    for (unsigned f = 151; f <= 150 + WINDOW; ++f) {
        assert(!ready(&peer, f) && predict(&peer, f) == 32);
    }
    Packet sent = peer;
    sent.last = 150 + 1 + WINDOW + 1;
    sent.input[150 % HISTORY] = 16;
    assert(accept_packet(&sent, &local, &peer, local.token));
    assert(predict(&sent, 151) == 16 && predict(&peer, 151) == 32);
    ++sent.last;
    assert(!accept_packet(&sent, &local, &peer, local.token));
    sent = peer;
    sent.input[149 % HISTORY] = 0;
    assert(!accept_packet(&sent, &local, &peer, local.token));
    sent = peer;
    sent.confirmed = sent.checked = 147;
    assert(!accept_packet(&sent, &local, &peer, local.token));
    sent.checked = 146;
    assert(accept_packet(&sent, &local, &peer, local.token));
    sent.rollback = 0;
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

static void reconnect_protocol(void) {
    // Fresh echo validation: normal, long blackout, stale pre-probe, and 32-bit wraparound.
    assert(!fresh_echo(0, 1000, 1020, 30000));
    assert(fresh_echo(1000, 1000, 1020, 30000));
    assert(fresh_echo(11500, 1500, 11520, 30000));
    assert(!fresh_echo(1499, 1500, 11520, 30000));
    assert(!fresh_echo(11521, 1500, 11520, 30000));
    assert(!fresh_echo(1000, 1000, 31000, 30000));
    assert(fresh_echo(0x00000010u, 0xfffffff0u, 0x00000020u, 30000));
    assert(!fresh_echo(0xffffffe0u, 0xfffffff0u, 0x00000020u, 30000));

    // Monotonic path_id, reconnect flag, and stalled-frame resume without desync.
    Packet local = {.magic = PACKET_MAGIC, .run = "0123456789abcde", .delay = 2, .last = 100, .path_id = 1};
    Packet peer = {.magic = PACKET_MAGIC, .run = "0123456789abcde", .delay = 2, .last = 98, .path_id = 1};
    const uint32_t key[] = {7, 9};
    memcpy(peer.token, key, sizeof(key));

    Packet probe = peer;
    probe.flags = PKT_FLAG_RECONNECT;
    assert(accept_packet(&probe, &local, &peer, key));
    assert(!can_advance(&local, &probe, 100, 1));
    assert(!can_advance(&probe, &local, 100, 1));
    assert(can_advance(&local, &peer, 100 + WINDOW, 1));
    assert(!can_advance(&local, &peer, 100 + WINDOW + 1, 1));
    assert(!can_advance(&local, &peer, 101, 0));

    // Unknown flags must be rejected.
    probe.flags = 2;
    assert(!accept_packet(&probe, &local, &peer, key));
    probe.flags = 0;

    // Higher path_id advances peer; stale lower path_id is then rejected.
    probe.path_id = 2;
    probe.last = 99;
    probe.input[99 % HISTORY] = 0x12;
    probe.hash[99 % HISTORY] = 0xdeadbeefu;
    assert(accept_packet(&probe, &local, &peer, key));
    peer = probe;
    probe.path_id = 1;
    assert(!accept_packet(&probe, &local, &peer, key));

    // After resuming on path_id = 2, frame 101 consumes frame 99 cleanly.
    assert(!can_advance(&local, &peer, 101, 1));
    local.path_id = 2;
    assert(can_advance(&local, &peer, 101, 0));
    assert(ready(&peer, 101));
    assert(delayed(&peer, 101) == 0x12);
    assert(peer.hash[99 % HISTORY] == 0xdeadbeefu);
}

int main(void) {
    history();
    maximum_lead();
    prediction();
    binding_response();
    reconnect_protocol();
    return 0;
}
