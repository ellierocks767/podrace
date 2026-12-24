// SPDX-License-Identifier: GPL-2.0-or-later
// Test pacing math (whole-multiple rate detection, vblank fit, lead estimation,
// and no backlog after a stall) plus the real Windows waitable-timer limiter.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "pacing.h"
#ifdef _WIN32
#include "picture.h"
#endif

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

static void test_refresh_choice(void) {
    const unsigned ultrawide[] = {60, 100, 165}, wide[] = {59, 60, 100, 119, 120, 144, 165};
    const unsigned fast[] = {60, 144, 240}, plain[] = {59, 60, 75}, odd[] = {75, 144};

    assert(pick_refresh(wide, 7, 0) == 120);
    assert(pick_refresh(fast, 3, 0) == 240);
    // Even frames at 60 Hz look smoother than uneven ones at 165.
    assert(pick_refresh(ultrawide, 3, 0) == 60);
    assert(pick_refresh(plain, 3, 0) == 60);
    assert(pick_refresh(odd, 2, 0) == 144);
    assert(pick_refresh(NULL, 0, 60) == 0);

    assert(pick_refresh(ultrawide, 3, 60) == 60);
    assert(pick_refresh(ultrawide, 3, 165) == 165);
    // A rate the display lacks at this resolution falls back to automatic.
    assert(pick_refresh(wide, 7, 240) == 120);
    assert(pick_refresh(ultrawide, 3, 120) == 60);

    assert(refresh_fits_steps(59) && refresh_fits_steps(119) && refresh_fits_steps(240));
    assert(!refresh_fits_steps(0) && !refresh_fits_steps(75) && !refresh_fits_steps(165));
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

    // Starting over, a frame lands on a vblank at once and only ever by waiting.
    for (int i = 0; i < 40; ++i) {
        double finish = fit.anchor + i * 0.7, shift = vblank_snap(finish, fit.anchor, period);
        assert(shift >= 0.0 && shift <= period);
        assert(fabs(vblank_phase(finish + shift, fit.anchor, period)) < 1e-6);
    }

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

static void test_hitch_catchup_and_stall_cap(void) {
    PaceSchedule sched = {0};
    const double period = PACE_STEP_MS;

    // First frame starts immediately and schedules one period ahead.
    double t = pace_plan_target(&sched, 100.0, period, 0.0);
    assert(fabs(t - 100.0) < 1e-9);
    assert(!sched.catching_up);
    assert(fabs(sched.deadline - (100.0 + period)) < 1e-9);

    // Normal frame arriving early waits until the scheduled deadline.
    t = pace_plan_target(&sched, 102.0, period, 0.0);
    assert(fabs(t - (100.0 + period)) < 1e-9);
    assert(!sched.catching_up);
    assert(fabs(sched.deadline - (100.0 + 2.0 * period)) < 1e-9);

    // A 60 ms hitch (<= 100 ms cap) runs missed steps back to back with catching_up=true
    // until caught up, then clears catching_up on the final caught-up step.
    double hitch_now = 100.0 + 2.0 * period + 45.0; // 45 ms behind deadline (within 100 ms cap)
    int unshown = 0;
    double sim_now = hitch_now;
    do {
        t = pace_plan_target(&sched, sim_now, period, 0.0);
        assert(t <= sim_now);
        if (sched.catching_up)
            ++unshown;
        sim_now += 1.0; // simulate 1 ms of CPU work per catch-up step
    } while (sched.catching_up);
    assert(unshown == 2);
    // Next frame after catching up must wait for the normal schedule (game time == wall time).
    assert(sched.deadline > sim_now);
    assert(fabs(sched.deadline - (100.0 + 5.0 * period)) < 1e-9);

    // Partner wait shifts the deadline forward so it is never made up as catch-up steps.
    double before_wait = sched.deadline;
    pace_shift_deadline(&sched, 55.0);
    assert(fabs(sched.deadline - (before_wait + 55.0)) < 1e-9);
    t = pace_plan_target(&sched, before_wait + 50.0, period, 0.0);
    assert(!sched.catching_up);
    assert(fabs(t - (before_wait + 55.0)) < 1e-9);

    // A long stall (> 100 ms cap, e.g. level load or movie) resets the schedule to `now`
    // so no unbounded backlog ever builds up.
    double stall_end = sched.deadline + 200.0;
    t = pace_plan_target(&sched, stall_end, period, 0.0);
    assert(fabs(t - stall_end) < 1e-9);
    assert(!sched.catching_up);
    assert(fabs(sched.deadline - (stall_end + period)) < 1e-9);

    // The frame after a >100 ms stall waits a full period.
    double next_now = stall_end + 2.0;
    t = pace_plan_target(&sched, next_now, period, 0.0);
    assert(!sched.catching_up);
    assert(t > next_now + 14.0);
    assert(fabs(t - (stall_end + period)) < 1e-9);
}

#ifdef _WIN32
static BOOL correction(void) { return TRUE; }
#endif

#ifdef _WIN32
static void test_picture(void) {
    const UINT sizes[][4] = {{3440, 1440, 1920, 1440}, {1920, 1080, 1440, 1080}, {1280, 1024, 1280, 960},
                             {640, 480, 640, 480},     {1600, 1200, 1600, 1200}, {1366, 768, 1024, 768}};
    for (int i = 0; i < 6; ++i) {
        UINT w = sizes[i][0], h = sizes[i][1];
        picture_size(&w, &h);
        assert(w == sizes[i][2] && h == sizes[i][3]);
    }
    RECT r = picture_on(3440, 1440);
    assert(r.left == 760 && r.top == 0 && r.right == 2680 && r.bottom == 1440);
    r = picture_on(1080, 1920); // a screen on its side
    assert(r.left == 0 && r.top == 555 && r.right == 1080 && r.bottom == 1365);
}
#endif

// Variable refresh: the panel follows the releases, and nothing may pull on the clock.
static void test_variable_release(void) {
    PaceSchedule clock = {0};
    VblankFit fit = {0};
    ScanoutObservation seen = {.state = -1};
    double previous = 0.0;
    for (unsigned frame = 0; frame < 36000; ++frame) {
        double release = pace_plan_target(&clock, previous, PACE_STEP_MS, 0.0) + RELEASE_INITIAL_MS;
        observe_scanout(&seen, 165, release, vblank_fit_valid(&fit) ? fit.period : 0, fit.anchor);
        vblank_fit_add(&fit, release + 0.2);
        assert(!frame || fabs(release - previous - PACE_STEP_MS) < 1e-7);
        assert(frame < 100 || seen.state == 1);
        previous = release;
    }
    assert(fabs(previous - RELEASE_INITIAL_MS - 35999 * PACE_STEP_MS) < 1e-5);
}

// Fixed refresh for ten minutes: with a rate that fits, every frame is held equally long even
// though the display's clock isn't the timer's.
static void test_fixed_release(void) {
    static const double rates[] = {59.94, 59.951, 60.0, 119.88, 120.1, 240.0, 164.9};
    for (size_t r = 0; r < sizeof(rates) / sizeof(*rates); ++r) {
        double period = 1000.0 / rates[r], flip = 0.0, start = 0.0;
        int fits = refreshes_per_step(period, PACE_STEP_MS, 0.003);
        PaceSchedule clock = {0};
        unsigned uneven = 0;
        for (unsigned frame = 0; frame < 36000; ++frame) {
            double wanted = clock.has_deadline ? clock.deadline : 0.0;
            double anchor = floor(wanted / period) * period;
            start = pace_plan_target(&clock, wanted, PACE_STEP_MS,
                                     release_shift(wanted + RELEASE_INITIAL_MS, anchor, period, 1.0));
            // One frame misses its refresh and must not disturb the ones after it.
            double sent = start + RELEASE_INITIAL_MS + (frame == 20000 ? 3.0 : 0.0);
            double next = ceil(sent / period) * period;
            if (frame > 200 && frame != 20000 && frame != 20001)
                uneven += fabs(next - flip - PACE_STEP_MS) > 0.06;
            flip = next;
        }
        if (fits)
            assert(uneven == 0 && fabs(start / 35999 - fits * period) < 0.001);
        else
            assert(uneven > 0 && fabs(start - 35999 * PACE_STEP_MS) < 1e-5);
    }
}

static void test_release_offset(void) {
    // A slower frame needs more at once, a quick spell gives it back unnoticed.
    assert(release_offset(4.0, 6.0) == 6.0);
    assert(release_offset(4.0, 50.0) == RELEASE_MAX_MS);
    assert(fabs(release_offset(4.0, 2.0) - 3.98) < 1e-9);
    double offset = RELEASE_INITIAL_MS;
    for (int i = 0; i < 600; ++i)
        offset = release_offset(offset, 1.5);
    assert(fabs(offset - 1.5) < 1e-9);
}

static void test_variable_choice(void) {
    static const unsigned ultrawide[] = {60, 100, 165}, common[] = {60, 120, 144}, office[] = {60, 75};
    assert(pick_variable(ultrawide, 3, 1) == 165 && pick_variable(ultrawide, 3, -1) == 165);
    assert(pick_variable(common, 3, 1) == 144 && pick_variable(common, 3, -1) == 120);
    assert(pick_variable(office, 2, 1) == 75);
    assert(pick_variable(NULL, 0, -1) == 0);
}

int main(void) {
    test_variable_release();
    test_fixed_release();
    test_release_offset();
    test_variable_choice();
#ifdef _WIN32
    test_picture();
#endif
    test_whole_multiple_rates();
    test_refresh_choice();
    test_vblank_fit_and_steering();
    test_lead_estimate();
    test_hitch_catchup_and_stall_cap();

#ifdef _WIN32
    pacing_init(FALSE);
    // Wine immediate mode never starts a watcher, even on a monitor that supports one.
    SetEnvironmentVariableA("PODRACE_PC_TEST_VBLANK_HZ", "60");
    assert(!pacing_vblank_enabled(NULL, 60));
    SetEnvironmentVariableA("PODRACE_PC_TEST_VBLANK_HZ", NULL);
    pacing_wait(NULL);
    double start = pacing_now_ms();
    // Early starts must not accumulate or shorten the 120-step schedule.
    for (int i = 0; i < 60; ++i)
        pacing_wait(i % 2 ? NULL : correction);
    // Simulate a 65 ms hitch (within the 100 ms cap): subsequent frames must catch up
    // so all 120 steps still finish in 2.000 s of wall time.
    Sleep(65);
    int caught = 0;
    for (int i = 60; i < 120; ++i) {
        pacing_wait(NULL);
        if (pacing_catching_up())
            ++caught;
    }
    double elapsed_ms = pacing_now_ms() - start;
    // Simulate a >100 ms stall (150 ms): must reset rather than building an unbounded backlog.
    Sleep(150);
    pacing_wait(NULL);
    assert(!pacing_catching_up());
    double after_stall = pacing_now_ms();
    pacing_wait(NULL);
    double post_stall_gap = pacing_now_ms() - after_stall;
    pacing_shutdown();
    printf("120 intervals with 65 ms hitch in %.6f s (%d catch-up steps; post-150ms-stall %.3f ms)\n",
           elapsed_ms / 1000.0, caught, post_stall_gap);
    if (caught < 2 || elapsed_ms < 1995.0 || elapsed_ms > 2040.0 || post_stall_gap < 14.0)
        return 1;
#else
    printf("pacing math tests passed\n");
#endif
    return 0;
}
