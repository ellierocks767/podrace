// SPDX-License-Identifier: GPL-2.0-or-later
// Always-on, fixed-size run statistics (startup info, 60 s checkpoints, final summary).
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Piecewise-linear histogram covering [0, 10000) ms + overflow with zero heap allocation:
//   [0, 20) ms      @ 0.1 ms  (200 buckets)
//   [20, 60) ms     @ 0.5 ms  (80 buckets)
//   [60, 200) ms    @ 2.0 ms  (70 buckets)
//   [200, 1000) ms  @ 10.0 ms (80 buckets)
//   [1000, 10000)ms @ 100.0ms (90 buckets)
//   [10000, +inf)ms overflow  (1 bucket)
enum {
    STATS_HIST_B0 = 200,
    STATS_HIST_B1 = 80,
    STATS_HIST_B2 = 70,
    STATS_HIST_B3 = 80,
    STATS_HIST_B4 = 90,
    STATS_HIST_OVERFLOW = STATS_HIST_B0 + STATS_HIST_B1 + STATS_HIST_B2 + STATS_HIST_B3 + STATS_HIST_B4,
    STATS_HIST_BUCKETS = STATS_HIST_OVERFLOW + 1,
};

typedef struct {
    uint32_t buckets[STATS_HIST_BUCKETS];
    uint64_t count;
    double sum;
    double min_val;
    double max_val;
} StatsHist;

static inline void stats_hist_reset(StatsHist *h) {
    for (unsigned i = 0; i < STATS_HIST_BUCKETS; ++i)
        h->buckets[i] = 0;
    h->count = 0;
    h->sum = 0.0;
    h->min_val = 0.0;
    h->max_val = 0.0;
}

static inline unsigned stats_hist_bucket(double ms) {
    if (ms < 0.0)
        ms = 0.0;
    if (ms < 20.0) {
        unsigned idx = (unsigned)(ms * 10.0);
        return idx < STATS_HIST_B0 ? idx : STATS_HIST_B0 - 1;
    }
    if (ms < 60.0) {
        unsigned idx = STATS_HIST_B0 + (unsigned)((ms - 20.0) * 2.0);
        unsigned end = STATS_HIST_B0 + STATS_HIST_B1;
        return idx < end ? idx : end - 1;
    }
    if (ms < 200.0) {
        unsigned base = STATS_HIST_B0 + STATS_HIST_B1;
        unsigned idx = base + (unsigned)((ms - 60.0) * 0.5);
        unsigned end = base + STATS_HIST_B2;
        return idx < end ? idx : end - 1;
    }
    if (ms < 1000.0) {
        unsigned base = STATS_HIST_B0 + STATS_HIST_B1 + STATS_HIST_B2;
        unsigned idx = base + (unsigned)((ms - 200.0) * 0.1);
        unsigned end = base + STATS_HIST_B3;
        return idx < end ? idx : end - 1;
    }
    if (ms < 10000.0) {
        unsigned base = STATS_HIST_B0 + STATS_HIST_B1 + STATS_HIST_B2 + STATS_HIST_B3;
        unsigned idx = base + (unsigned)((ms - 1000.0) * 0.01);
        return idx < STATS_HIST_OVERFLOW ? idx : STATS_HIST_OVERFLOW - 1;
    }
    return STATS_HIST_OVERFLOW;
}

static inline void stats_hist_bucket_bounds(unsigned idx, double *lo, double *hi) {
    if (idx < STATS_HIST_B0) {
        *lo = (double)idx * 0.1;
        *hi = (double)(idx + 1) * 0.1;
        return;
    }
    idx -= STATS_HIST_B0;
    if (idx < STATS_HIST_B1) {
        *lo = 20.0 + (double)idx * 0.5;
        *hi = 20.0 + (double)(idx + 1) * 0.5;
        return;
    }
    idx -= STATS_HIST_B1;
    if (idx < STATS_HIST_B2) {
        *lo = 60.0 + (double)idx * 2.0;
        *hi = 60.0 + (double)(idx + 1) * 2.0;
        return;
    }
    idx -= STATS_HIST_B2;
    if (idx < STATS_HIST_B3) {
        *lo = 200.0 + (double)idx * 10.0;
        *hi = 200.0 + (double)(idx + 1) * 10.0;
        return;
    }
    idx -= STATS_HIST_B3;
    if (idx < STATS_HIST_B4) {
        *lo = 1000.0 + (double)idx * 100.0;
        *hi = 1000.0 + (double)(idx + 1) * 100.0;
        return;
    }
    *lo = 10000.0;
    *hi = 10000.0;
}

static inline void stats_hist_add(StatsHist *h, double ms) {
    if (isnan(ms) || isinf(ms))
        return;
    if (ms < 0.0)
        ms = 0.0;
    unsigned idx = stats_hist_bucket(ms);
    if (h->buckets[idx] < UINT32_MAX)
        ++h->buckets[idx];
    if (h->count == 0) {
        h->min_val = ms;
        h->max_val = ms;
    } else {
        if (ms < h->min_val)
            h->min_val = ms;
        if (ms > h->max_val)
            h->max_val = ms;
    }
    ++h->count;
    h->sum += ms;
}

static inline double stats_hist_mean(const StatsHist *h) {
    return h->count ? (h->sum / (double)h->count) : 0.0;
}

static inline double stats_hist_percentile(const StatsHist *h, double q) {
    if (h->count == 0)
        return 0.0;
    if (q <= 0.0)
        return h->min_val;
    if (q >= 1.0)
        return h->max_val;
    uint64_t target = (uint64_t)ceil(q * (double)h->count);
    if (target < 1)
        target = 1;
    if (target > h->count)
        target = h->count;
    uint64_t cum = 0;
    for (unsigned i = 0; i < STATS_HIST_BUCKETS; ++i) {
        uint32_t c = h->buckets[i];
        if (!c)
            continue;
        if (cum + c >= target) {
            if (i == STATS_HIST_OVERFLOW)
                return h->max_val;
            double lo, hi;
            stats_hist_bucket_bounds(i, &lo, &hi);
            double frac = ((double)(target - cum) - 0.5) / (double)c;
            double val = lo + frac * (hi - lo);
            if (val < h->min_val)
                val = h->min_val;
            if (val > h->max_val)
                val = h->max_val;
            return val;
        }
        cum += c;
    }
    return h->max_val;
}

static inline void stats_hist_merge(StatsHist *dst, const StatsHist *src) {
    if (src->count == 0)
        return;
    for (unsigned i = 0; i < STATS_HIST_BUCKETS; ++i) {
        uint64_t sum = (uint64_t)dst->buckets[i] + (uint64_t)src->buckets[i];
        dst->buckets[i] = sum > UINT32_MAX ? UINT32_MAX : (uint32_t)sum;
    }
    if (dst->count == 0) {
        dst->min_val = src->min_val;
        dst->max_val = src->max_val;
    } else {
        if (src->min_val < dst->min_val)
            dst->min_val = src->min_val;
        if (src->max_val > dst->max_val)
            dst->max_val = src->max_val;
    }
    dst->count += src->count;
    dst->sum += src->sum;
}

// Present interval spike counters split into pure gameplay vs menu/cutscene/load.
typedef struct {
    uint64_t play_gt25;
    uint64_t play_gt50;
    uint64_t other_gt25;
    uint64_t other_gt50;
} StatsSpikes;

static inline void stats_spikes_add(StatsSpikes *s, double interval_ms, bool prev_gameplay,
                                    bool cur_gameplay) {
    if (!(interval_ms > 25.0))
        return;
    if (prev_gameplay && cur_gameplay) {
        ++s->play_gt25;
        if (interval_ms > 50.0)
            ++s->play_gt50;
    } else {
        ++s->other_gt25;
        if (interval_ms > 50.0)
            ++s->other_gt50;
    }
}

enum { STATS_WORST_PICTURES = 4 };
#define STATS_LATE_PICTURE_MS (1000.0 / 60.0 + 1.0)
#define STATS_WAKE_MISS_MS 0.1

typedef enum {
    GPU_NO_TARGET,
    GPU_READY_BY_RELEASE,
    GPU_PENDING_AT_RELEASE,
    GPU_MARKER_AFTER_RELEASE,
    GPU_RELEASE_UNKNOWN,
    GPU_RELEASE_STATES
} StatsGpuRelease;

typedef struct {
    uint64_t picture;
    double at_ms, interval_ms, between_ms, game_ms, copy_ms, hold_ms, present_ms;
    double step_wait_late_ms, step_late_ms, hold_wait_late_ms, hold_late_ms;
} StatsPicture;

typedef struct {
    uint64_t late, step_wake_miss, hold_wake_miss;
    StatsPicture worst[STATS_WORST_PICTURES];
} StatsPictures;

static inline void stats_picture_add(StatsPictures *s, const StatsPicture *p) {
    if (p->step_late_ms > STATS_WAKE_MISS_MS)
        ++s->step_wake_miss;
    if (p->hold_late_ms > STATS_WAKE_MISS_MS)
        ++s->hold_wake_miss;
    if (p->interval_ms <= STATS_LATE_PICTURE_MS)
        return;
    ++s->late;
    for (unsigned i = 0; i < STATS_WORST_PICTURES; ++i) {
        if (p->interval_ms <= s->worst[i].interval_ms)
            continue;
        for (unsigned j = STATS_WORST_PICTURES - 1; j > i; --j)
            s->worst[j] = s->worst[j - 1];
        s->worst[i] = *p;
        break;
    }
}

// QPC and D3D9 GPU timestamps have independent origins. A ready query proves the marker
// finished by the end of GetData. A pending query can still be waiting in the driver/runtime.
static inline StatsGpuRelease stats_gpu_release(double target, double issued, double probe_start,
                                                double probe_end, bool ready, bool pending) {
    if (target <= 0.0)
        return GPU_NO_TARGET;
    if (issued > target)
        return GPU_MARKER_AFTER_RELEASE;
    if (ready && probe_end <= target)
        return GPU_READY_BY_RELEASE;
    if (pending && probe_start >= target)
        return GPU_PENDING_AT_RELEASE;
    return GPU_RELEASE_UNKNOWN;
}

static inline double stats_gpu_elapsed_ms(uint64_t start, uint64_t end, uint64_t hz, bool disjoint) {
    return disjoint || !hz || end < start ? -1.0 : (double)(end - start) * 1000.0 / (double)hz;
}

// The first GPU marker can't execute before the CPU submits it. This gives a lower bound
// on when the last marker finished, even without a shared CPU/GPU clock origin.
static inline bool stats_gpu_finished_late(double deadline, double start_submit, double end_submit, double ms) {
    return deadline > 0.0 && fmax(end_submit, start_submit + ms) > deadline;
}

// Measure the visible transition envelope. It includes fades and any loading
// screens. A menu or a pause that returns to the same room is not a transition.
typedef struct {
    bool valid;
    int room;
    double last_ready_ms;
    double wait_total_ms;
} StatsRoom;

static inline bool stats_room_ready(StatsRoom *r, int room, bool ready, double now_ms,
                                    double wait_total_ms, bool continuous) {
    if (!continuous)
        r->valid = false;
    if (!ready || room < 0)
        return false;
    bool changed = r->valid && room != r->room;
    *r = (StatsRoom){true, room, now_ms, wait_total_ms};
    return changed;
}

// Estimated packet loss from gaps in the peer's monotonic per-frame sequence (`Packet.last`).
typedef struct {
    uint64_t expected;
    uint64_t missed;
} StatsPacketLoss;

static inline void stats_loss_add(StatsPacketLoss *l, uint32_t prev_last, uint32_t cur_last,
                                  uint32_t prev_path, uint32_t cur_path) {
    if (prev_path != cur_path || prev_last == 0 || cur_last <= prev_last)
        return;
    uint32_t delta = cur_last - prev_last;
    l->expected += delta;
    l->missed += delta - 1;
}

static inline double stats_loss_percent(const StatsPacketLoss *l) {
    return l->expected ? (100.0 * (double)l->missed / (double)l->expected) : 0.0;
}

#ifdef _WIN32
#include <windows.h>

void stats_init(BOOL linked, BOOL replay_mode);
void stats_hook_exit(void);
void stats_log_startup(const char *gpu, UINT width, UINT height, UINT refresh_hz, const char *mode,
                       BOOL vblank_on);
void stats_step_begin(void);
void stats_step_end(double now_ms);
BOOL stats_record_present(double now_ms, double interval_ms, BOOL has_interval,
                          double sample_to_present_ms, BOOL has_sample, StatsPicture *picture,
                          const StatsGpuRelease *gpu_release);
void stats_record_gpu(double ms, BOOL has_target, BOOL finished_late);
void stats_gpu_error(const char *stage, long error);
void stats_record_catchup(double now_ms);
void stats_record_drop(double now_ms);
void stats_record_focus(BOOL active);
void stats_maybe_report(double now_ms);
void stats_record_rtt(double rtt_ms);
void stats_record_packet(uint32_t prev_last, uint32_t cur_last, uint32_t prev_path,
                         uint32_t cur_path);
void stats_record_delay(unsigned delay, unsigned hold, BOOL rollback);
void stats_record_fallback(void);
void stats_record_rollback(unsigned steps, double replay_ms);
void stats_wait_begin(double now_ms);
void stats_wait_end(double now_ms);
void stats_record_reconnect(void);
void stats_record_desync(unsigned frame);
BOOL stats_record_drift(unsigned frame); // TRUE the first time that frame's audit group differs.
void stats_finish(const char *reason);
#endif
