// SPDX-License-Identifier: GPL-2.0-or-later
// Tracks LSW1 PC JP 1.0 room splits, New Game start, Continue and Darth Maul / Vader / ANH run end
// using the exact rules from ellierocks767/autosplitters (lsw1-pc), with fallback on other level
// loads. Pure C with no Windows dependency so replay-test.c tests it natively.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t status;
    uint8_t start;
    uint8_t title;
    uint8_t cutscene;
    uint8_t currscene;
    int32_t level;
    char door[17];
    char levelpath[65];
} SplitSample;

typedef struct {
    uint32_t start_frame;
    uint32_t end_frame;
    int32_t level;
    uint8_t kind;
    uint8_t flags;
    char name[64];
} SplitRecord;

typedef struct {
    int has_prev;
    SplitSample prev;
    uint64_t taken;
    uint32_t podrace_laps;
    uint32_t maul_ww_door_leeway;
    uint32_t maul_ww_path_leeway;
    int maul_room3_split;
    int ruin_inside_split;
    int neg_hangar_split;
    int theed_bd_split;
    int theed_de_split;
    int kamino_10out_split;
    int factory_8out_split;
    int kashyyyk_forest_split;
    int chan_splits[6];
    int saw_new_game;
    int saw_continue;
    int run_ended;
    int active;
    uint32_t active_start;
    int32_t active_level;
    uint8_t active_flags;
    char active_name[64];
    SplitRecord *records;
    uint32_t count;
    uint32_t cap;
} SplitTracker;

void splits_init(SplitTracker *t);
void splits_step(SplitTracker *t, uint32_t frame, const SplitSample *cur);
void splits_finish(SplitTracker *t, uint32_t frame);
// Allocates a PODP_ROOMS payload (caller frees). Returns byte size (0 if no records).
uint32_t splits_encode(const SplitTracker *t, uint8_t **out);
void splits_free(SplitTracker *t);
