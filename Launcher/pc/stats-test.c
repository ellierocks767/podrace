// SPDX-License-Identifier: GPL-2.0-or-later
// Native unit tests for the fixed-size histogram, percentile math, spike classification,
// and packet loss estimation in stats.h.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "stats.h"

static void test_empty_and_single(void) {
    StatsHist h;
    stats_hist_reset(&h);
    assert(h.count == 0);
    assert(stats_hist_mean(&h) == 0.0);
    assert(stats_hist_percentile(&h, 0.50) == 0.0);
    assert(stats_hist_percentile(&h, 0.95) == 0.0);
    assert(stats_hist_percentile(&h, 0.99) == 0.0);

    // Invalid inputs are ignored; negative clamps to 0.
    stats_hist_add(&h, NAN);
    stats_hist_add(&h, INFINITY);
    stats_hist_add(&h, -INFINITY);
    assert(h.count == 0);

    stats_hist_add(&h, -5.0);
    assert(h.count == 1);
    assert(h.min_val == 0.0 && h.max_val == 0.0);
    assert(stats_hist_percentile(&h, 0.50) == 0.0);
    assert(stats_hist_percentile(&h, 0.99) == 0.0);

    stats_hist_reset(&h);
    stats_hist_add(&h, 16.67);
    assert(h.count == 1);
    assert(fabs(stats_hist_percentile(&h, 0.50) - 16.67) < 1e-9);
    assert(fabs(stats_hist_percentile(&h, 0.95) - 16.67) < 1e-9);
    assert(fabs(stats_hist_percentile(&h, 0.99) - 16.67) < 1e-9);
    assert(fabs(stats_hist_mean(&h) - 16.67) < 1e-9);
}

static void test_bucket_boundaries(void) {
    // Check monotonicity and continuity across all five bands and overflow.
    const double probes[] = {0.0,   0.05,   0.1,    19.99,  20.0,   20.49,  59.99,  60.0,
                             61.99, 199.99, 200.0,  209.99, 999.99, 1000.0, 9999.9, 10000.0,
                             25000.0};
    unsigned prev = 0;
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); ++i) {
        unsigned b = stats_hist_bucket(probes[i]);
        assert(b < STATS_HIST_BUCKETS);
        assert(b >= prev);
        prev = b;
        double lo, hi;
        stats_hist_bucket_bounds(b, &lo, &hi);
        if (b < STATS_HIST_OVERFLOW) {
            assert(probes[i] >= lo - 1e-9 && probes[i] <= hi + 1e-9);
        } else {
            assert(probes[i] >= 10000.0);
        }
    }
    assert(stats_hist_bucket(10000.0) == STATS_HIST_OVERFLOW);
    assert(stats_hist_bucket(25000.0) == STATS_HIST_OVERFLOW);
}

static void test_uniform_and_bimodal_percentiles(void) {
    // Uniform 0..100 ms: p50 ~ 50, p95 ~ 95, p99 ~ 99.
    StatsHist h;
    stats_hist_reset(&h);
    for (int i = 0; i < 10000; ++i)
        stats_hist_add(&h, (double)i * 0.01);
    double p50 = stats_hist_percentile(&h, 0.50);
    double p95 = stats_hist_percentile(&h, 0.95);
    double p99 = stats_hist_percentile(&h, 0.99);
    assert(fabs(p50 - 50.0) < 0.6);
    assert(fabs(p95 - 95.0) < 2.0);
    assert(fabs(p99 - 99.0) < 2.0);
    assert(h.min_val <= p50 && p50 <= p95 && p95 <= p99 && p99 <= h.max_val);

    // 60 Hz gameplay with 4% 33.3 ms frames and 1% 120 ms hitches.
    stats_hist_reset(&h);
    for (int i = 0; i < 950; ++i)
        stats_hist_add(&h, 16.67);
    for (int i = 0; i < 40; ++i)
        stats_hist_add(&h, 33.33);
    for (int i = 0; i < 10; ++i)
        stats_hist_add(&h, 120.0);
    p50 = stats_hist_percentile(&h, 0.50);
    p95 = stats_hist_percentile(&h, 0.95);
    p99 = stats_hist_percentile(&h, 0.99);
    assert(fabs(p50 - 16.67) < 0.1);
    assert(fabs(p95 - 16.67) < 0.1);
    assert(fabs(p99 - 33.33) < 0.5);
    assert(fabs(h.max_val - 120.0) < 1e-9);
    assert(p50 <= p95 && p95 <= p99 && p99 <= h.max_val);

    // Overflow samples retain exact max and keep percentiles valid.
    stats_hist_reset(&h);
    for (int i = 0; i < 99; ++i)
        stats_hist_add(&h, 16.67);
    stats_hist_add(&h, 15432.5);
    assert(fabs(stats_hist_percentile(&h, 0.50) - 16.67) < 0.1);
    assert(fabs(stats_hist_percentile(&h, 0.99) - 16.67) < 0.1);
    assert(fabs(stats_hist_percentile(&h, 0.995) - 15432.5) < 1e-9);
    assert(fabs(h.max_val - 15432.5) < 1e-9);
}

static void test_merge(void) {
    StatsHist a, b, combined;
    stats_hist_reset(&a);
    stats_hist_reset(&b);
    stats_hist_reset(&combined);
    for (int i = 1; i <= 50; ++i) {
        stats_hist_add(&a, (double)i);
        stats_hist_add(&combined, (double)i);
    }
    for (int i = 51; i <= 100; ++i) {
        stats_hist_add(&b, (double)i);
        stats_hist_add(&combined, (double)i);
    }
    stats_hist_merge(&a, &b);
    assert(a.count == combined.count);
    assert(fabs(a.sum - combined.sum) < 1e-9);
    assert(a.min_val == combined.min_val && a.max_val == combined.max_val);
    assert(fabs(stats_hist_percentile(&a, 0.50) - stats_hist_percentile(&combined, 0.50)) < 1e-9);
    assert(fabs(stats_hist_percentile(&a, 0.95) - stats_hist_percentile(&combined, 0.95)) < 1e-9);
    assert(fabs(stats_hist_percentile(&a, 0.99) - stats_hist_percentile(&combined, 0.99)) < 1e-9);
}

static void test_spikes_and_loss(void) {
    StatsSpikes s = {0};
    stats_spikes_add(&s, 16.7, true, true);
    stats_spikes_add(&s, 25.0, true, true); // Not strictly over 25 ms.
    stats_spikes_add(&s, 25.1, true, true); // Play >25.
    stats_spikes_add(&s, 60.0, true, true); // Play >25 and >50.
    stats_spikes_add(&s, 40.0, false, true); // Load->play boundary: other >25.
    stats_spikes_add(&s, 80.0, true, false); // Play->load boundary: other >25 and >50.
    stats_spikes_add(&s, 33.3, false, false); // Menu/cutscene: other >25.
    assert(s.play_gt25 == 2 && s.play_gt50 == 1);
    assert(s.other_gt25 == 3 && s.other_gt50 == 1);

    StatsPacketLoss l = {0};
    assert(stats_loss_percent(&l) == 0.0);
    stats_loss_add(&l, 0, 1, 0, 1); // Initial packet ignored.
    assert(l.expected == 0 && l.missed == 0);
    // 100 frames on path 1, dropping frame 50 (49 -> 51) and frames 80..81 (79 -> 82).
    uint32_t prev = 1;
    for (uint32_t f = 2; f <= 101; ++f) {
        if (f == 50 || f == 80 || f == 81)
            continue;
        stats_loss_add(&l, prev, f, 1, 1);
        stats_loss_add(&l, f, f, 1, 1); // Keepalive resend ignored.
        prev = f;
    }
    // Reconnect to path 2 must not count the path transition as loss.
    stats_loss_add(&l, prev, prev + 5, 1, 2);
    assert(l.expected == 100 && l.missed == 3);
    assert(fabs(stats_loss_percent(&l) - 3.0) < 1e-9);
}

static void test_rooms(void) {
    StatsRoom r = {0};
    assert(!stats_room_ready(&r, 123, true, 10, 1, false));
    assert(!stats_room_ready(&r, 123, false, 20, 1, true));
    assert(!stats_room_ready(&r, 123, true, 30, 2, true));
    assert(!stats_room_ready(&r, -1, false, 40, 3, true));
    assert(!stats_room_ready(&r, 2, false, 50, 4, true));
    assert(r.room == 123 && r.last_ready_ms == 30 && r.wait_total_ms == 2);
    assert(stats_room_ready(&r, 2, true, 60, 5, true));
    assert(!stats_room_ready(&r, 8, true, 70, 5, false)); // device reset
}

static void test_late_pictures(void) {
    StatsPictures pictures = {0};
    const double intervals[] = {STATS_LATE_PICTURE_MS, 20, 30, 24, 21, 35, 22};
    for (unsigned i = 0; i < sizeof(intervals) / sizeof(intervals[0]); ++i) {
        StatsPicture p = {
            .picture = i + 1,
            .interval_ms = intervals[i],
            .copy_ms = (double)i,
            .step_late_ms = i == 0 ? 0.2 : 0,
            .hold_late_ms = i == 1 ? 0.2 : STATS_WAKE_MISS_MS,
        };
        stats_picture_add(&pictures, &p);
    }
    assert(pictures.late == 6 && pictures.step_wake_miss == 1 && pictures.hold_wake_miss == 1);
    assert(pictures.worst[0].picture == 6 && pictures.worst[0].copy_ms == 5);
    assert(pictures.worst[1].picture == 3 && pictures.worst[1].interval_ms == 30);
    assert(pictures.worst[2].picture == 4 && pictures.worst[3].picture == 7);
}

static void test_gpu_timing(void) {
    assert(stats_gpu_release(0, 8, 9, 10, true, false) == GPU_NO_TARGET);
    assert(stats_gpu_release(10, 11, 12, 13, true, false) == GPU_MARKER_AFTER_RELEASE);
    assert(stats_gpu_release(10, 8, 9, 10, true, false) == GPU_READY_BY_RELEASE);
    assert(stats_gpu_release(10, 8, 10, 11, false, true) == GPU_PENDING_AT_RELEASE);
    assert(stats_gpu_release(10, 8, 9, 11, true, false) == GPU_RELEASE_UNKNOWN);
    assert(stats_gpu_release(10, 8, 9, 11, false, true) == GPU_RELEASE_UNKNOWN);
    assert(stats_gpu_release(10, 8, 11, 12, true, false) == GPU_RELEASE_UNKNOWN);

    assert(stats_gpu_elapsed_ms(UINT64_MAX - 100, UINT64_MAX, 100000, false) == 1.0);
    assert(stats_gpu_elapsed_ms(1, 2, 0, false) < 0.0);
    assert(stats_gpu_elapsed_ms(1, 2, 100, true) < 0.0);
    assert(stats_gpu_elapsed_ms(2, 1, 100, false) < 0.0);
    assert(stats_gpu_finished_late(10, 8, 9, 3));
    assert(stats_gpu_finished_late(10, 8, 11, 1));
    assert(!stats_gpu_finished_late(10, 8, 9, 2));
    assert(!stats_gpu_finished_late(0, 8, 9, 3));
}

int main(void) {
    test_rooms();
    test_empty_and_single();
    test_bucket_boundaries();
    test_uniform_and_bimodal_percentiles();
    test_merge();
    test_spikes_and_loss();
    test_late_pictures();
    test_gpu_timing();
    printf("stats tests passed\n");
    return 0;
}
