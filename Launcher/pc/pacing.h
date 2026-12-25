// SPDX-License-Identifier: GPL-2.0-or-later
// High-resolution frame pacing and latent sync (ported from Cantina Source/Retail/Vsync.h
// and Lockstep.cpp).
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    VBLANK_FIT_WINDOW = 64,
    VBLANK_FIT_MIN_SAMPLES = 16,
    LEAD_WINDOW = 128,
    LEAD_MIN_SAMPLES = 16,
};

#define PACE_STEP_MS (1000.0 / 60.0)
#define PACE_CATCHUP_MAX_MS 100.0
#define LEAD_MIN_MARGIN_MS 0.75
#define LEAD_MAX_MARGIN_MS 4.0
#define LEAD_INITIAL_MARGIN_MS 1.0
// Within this of its vblank, steering has arrived and a late frame says something about the lead.
#define VBLANK_ARRIVED_MS 0.5

typedef struct {
    int64_t index;
    double t;
} VblankSample;

// Display clock from vblank timestamps (ms): least-squares fit of time against
// vblank index over recent vblanks, resilient to late timestamps or missed events.
typedef struct {
    VblankSample samples[VBLANK_FIT_WINDOW];
    size_t next;
    size_t count;
    double period;
    double anchor;
} VblankFit;

static inline void vblank_fit_reset(VblankFit *fit) {
    fit->next = 0;
    fit->count = 0;
    fit->period = 0.0;
    fit->anchor = 0.0;
}

static inline VblankSample vblank_fit_latest(const VblankFit *fit) {
    return fit->samples[(fit->next + VBLANK_FIT_WINDOW - 1) % VBLANK_FIT_WINDOW];
}

static inline void vblank_fit_recompute(VblankFit *fit) {
    if (fit->count < 3) {
        if (fit->count == 2) {
            VblankSample a = fit->samples[(fit->next + VBLANK_FIT_WINDOW - fit->count) % VBLANK_FIT_WINDOW];
            VblankSample b = vblank_fit_latest(fit);
            fit->period = b.index > a.index ? (b.t - a.t) / (double)(b.index - a.index) : 0.0;
        } else {
            fit->period = 0.0;
        }
        fit->anchor = vblank_fit_latest(fit).t;
        return;
    }
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    VblankSample last = vblank_fit_latest(fit);
    for (size_t i = 0; i < fit->count; ++i) {
        VblankSample s = fit->samples[(fit->next + VBLANK_FIT_WINDOW - fit->count + i) % VBLANK_FIT_WINDOW];
        double x = (double)(s.index - last.index);
        double y = s.t - last.t;
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
    }
    double n = (double)fit->count;
    double denom = n * sxx - sx * sx;
    if (denom <= 0.0)
        return;
    fit->period = (n * sxy - sx * sy) / denom;
    fit->anchor = last.t + (sy - fit->period * sx) / n;
}

static inline void vblank_fit_push(VblankFit *fit, int64_t index, double t) {
    fit->samples[fit->next].index = index;
    fit->samples[fit->next].t = t;
    fit->next = (fit->next + 1) % VBLANK_FIT_WINDOW;
    if (fit->count < VBLANK_FIT_WINDOW)
        ++fit->count;
    vblank_fit_recompute(fit);
}

static inline void vblank_fit_add(VblankFit *fit, double t) {
    if (fit->count != 0) {
        VblankSample last = vblank_fit_latest(fit);
        double gap = t - last.t;
        if (fit->count == 1) {
            if (gap >= 1.5 && gap <= 60.0) {
                vblank_fit_push(fit, last.index + 1, t);
                return;
            }
        } else if (fit->period > 0.0) {
            int64_t step = llround(gap / fit->period);
            if (step >= 1 && step <= 8 && fabs(gap - (double)step * fit->period) <= 0.25 * fit->period) {
                vblank_fit_push(fit, last.index + step, t);
                return;
            }
        }
    }
    // First vblank, mode change, long stall, or irregular event source: restart fit here.
    fit->count = 0;
    vblank_fit_push(fit, 0, t);
}

static inline bool vblank_fit_valid(const VblankFit *fit) {
    return fit->count >= VBLANK_FIT_MIN_SAMPLES && fit->period > 2.0 && fit->period < 50.0;
}

// How many refreshes one step spans, or 0 when the refresh is not a whole multiple
// of the step rate within `tolerance` (a fraction, default 0.003 = 0.3%).
static inline int refreshes_per_step(double refresh_period, double step_period, double tolerance) {
    if (refresh_period <= 0.0 || step_period <= 0.0)
        return 0;
    double ratio = step_period / refresh_period;
    long multiple = lround(ratio);
    if (multiple < 1 || multiple > 8 || fabs(ratio - (double)multiple) > tolerance * (double)multiple)
        return 0;
    return (int)multiple;
}

// Windows lists 59.94 and 119.88 Hz as 59 and 119.
static inline bool refresh_fits_steps(unsigned hz) {
    return hz >= 59 && (hz % 60 == 0 || hz % 60 == 59);
}

// The refresh rate to use in exclusive fullscreen, of those the display has at this resolution.
// A rate that isn't a whole multiple of the 60 Hz step holds each frame for a different time.
// Without a fitting rate, minimize hold-time variance. `wanted` is the player's choice, 0 for
// automatic, which takes the highest rate that fits.
static inline unsigned pick_refresh(const unsigned *rates, size_t count, unsigned wanted) {
    unsigned best = 0;
    for (size_t i = 0; i < count; ++i) {
        if (wanted && rates[i] == wanted)
            return wanted;
        if (refresh_fits_steps(rates[i]) && rates[i] <= 480 && rates[i] > best)
            best = rates[i];
    }
    if (best == 0) {
        // Minimize variance of frame duration on a fixed scanout. Adjacent
        // durations differ by one refresh, with fractions p and 1-p.
        double lowest = HUGE_VAL;
        for (size_t i = 0; i < count; ++i) {
            unsigned hz = rates[i];
            if (hz < 60)
                continue;
            double p = (hz % 60) / 60.0;
            double variance = p * (1.0 - p) / ((double)hz * hz);
            if (variance < lowest) {
                best = hz;
                lowest = variance;
            }
        }
    }
    return best;
}

// Automatic, on a display that has or may have variable refresh (`vrr` 1 or -1 for unknown).
// Variable refresh needs room above 60. An even rate of 120 or more has it and also suits a fixed
// display, so an unknown one gets that. Otherwise the highest.
static inline unsigned pick_variable(const unsigned *rates, size_t count, int vrr) {
    unsigned best = 0, even = 0;
    for (size_t i = 0; i < count; ++i) {
        if (rates[i] > best)
            best = rates[i];
        if (rates[i] >= 119 && refresh_fits_steps(rates[i]) && rates[i] > even)
            even = rates[i];
    }
    return vrr < 0 && even ? even : best;
}

// `t` relative to the nearest vblank, in [-period/2, period/2).
static inline double vblank_phase(double t, double anchor, double period) {
    double phase = fmod(t - anchor, period);
    if (phase < -period * 0.5)
        phase += period;
    else if (phase >= period * 0.5)
        phase -= period;
    return phase;
}

typedef struct {
    int state; // -1 unknown, 0 fixed mode rate, 1 consistent with VRR
    unsigned fixed_samples, following_samples;
    double previous_release, previous_offset;
} ScanoutObservation;

static inline void observe_scanout(ScanoutObservation *obs, unsigned mode_hz, double call_ms,
                                   double period, double anchor) {
    double offset = period > 0 ? vblank_phase(obs->previous_release, anchor, period) : 0.0;
    bool recent = period > 0 && fabs(call_ms - anchor) < 2 * PACE_STEP_MS;
    bool follows = recent && fabs(period - PACE_STEP_MS) < 0.15 &&
                   fabs(call_ms - obs->previous_release - PACE_STEP_MS) < 0.6 &&
                   fabs(vblank_phase(offset, obs->previous_offset, period)) < 0.6;
    bool fixed = recent && fabs(period * mode_hz / 1000.0 - 1.0) < 0.015;
    obs->previous_offset = offset;
    obs->previous_release = call_ms;
    obs->following_samples = follows ? obs->following_samples + 1 : 0;
    obs->fixed_samples = fixed ? obs->fixed_samples + 1 : 0;
    obs->state = obs->following_samples >= 60 ? 1 : obs->fixed_samples >= 60 ? 0 : obs->state;
}

// Shift (ms, added to a step's start) that moves a frame finishing at `finish`
// toward the nearest vblank, bounded to [-slew, +slew].
static inline double vblank_correction(double finish, double anchor, double period, double slew, double gain) {
    double raw = -gain * vblank_phase(finish, anchor, period);
    if (raw < -slew)
        return -slew;
    if (raw > slew)
        return slew;
    return raw;
}

// Shift that puts `finish` on a vblank at once, for a schedule that starts over anyway. It can
// only wait, so less than one refresh.
static inline double vblank_snap(double finish, double anchor, double period) {
    double phase = vblank_phase(finish, anchor, period);
    return phase > 0.0 ? period - phase : -phase;
}

// Lead time (ms before vblank to start a frame): second-slowest recent CPU work
// + 95th-percentile GPU tail + an adaptive margin.
typedef struct {
    double cpu[LEAD_WINDOW];
    double gpu[LEAD_WINDOW];
    size_t cpu_next;
    size_t cpu_count;
    size_t gpu_next;
    size_t gpu_count;
    double margin;
} LeadEstimate;

static inline void lead_reset(LeadEstimate *est) {
    est->cpu_next = 0;
    est->cpu_count = 0;
    est->gpu_next = 0;
    est->gpu_count = 0;
    est->margin = LEAD_INITIAL_MARGIN_MS;
}

static inline void lead_add_cpu(LeadEstimate *est, double ms) {
    if (ms < 0.0)
        ms = 0.0;
    est->cpu[est->cpu_next] = ms;
    est->cpu_next = (est->cpu_next + 1) % LEAD_WINDOW;
    if (est->cpu_count < LEAD_WINDOW)
        ++est->cpu_count;
}

static inline void lead_add_gpu(LeadEstimate *est, double ms) {
    if (ms < 0.0)
        ms = 0.0;
    est->gpu[est->gpu_next] = ms;
    est->gpu_next = (est->gpu_next + 1) % LEAD_WINDOW;
    if (est->gpu_count < LEAD_WINDOW)
        ++est->gpu_count;
}

static inline void lead_late(LeadEstimate *est) {
    est->margin += 0.25;
    if (est->margin > LEAD_MAX_MARGIN_MS)
        est->margin = LEAD_MAX_MARGIN_MS;
}

static inline void lead_on_time(LeadEstimate *est) {
    est->margin -= 0.0005;
    if (est->margin < LEAD_MIN_MARGIN_MS)
        est->margin = LEAD_MIN_MARGIN_MS;
}

static inline bool lead_ready(const LeadEstimate *est) {
    return est->cpu_count >= LEAD_MIN_SAMPLES;
}

// Value with `rank` larger elements in `values[0..count-1]` (rank 0 is the maximum).
static inline double lead_ranked_desc(const double *values, size_t count, size_t rank) {
    if (count == 0)
        return 0.0;
    double sorted[LEAD_WINDOW];
    for (size_t i = 0; i < count; ++i)
        sorted[i] = values[i];
    if (rank >= count)
        rank = count - 1;
    // Partial selection sort for the top `rank + 1` elements (rank <= 6 here).
    for (size_t i = 0; i <= rank; ++i) {
        size_t best = i;
        for (size_t j = i + 1; j < count; ++j) {
            if (sorted[j] > sorted[best])
                best = j;
        }
        double tmp = sorted[i];
        sorted[i] = sorted[best];
        sorted[best] = tmp;
    }
    return sorted[rank];
}

static inline double lead_value(const LeadEstimate *est, double cap) {
    double total = lead_ranked_desc(est->cpu, est->cpu_count, 1) +
                   lead_ranked_desc(est->gpu, est->gpu_count, est->gpu_count / 20) + est->margin;
    return total < cap ? total : cap;
}

// Pure deadline scheduling with bounded hitch catch-up (ported from Cantina PaceAlone):
// - On the first frame or after a stall longer than PACE_CATCHUP_MAX_MS (load, movie),
//   reset the schedule to `now` so no unbounded backlog ever builds up.
// - After a hitch up to PACE_CATCHUP_MAX_MS (0.1 s), keep the schedule so owed steps run
//   back to back, setting `catching_up` while another step is already due so intermediate
//   frames draw without presenting and only the caught-up frame is shown.
typedef struct {
    bool has_deadline;
    double deadline;
    bool catching_up;
} PaceSchedule;

static inline double pace_plan_target(PaceSchedule *sched, double now, double period, double steer_ms) {
    if (!sched->has_deadline || now - sched->deadline > PACE_CATCHUP_MAX_MS)
        sched->deadline = now;
    sched->has_deadline = true;
    double target = sched->deadline + steer_ms;
    double next_deadline = target + period;
    sched->deadline = next_deadline;
    sched->catching_up = (now >= next_deadline);
    return target;
}

// How long after its step starts a frame is shown. With variable refresh the picture appears when
// it's sent, so quick frames wait for the time slow ones need, and no longer: the wait is input
// delay. It grows at once and shrinks too slowly to see.
#define RELEASE_INITIAL_MS 4.0
#define RELEASE_MAX_MS (PACE_STEP_MS * 0.65)
#define RELEASE_SHRINK_MS 0.02

static inline double release_offset(double offset, double needed) {
    if (needed > RELEASE_MAX_MS)
        needed = RELEASE_MAX_MS;
    return needed >= offset - RELEASE_SHRINK_MS ? needed : offset - RELEASE_SHRINK_MS;
}

// Shift for the step's start that keeps releases `margin` ms before a fixed display's vblanks. The
// display's 60 Hz is never exactly the timer's, and without this a frame drops each time they
// drift apart by one. 0 when the rate doesn't fit: nothing can make those frames even.
static inline double release_shift(double release, double anchor, double period, double margin) {
    if (!refreshes_per_step(period, PACE_STEP_MS, 0.003))
        return 0.0;
    return vblank_correction(release + margin, anchor, period, 0.3, 0.5);
}

static inline void pace_shift_deadline(PaceSchedule *sched, double delta_ms) {
    if (sched->has_deadline && delta_ms > 0.0)
        sched->deadline += delta_ms;
}

#ifdef _WIN32
#include <windows.h>

double pacing_measured_hz(void);
void pacing_vblank_gaps(double at[3]); // the 5th, 50th and 95th percentile of recent ones, 0 if none
void pacing_timer_release(BOOL enabled, UINT mode_hz, BOOL fixed);
void pacing_observe_release(double call_ms);
double pacing_release_wait(void);
BOOL pacing_ready(double ready_ms); // the frame is drawn and can be shown. False if it's late
BOOL pacing_observed_fixed(void);
void pacing_init(BOOL trace_enabled);
void pacing_shutdown(void);
double pacing_now_ms(void);
LONGLONG pacing_now_ticks(void);
LONGLONG pacing_ticks_per_sec(void);
void pacing_wait(BOOL (*pending)(void));
void pacing_set_speed(double speed);
BOOL pacing_catching_up(void);
void pacing_shift_clock(double delta_ms);
void pacing_test_hitch(void);

// `hold`: frames go straight to the screen, so show each at its vblank and not before.
void vsync_watch(HWND window, HMONITOR monitor, BOOL windowed, BOOL vsync, BOOL hold);
BOOL pacing_vblank_enabled(HMONITOR monitor, UINT refresh_hz);
BOOL vsync_before_present(double now_ms);
double vsync_hold_until(void); // when to show this frame, or 0 for as soon as it's drawn
typedef struct {
    double wait_late_ms; // worst blocked wait return past its requested wake time
    double deadline_late_ms; // return past the spin deadline, when entered before it
} PaceWake;
PaceWake pacing_sleep_until(double target_ms);
PaceWake pacing_step_wake(void);
size_t pacing_format_timer(char *text, size_t cap);
// `missed`: the GPU was still drawing at the vblank, so done_ms isn't known.
void vsync_after_present(double presented_ms, double done_ms, BOOL missed);
void vsync_report(void);
#endif
