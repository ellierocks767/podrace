// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <string.h>
#include "pad-word.h"
#include "window.h"

// One packet covers both peers' maximum lead, the prediction window and
// the oldest hash still awaiting acknowledgement, even after packet loss.
// path_id increases on each nomination to reject stale paths after reconnect.
enum {
    MAX_DELAY = 6,
    MAX_HOLD = 12,
    HISTORY = 64,
    PACKET_MAGIC = 0x35435050,
    PKT_FLAG_RECONNECT = 1,
};
typedef struct Packet {
    uint32_t magic;
    char run[16];
    uint32_t token[2];
    uint32_t sent, echo, last, delay, hold, rollback, confirmed, checked, observed;
    uint32_t path_id, flags;
    uint16_t input[HISTORY];
    uint32_t hash[HISTORY];
    uint16_t audit[HISTORY];
} Packet;
_Static_assert(sizeof(Packet) == 584, "Packet layout must stay packed across platforms");

static unsigned choose_delay(unsigned requested, uint32_t rtt) {
    if (requested)
        return requested;
    // One-way transit at 60 Hz, rounded up with a little jitter allowance.
    return rtt >= 180 ? MAX_DELAY : 1 + (rtt * 30 + 150) / 1000;
}

// The opening menus, loads and the last step out of a room can't be rewound, so they
// wait for the partner's pads. Give those frames enough extra delay to cover the trip at
// full speed: transit, a quarter frame of jitter and a frame of clock offset.
static unsigned choose_hold(unsigned delay, uint32_t rtt) {
    unsigned hold = rtt >= 360 ? MAX_HOLD : 1 + (rtt * 30 + 1249) / 1000;
    return hold < delay ? delay : hold > MAX_HOLD ? MAX_HOLD : hold;
}

// The pad a seat consumes on a frame; 0 is a neutral pad before its first one.
// Entering a held stretch keeps the last pad until the longer delay catches up,
// so a press is never consumed twice (Start would close the menu it opened).
static uint32_t pad_index(const Packet *p, uint32_t previous, uint32_t frame, int held) {
    uint32_t delay = held ? p->hold : p->delay;
    uint32_t index = frame > delay ? frame - delay : 0;
    return index > previous ? index : previous;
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
        p->hold < p->delay || p->hold > MAX_HOLD || (peer->delay && p->hold != peer->hold) ||
        (peer->delay && p->rollback != peer->rollback) || p->confirmed > p->last ||
        p->confirmed < peer->confirmed || p->confirmed > local->last + local->hold + 1 ||
        p->checked > p->confirmed || p->checked > local->confirmed || p->checked < peer->checked ||
        p->observed > local->last || p->observed < peer->observed || p->last < peer->last ||
        p->last > local->last + local->hold + 1 + (local->rollback && p->rollback ? WINDOW : 0))
        return 0;
    for (int i = 0; i < HISTORY; ++i)
        if (!pad_valid(p->input[i]))
            return 0;
    // Already submitted pad samples cannot change, even on retransmission.
    for (unsigned age = p->last - peer->last; age < HISTORY && age < p->last; ++age) {
        unsigned i = (p->last - age) % HISTORY;
        if (p->input[i] != peer->input[i])
            return 0;
    }
    return 1;
}

// These take a pad_index(), not a frame.
static int ready(const Packet *p, uint32_t index) {
    return p->delay && index <= p->last;
}

// Probes can carry newer pads before the host has nominated a return path.
// Keep the game stalled until both seats have acknowledged that path.
static int can_advance(const Packet *local, const Packet *peer, uint32_t index, int predict_ok) {
    if (((local->flags | peer->flags) & PKT_FLAG_RECONNECT) || local->path_id != peer->path_id)
        return 0;
    return ready(peer, index) ||
           (predict_ok && peer->delay && index <= peer->last + WINDOW);
}

// Leaving a held stretch skips the pads the shorter delay jumps over. Their
// buttons still count, so a short tap there isn't lost; directions don't.
static uint16_t pad_at(const Packet *p, uint32_t previous, uint32_t index) {
    uint16_t mask = index ? p->input[index % HISTORY] : 0;
    for (uint32_t i = previous + 1; i < index; ++i)
        mask |= p->input[i % HISTORY] & PAD_BUTTONS;
    return mask;
}

static uint16_t predict(const Packet *p, uint32_t previous, uint32_t index) {
    return ready(p, index) ? pad_at(p, previous, index) : pad_at(p, p->last, p->last);
}

// Compare how many pads each seat was ahead at submission, without assuming
// synchronized clocks. Equal network transit cancels in the difference.
static int lead(const Packet *local, const Packet *peer) {
    return (int)(local->last - local->observed) - (int)(peer->last - peer->observed);
}
