// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <string.h>
#include "window.h"

// One packet covers both peers' maximum lead, the prediction window and
// the oldest hash still awaiting acknowledgement, even after packet loss.
// path_id increases on each nomination to reject stale paths after reconnect.
enum {
    MAX_DELAY = 6,
    HISTORY = 64,
    PACKET_MAGIC = 0x33435050,
    PKT_FLAG_RECONNECT = 1,
};
typedef struct {
    uint32_t magic;
    char run[16];
    uint32_t token[2];
    uint32_t sent, echo, last, delay, rollback, confirmed, checked, observed;
    uint32_t path_id, flags;
    uint16_t input[HISTORY];
    uint32_t hash[HISTORY];
} Packet;
_Static_assert(sizeof(Packet) == 452, "Packet layout must stay packed across platforms");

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
        (p->flags & ~PKT_FLAG_RECONNECT) || p->path_id < peer->path_id ||
        (p->last && !p->delay) || (peer->delay && p->delay != peer->delay) || p->rollback > 1 ||
        (peer->delay && p->rollback != peer->rollback) || p->confirmed > p->last ||
        p->confirmed < peer->confirmed || p->confirmed > local->last + local->delay + 1 ||
        p->checked > p->confirmed || p->checked > local->confirmed || p->checked < peer->checked ||
        p->observed > local->last || p->observed < peer->observed || p->last < peer->last ||
        p->last > local->last + local->delay + 1 + (local->rollback && p->rollback ? WINDOW : 0))
        return 0;
    for (int i = 0; i < HISTORY; ++i)
        if (p->input[i] >= 512)
            return 0;
    // Already submitted pad samples cannot change, even on retransmission.
    for (unsigned age = p->last - peer->last; age < HISTORY && age < p->last; ++age) {
        unsigned i = (p->last - age) % HISTORY;
        if (p->input[i] != peer->input[i])
            return 0;
    }
    return 1;
}

static int ready(const Packet *p, uint32_t frame) {
    return p->delay && (frame <= p->delay || frame - p->delay <= p->last);
}

// Probes can carry newer pads before the host has nominated a return path.
// Keep the game stalled until both seats have acknowledged that path.
static int can_advance(const Packet *local, const Packet *peer, uint32_t frame, int predict_ok) {
    if (((local->flags | peer->flags) & PKT_FLAG_RECONNECT) || local->path_id != peer->path_id)
        return 0;
    return ready(peer, frame) ||
           (predict_ok && peer->delay && frame <= peer->last + peer->delay + WINDOW);
}

static uint16_t delayed(const Packet *p, uint32_t frame) {
    return frame <= p->delay ? 0 : p->input[(frame - p->delay) % HISTORY];
}

static uint16_t predict(const Packet *p, uint32_t frame) {
    if (ready(p, frame))
        return delayed(p, frame);
    return p->last ? p->input[p->last % HISTORY] : 0;
}

// Compare how many pads each seat was ahead at submission, without assuming
// synchronized clocks. Equal network transit cancels in the difference.
static int lead(const Packet *local, const Packet *peer) {
    return (int)(local->last - local->observed) - (int)(peer->last - peer->observed);
}
