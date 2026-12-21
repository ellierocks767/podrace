// SPDX-License-Identifier: GPL-2.0-or-later
// Test pacing math (whole-multiple rate detection, vblank fit, lead estimation,
// and no backlog after a stall) plus the real Windows waitable-timer limiter.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "pacing.h"

static void test_whole_multiple_rates(void) {
    const double step = 1000.0 / 60.0;
    const double tol = 0.003;

    // Exact and NTSC / crystal-offset whole multiples within 0.3%.
    assert(refreshes_per_step(1000.0 / 60.0, step, tol) == 1);
    assert(refreshes_per_step(1000.0 / 59.94, step, tol) == 1);
    assert(refreshes_per_step(1000.0 / 60.02, step, tol) == 1);
    assert(refreshes_per_step(1000.0 / 60.15, step, tol) == 1);
    assert(refreshes_per_step(1000.0 / 59.85, step, tol) == 1);
    assert(refreshes_per_step(1000.0 / 120.0, step, tol) == 2);
    assert(refreshes_per_step(1000.0 / 119.88, step, tol) == 2);
    assert(refreshes_per_step(1000.0 / 180.0, step, tol) == 3);
    assert(refreshes_per_step(1000.0 / 240.0, step, tol) == 4);
    assert(refreshes_per_step(1000.0 / 480.0, step, tol) == 8);

    // Non-multiples, out-of-tolerance drift, sub-60 Hz, and invalid inputs.
    assert(refreshes_per_step(1000.0 / 60.25, step, tol) == 0);
    assert(refreshes_per_step(1000.0 / 59.75, step, tol) == 0);
    assert(refreshes_per_step(1000.0 / 144.0, step, tol) == 0);
    assert(refreshes_per_step(1000.0 / 165.0, step, tol) == 0);
    assert(refreshes_per_step(1000.0 / 75.0, step, tol) == 0);
    assert(refreshes_per_step(1000.0 / 50.0, step, tol) == 0);
    assert(refreshes_per_step(1000.0 / 30.0, step, tol) == 0);
    assert(refreshes_per_step(1000.0 / 540.0, step, tol) == 0);
    assert(refreshes_per_step(0.0, step, tol) == 0);
    assert(refreshes_per_step(-16.0, step, tol) == 0);
}

static void test_vblank_fit_and_steering(void) {
    VblankFit fit;
    vblank_fit_reset(&fit);
    const double period = 1000.0 / 59.94;

    for (int i = 0; i < VBLANK_FIT_MIN_SAMPLES - 1; ++i) {
        vblank_fit_add(&fit, 100.0 + i * period);
        assert(!vblank_fit_valid(&fit));
    }
    vblank_fit_add(&fit, 100.0 + (VBLANK_FIT_MIN_SAMPLES - 1) * period);
    assert(vblank_fit_valid(&fit));
    assert(fabs(fit.period - period) < 1e-6);
    assert(fabs(fit.anchor - (100.0 + (VBLANK_FIT_MIN_SAMPLES - 1) * period)) < 1e-6);

    // Skipping two vblanks (3x gap) keeps the fit locked and accurate.
    int next_idx = VBLANK_FIT_MIN_SAMPLES + 2;
    vblank_fit_add(&fit, 100.0 + next_idx * period);
    assert(vblank_fit_valid(&fit));
    assert(fabs(fit.period - period) < 1e-6);

    // Phase wraps cleanly into [-period/2, period/2) and correction is slew-limited.
    assert(fabs(vblank_phase(fit.anchor + 0.25 * period, fit.anchor, period) - 0.25 * period) < 1e-6);
    assert(fabs(vblank_phase(fit.anchor + 0.75 * period, fit.anchor, period) + 0.25 * period) < 1e-6);
    assert(fabs(vblank_correction(fit.anchor + 0.2, fit.anchor, period, 0.3, 0.5) + 0.1) < 1e-6);
    assert(fabs(vblank_correction(fit.anchor + 5.0, fit.anchor, period, 0.3, 0.5) + 0.3) < 1e-6);
    assert(fabs(vblank_correction(fit.anchor - 5.0, fit.anchor, period, 0.3, 0.5) - 0.3) < 1e-6);

    // A mode-change / long stall gap resets the fit cleanly.
    vblank_fit_add(&fit, 100.0 + next_idx * period + 500.0);
    assert(!vblank_fit_valid(&fit));
}

static void test_lead_estimate(void) {
    LeadEstimate est;
    lead_reset(&est);

    for (int i = 0; i < LEAD_MIN_SAMPLES - 1; ++i) {
        lead_add_cpu(&est, 2.0);
        lead_add_gpu(&est, 0.5);
        assert(!lead_ready(&est));
    }
    lead_add_cpu(&est, 2.0);
    lead_add_gpu(&est, 0.5);
    assert(lead_ready(&est));
    // 2.0 CPU + 0.5 GPU + 1.0 initial margin = 3.5 ms.
    assert(fabs(lead_value(&est, 13.0) - 3.5) < 1e-6);

    // A single CPU spike must not move the lead (rank 1 = second-slowest).
    lead_add_cpu(&est, 9.0);
    assert(fabs(lead_value(&est, 13.0) - 3.5) < 1e-6);

    // A second slow CPU frame raises the lead.
    lead_add_cpu(&est, 4.5);
    assert(fabs(lead_value(&est, 13.0) - 6.0) < 1e-6);

    // Cap limits extreme leads.
    assert(fabs(lead_value(&est, 5.0) - 5.0) < 1e-6);

    // Margin grows on late frames (clamped at 4.0) and slowly shrinks on time (clamped at 0.75).
    for (int i = 0; i < 20; ++i)
        lead_late(&est);
    assert(fabs(est.margin - LEAD_MAX_MARGIN_MS) < 1e-6);
    for (int i = 0; i < 10000; ++i)
        lead_on_time(&est);
    assert(fabs(est.margin - LEAD_MIN_MARGIN_MS) < 1e-6);
}

static void test_no_backlog_after_stall(void) {
    PaceSchedule sched = {0};
    const double period = PACE_STEP_MS;

    // First frame starts immediately and schedules one period ahead.
    double t = pace_plan_target(&sched, 100.0, period, 0.0);
    assert(fabs(t - 100.0) < 1e-9);
    assert(fabs(sched.deadline - (100.0 + period)) < 1e-9);

    // Normal frame arriving early waits until the scheduled deadline.
    t = pace_plan_target(&sched, 102.0, period, 0.0);
    assert(fabs(t - (100.0 + period)) < 1e-9);
    assert(fabs(sched.deadline - (100.0 + 2.0 * period)) < 1e-9);

    // After a 200 ms stall, this frame runs immediately (no sleep), and the NEXT
    // deadline is reset to stall_end + period — never catching up a backlog of frames.
    double stall_end = 100.0 + period + 200.0;
    t = pace_plan_target(&sched, stall_end, period, 0.0);
    assert(fabs(t - stall_end) < 1e-9);
    assert(fabs(sched.deadline - (stall_end + period)) < 1e-9);

    // The very next frame arriving 2 ms later must still wait a full ~14.67 ms.
    double next_now = stall_end + 2.0;
    t = pace_plan_target(&sched, next_now, period, 0.0);
    assert(t > next_now + 14.0);
    assert(fabs(t - (stall_end + period)) < 1e-9);
}

int main(void) {
    test_whole_multiple_rates();
    test_vblank_fit_and_steering();
    test_lead_estimate();
    test_no_backlog_after_stall();

#ifdef _WIN32
    pacing_init(FALSE);
    pacing_wait();
    double start = pacing_now_ms();
    for (int i = 0; i < 120; ++i)
        pacing_wait();
    double elapsed_ms = pacing_now_ms() - start;
    // Simulate a 120 ms stall and verify the following frame does not run uncapped.
    Sleep(120);
    pacing_wait();
    double after_stall = pacing_now_ms();
    pacing_wait();
    double post_stall_gap = pacing_now_ms() - after_stall;
    pacing_shutdown();
    printf("120 intervals in %.6f seconds (post-stall interval %.3f ms)\n", elapsed_ms / 1000.0,
           post_stall_gap);
    if (elapsed_ms < 1995.0 || post_stall_gap < 14.0)
        return 1;
#else
    printf("pacing math tests passed\n");
#endif
    return 0;
}
