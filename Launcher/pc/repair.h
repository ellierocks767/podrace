// SPDX-License-Identifier: GPL-2.0-or-later
// Repairs a desync during play: the guest takes the host's memory for one confirmed frame, then
// replays its way back to the present on both players' real pads.
#pragma once
#include <stdint.h>
#include <windows.h>
#include "replay-format.h"

struct Packet;

// link.c's side of it. Set once, before the network thread starts.
typedef struct {
    CRITICAL_SECTION *lock;
    struct Packet *local, *peer;
    unsigned seat;
    unsigned *live, *cursor, *confirmed, *first;
    uint32_t (*indices)[2], *hashes;
    uint16_t *audits;
    int **step_flag;
    uint32_t (*state_hash)(unsigned frame);
    const uint32_t *(*state)(unsigned frame); // The words that hash covers.
    uint16_t (*audit)(unsigned frame);
    BOOL (*pads_ready)(uint32_t index);   // Whether this pad of the partner's is in.
    void (*replaying)(unsigned frame);    // Just before the game's memory goes back to frame.
} RepairLink;
void repair_init(const RepairLink *link);

// Network thread, holding the lock. TRUE for a repair's packet, whether it was any use or not.
BOOL repair_receive(const void *packet, unsigned size, const uint32_t token[2]);
// Writes the next packet that may leave now and returns its size, or 0.
unsigned repair_poll(void *packet, double now, int ping);
BOOL repair_busy(void);

// Game thread, holding the lock. The confirmed hashes differ at this frame.
enum { REPAIR_KNOWN, REPAIR_STARTED, REPAIR_IMPOSSIBLE };
int repair_mismatch(unsigned frame);
void repair_drift(unsigned frame);
// TRUE while a difference from before this room is still to be repaired.
BOOL repair_owed(unsigned frame);
// Game thread, just before a room loads: the same random numbers for both, if the games differ. TRUE
// if it set them.
BOOL repair_reseed(unsigned frame);
// The value seed I takes when the game reseeds for a repair on FRAME.
uint32_t repair_seed(unsigned frame, unsigned i);

// Game thread. At the start of a live step: TRUE when the game went back to a repaired frame.
BOOL repair_step(void);
BOOL repair_enabled(void);
BOOL repair_active(void);
// TRUE while the guest waits for the host's image, so it has to be at the start of a step.
BOOL repair_pending(void);
// TRUE once when a repair that had started was given up. The games stay apart.
BOOL repair_gave_up(void);
// Testing only.
void repair_diverge(unsigned frame);
void repair_test_dump(unsigned confirmed);

// From snapshot.c: a history starts, a page is about to change, and Direct3D replaced an object.
void repair_history(unsigned frame);
void repair_touch(unsigned page, const BYTE *before);
void repair_device_word(unsigned page, unsigned word, DWORD before, DWORD now);

unsigned repair_count(void);
// What the player sees in place of the ping, or NULL. Fits in 16 bytes.
const char *repair_notice(int ping);

// For a replay's states, which hold the game's memory as its changes since the room began.
void repair_alone(void);    // Outside co-op, before the first snapshot.
unsigned state_base(void);  // The frame the room began at, or 0.
// Of a kept frame. The caller frees the data.
BOOL state_build(unsigned frame, uint32_t reason, uint32_t level, uint32_t hash, uint8_t **data,
                 uint32_t *size);
// The frame saved last becomes that state. FALSE, with the reason, before anything has changed.
BOOL state_apply(const StateHead *head, const uint8_t *data, const char **why);
// Names the words of a state that differ.
void repair_cause_text(uint32_t mask, char *out, unsigned size);
