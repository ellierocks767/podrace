// SPDX-License-Identifier: GPL-2.0-or-later
#include "cost.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    unsigned frame, steps;
    LONGLONG total, parts[COST_PARTS];
} Cost;

static BOOL active;
static LONGLONG started, marked;
static Cost now;

// Read by whichever thread writes the report.
static SRWLOCK report_lock = SRWLOCK_INIT;
static Cost sum, slowest;
static unsigned rollbacks;

static LONGLONG ticks(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

static double ms(LONGLONG t) {
    static double per_tick;
    if (!per_tick) {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        per_tick = 1000.0 / (double)frequency.QuadPart;
    }
    return (double)t * per_tick;
}

void cost_begin(void) {
    memset(&now, 0, sizeof(now));
    active = TRUE;
    started = marked = ticks();
}

void cost_mark(int part) {
    if (!active)
        return;
    LONGLONG t = ticks();
    now.parts[part] += t - marked;
    marked = t;
}

void cost_stop(void) { active = FALSE; }

double cost_end(unsigned frame, unsigned steps, BOOL live) {
    cost_mark(COST_OTHER);
    active = FALSE;
    now.frame = frame;
    now.steps = steps;
    now.total = marked - started;
    if (live) {
        AcquireSRWLockExclusive(&report_lock);
        ++rollbacks;
        sum.steps += steps;
        sum.total += now.total;
        for (unsigned i = 0; i < COST_PARTS; ++i)
            sum.parts[i] += now.parts[i];
        if (now.total > slowest.total)
            slowest = now;
        ReleaseSRWLockExclusive(&report_lock);
    }
    return ms(now.total);
}

static int format(char *text, size_t size, const Cost *c, unsigned count) {
    const LONGLONG *p = c->parts;
    double n = count;
    return snprintf(text, size,
                    "load:%.2f,watch:%.2f,written:%.2f,compared:%.2f,steps:%.2f,draw:%.2f,check:%.2f,"
                    "other:%.2f",
                    ms(p[COST_LOAD]) / n, ms(p[COST_WATCH]) / n, ms(p[COST_WRITTEN]) / n,
                    ms(p[COST_COMPARED]) / n, ms(p[COST_STEP]) / n, ms(p[COST_DRAW]) / n,
                    ms(p[COST_CHECK]) / n, ms(p[COST_OTHER]) / n);
}

int cost_last(char *text, size_t size) { return format(text, size, &now, 1); }

int cost_report(char *text, size_t size) {
    AcquireSRWLockShared(&report_lock);
    Cost all = sum, worst = slowest;
    unsigned count = rollbacks;
    ReleaseSRWLockShared(&report_lock);
    text[0] = 0;
    if (!count)
        return 0;
    char mean[160], parts[160];
    format(mean, sizeof(mean), &all, count);
    format(parts, sizeof(parts), &worst, 1);
    return snprintf(text, size, " replay_mean=%.2fms/%.1fsteps(%s) replay_slowest=%.2fms/%usteps@%u(%s)",
                    ms(all.total) / count, (double)all.steps / count, mean, ms(worst.total),
                    worst.steps, worst.frame, parts);
}
