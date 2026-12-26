// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
#include "connect.h"
#include "lockstep.h"
#include "stun.h"

static void history(void) {
    assert(choose_delay(0, 0) == 1);
    assert(choose_delay(0, 60) == 2);
    assert(choose_delay(0, 500) == 6);
    assert(choose_delay(3, 500) == 3);
    Packet local = {.magic = 1, .run = "0123456789abcde", .delay = 6, .hold = 6};
    Packet peer = {0}, sent = local;
    const uint32_t key[] = {123, 456};
    memcpy(sent.token, key, sizeof(key));
    sent.delay = sent.hold = 2;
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
    sent.input[0] = 0xfe0f; // Past the stick's grid.
    assert(!accept_packet(&sent, &local, &peer, key));
    sent.input[0] = 0;
    peer = sent;
    for (unsigned f = 1; f < 1000; ++f) {
        local.last = sent.last = f;
        sent.input[f % HISTORY] = f % 512;
        sent.hash[f % HISTORY] = 3 * f;
        if (!(f % 4)) {
            // Two lost packets must stall the third frame until it arrives.
            assert(!ready(&peer, f - 2));
            assert(accept_packet(&sent, &local, &peer, key));
            Packet old = peer;
            peer = sent;
            assert(!accept_packet(&old, &local, &peer, key));
        } else if ((f % 4) == 1) {
            peer = sent;
        }
        uint32_t index = pad_index(&peer, 0, f, 0);
        assert(ready(&peer, index));
        assert(pad_at(&peer, index, index) == (f <= 2 ? 0 : (f - 2) % 512));
        if (f > 2)
            assert(peer.hash[(f - 2) % HISTORY] == 3 * (f - 2));
    }
}

// Even with maximum delay on both seats, a peer at the far edge of the
// accepted window must still have the input and hash we're about to use.
static void maximum_lead(void) {
    Packet local = {.last = 24, .delay = MAX_DELAY, .hold = MAX_HOLD};
    Packet peer = {.delay = MAX_DELAY, .hold = MAX_HOLD};
    Packet sent = peer;
    unsigned needed = pad_index(&peer, 0, local.last, 1);
    assert(needed == local.last - MAX_HOLD);
    assert(!ready(&peer, needed));
    for (unsigned f = 1; f <= local.last + MAX_HOLD + 1; ++f) {
        sent.last = f;
        sent.input[f % HISTORY] = f;
        sent.hash[f % HISTORY] = f * 11;
    }
    assert(accept_packet(&sent, &local, &peer, local.token));
    assert(ready(&sent, needed));
    assert(pad_at(&sent, needed, needed) == needed);
    assert(sent.hash[needed % HISTORY] == needed * 11);
    ++sent.last;
    assert(!accept_packet(&sent, &local, &peer, local.token));
    sent = peer;
    sent.hold = MAX_HOLD + 1;
    assert(!accept_packet(&sent, &local, &peer, local.token));
    sent.hold = MAX_DELAY - 1;
    assert(!accept_packet(&sent, &local, &peer, local.token));
}

static void prediction(void) {
    Packet local = {.delay = 1, .hold = 1, .rollback = 1, .last = 150, .confirmed = 146};
    Packet peer = {.delay = 1, .hold = 1, .rollback = 1};
    local.observed = 146;
    peer.last = 146;
    peer.observed = 142;
    assert(lead(&local, &peer) == 0);
    peer.observed = 144;
    assert(lead(&local, &peer) == 2 && lead(&peer, &local) == -2);
    peer.last = peer.observed = 0;
    peer.input[0] = 7;
    assert(!predict(&peer, 0, 1));
    peer.last = 149;
    peer.input[149 % HISTORY] = 32;
    assert(ready(&peer, 149) && predict(&peer, 148, 149) == 32);
    for (unsigned i = 150; i <= 149 + WINDOW; ++i)
        assert(!ready(&peer, i) && predict(&peer, i - 1, i) == 32);
    Packet sent = peer;
    sent.last = 150 + 1 + WINDOW + 1;
    sent.input[150 % HISTORY] = 16;
    assert(accept_packet(&sent, &local, &peer, local.token));
    assert(predict(&sent, 149, 150) == 16 && predict(&peer, 149, 150) == 32);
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

// Menus and room changes run at the longer delay, play at the shorter one.
static void held_stretch(void) {
    assert(choose_hold(1, 0) == 2 && choose_hold(1, 20) == 2);
    assert(choose_hold(1, 60) == 4 && choose_hold(1, 120) == 5);
    assert(choose_hold(3, 0) == 3 && choose_hold(1, 5000) == MAX_HOLD);
    Packet p = {.delay = 1, .hold = 5, .last = 63};
    p.input[24] = 0x101 | PAD_LEFT; // A tap and a direction, right where the delay shortens.
    uint32_t index = 0, starts = 0;
    for (unsigned f = 1; f <= 40; ++f) {
        int held = f >= 11 && f <= 25;
        uint32_t previous = index;
        index = pad_index(&p, previous, f, held);
        assert(index >= previous);
        if (f <= 10)
            assert(index == f - 1);
        else if (f <= 14)
            assert(index == 9); // Keep the last pad until the delay grows.
        else if (held)
            assert(index == f - 5);
        else
            assert(index == f - 1);
        PadWord mask = pad_at(&p, previous, index);
        assert(!(mask & 1));
        starts += mask == (0x100 | PAD_LEFT);
    }
    assert(starts == 1);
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
    Packet local = {.magic = PACKET_MAGIC, .run = "0123456789abcde", .delay = 2, .hold = 2, .last = 100, .path_id = 1};
    Packet peer = {.magic = PACKET_MAGIC, .run = "0123456789abcde", .delay = 2, .hold = 2, .last = 98, .path_id = 1};
    const uint32_t key[] = {7, 9};
    memcpy(peer.token, key, sizeof(key));

    Packet probe = peer;
    probe.flags = PKT_FLAG_RECONNECT;
    assert(accept_packet(&probe, &local, &peer, key));
    assert(!can_advance(&local, &probe, 98, 1));
    assert(!can_advance(&probe, &local, 98, 1));
    assert(can_advance(&local, &peer, 98 + WINDOW, 1));
    assert(!can_advance(&local, &peer, 98 + WINDOW + 1, 1));
    assert(!can_advance(&local, &peer, 99, 0));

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
    assert(!can_advance(&local, &peer, 99, 1));
    local.path_id = 2;
    assert(can_advance(&local, &peer, 99, 0));
    assert(ready(&peer, 99));
    assert(pad_at(&peer, 98, 99) == 0x12);
    assert(peer.hash[99 % HISTORY] == 0xdeadbeefu);
}

static void connect_reasons(void) {
    // Only addresses that name a network.
    static const uint32_t private_ips[] = {0x0a000001, 0x7f000001, 0x64400001, 0x647fffff, 0xa9fe0101,
                                           0xac100001, 0xac1fffff, 0xc0a80101, 0xe0000001, 0};
    static const uint32_t public_ips[] = {0x08080808, 0x643fffff, 0x64800000, 0xac0fffff, 0xac200000,
                                          0xc0a90001, 0xcb007101};
    for (unsigned i = 0; i < sizeof(private_ips) / sizeof(*private_ips); ++i)
        assert(!public_ip(private_ips[i]));
    for (unsigned i = 0; i < sizeof(public_ips) / sizeof(*public_ips); ++i)
        assert(public_ip(public_ips[i]));

    const Address steady[] = {{0xcb007101, 5000}}, varies[] = {{0xcb007101, 5000}, {0xcb007101, 5001}};
    const Address far[] = {{0xc0a80105, 4000}, {0xc6336401, 6000}};
    // Two adapters' private ports, and one port on two addresses, say nothing about the router.
    const Address far_varies[] = {{0xc0a80105, 4000}, {0xc6336401, 6000}, {0xc6336401, 6001}};
    const Address lan[] = {{0xc0a80105, 4000}, {0xc0a80105, 4001}, {0xcb007101, 6000}};
    assert(!port_varies(steady, 1) && port_varies(varies, 2) && !port_varies(far, 2) && !port_varies(lan, 3));

    const struct {
        Attempt attempt;
        const char *says;
    } cases[] = {
        {{0, 0, 0, steady, NULL, 1, 0}, "hasn't started"},
        {{1, 1, 0, steady, far, 1, 2}, "yours can't reach theirs"},
        {{1, 1, 1, steady, far, 1, 2}, "too poor"},
        {{1, 0, 0, NULL, far, 0, 2}, "Your firewall, VPN"},
        {{1, 0, 0, steady, lan, 1, 3}, "same network"},
        {{1, 0, 0, varies, far_varies, 2, 3}, "Neither of your networks"},
        {{1, 0, 0, varies, far, 2, 2}, "Your network makes"},
        {{1, 0, 0, steady, far_varies, 1, 3}, "Your partner's network makes"},
        {{1, 0, 0, steady, far, 1, 2}, "Nothing from your partner"},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        const char *reason = connect_problem(&cases[i].attempt);
        assert(strstr(reason, cases[i].says));
        // It goes into JSON as it is, and the launcher ends the sentence.
        assert(!strpbrk(reason, "\"\\\n") && reason[strlen(reason) - 1] != '.' && strlen(reason) < 300);
    }
}

int main(void) {
    connect_reasons();
    history();
    maximum_lead();
    prediction();
    held_stretch();
    binding_response();
    reconnect_protocol();
    return 0;
}
