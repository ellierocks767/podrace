// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <string.h>

// A sample taken on frame f drives frame f + delay. At most six frames of
// lead, plus one submitted while waiting. Repeat both histories so a lost
// packet needs no special recovery request. The two seats can pick different
// delays. Both read the same delay and the same history for each seat.
// path_id increases monotonically each time the host nominates a path (startup
// or reconnect) so stale packets from an old path cannot revert a new one.
enum {
    MAX_DELAY = 6,
    HISTORY = 16,
    PACKET_MAGIC = 0x32435050,
    PKT_FLAG_RECONNECT = 1,
};
typedef struct {
    uint32_t magic;
    char run[16];
    uint32_t token[2];
    uint32_t sent, echo, last, delay;
    uint32_t path_id, flags;
    uint16_t input[HISTORY];
    uint32_t hash[HISTORY];
} Packet;
_Static_assert(sizeof(Packet) == 148, "Packet layout must stay packed across platforms");

static unsigned choose_delay(unsigned requested, uint32_t rtt) {
    if (requested)
        return requested;
    // One-way transit at 60 Hz, rounded up with a little jitter allowance.
    return rtt >= 180 ? MAX_DELAY : 1 + (rtt * 30 + 150) / 1000;
}

static int fresh_echo(uint32_t echo, uint32_t probe_start, uint32_t now, uint32_t timeout_ms) {
    if (!echo)
        return 0;
    uint32_t elapsed = now - probe_start;
    if (elapsed >= 0x80000000u)
        return 0;
    return (uint32_t)(echo - probe_start) <= elapsed && (uint32_t)(now - echo) < timeout_ms;
}

static int accept_packet(const Packet *p, const Packet *local, const Packet *peer,
                         const uint32_t token[2]) {
    if (p->magic != local->magic || memcmp(p->run, local->run, sizeof(p->run)) ||
        memcmp(p->token, token, sizeof(p->token)) || p->delay > MAX_DELAY ||
        (p->last && !p->delay) || (peer->delay && p->delay != peer->delay) ||
        (p->flags & ~PKT_FLAG_RECONNECT) || p->path_id < peer->path_id ||
        p->last < peer->last || p->last > local->last + local->delay + 1)
        return 0;
    for (int i = 0; i < HISTORY; ++i)
        if (p->input[i] >= 512)
            return 0;
    return 1;
}

static int ready(const Packet *p, uint32_t frame) {
    return p->delay && (frame <= p->delay || frame - p->delay <= p->last);
}

static uint16_t delayed(const Packet *p, uint32_t frame) {
    return frame <= p->delay ? 0 : p->input[(frame - p->delay) % HISTORY];
}
