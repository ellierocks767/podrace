// SPDX-License-Identifier: GPL-2.0-or-later
// Included by present.c. The display thread owns these queries; GetData never flushes.
#pragma once

enum { GPU_TIMING_SLOTS = 8 };

typedef struct {
    IDirect3DQuery9 *start, *end, *freq, *disjoint;
    double start_submit_ms, end_submit_ms, release_ms;
} GpuFrame;

static struct {
    GpuFrame slots[GPU_TIMING_SLOTS];
    unsigned next, pending;
    BOOL available, recording;
} gpu;

static void gpu_close(void) {
    for (unsigned i = 0; i < GPU_TIMING_SLOTS; ++i) {
        GpuFrame *f = &gpu.slots[i];
        IDirect3DQuery9 *queries[] = {f->start, f->end, f->freq, f->disjoint};
        for (unsigned j = 0; j < ARRAYSIZE(queries); ++j)
            if (queries[j])
                queries[j]->lpVtbl->Release(queries[j]);
    }
    memset(&gpu, 0, sizeof(gpu));
}

static void gpu_open(IDirect3DDevice9 *d) {
    for (unsigned i = 0; i < GPU_TIMING_SLOTS; ++i) {
        GpuFrame *f = &gpu.slots[i];
        HRESULT r = d->lpVtbl->CreateQuery(d, D3DQUERYTYPE_TIMESTAMP, &f->start);
        if (SUCCEEDED(r))
            r = d->lpVtbl->CreateQuery(d, D3DQUERYTYPE_TIMESTAMP, &f->end);
        if (SUCCEEDED(r))
            r = d->lpVtbl->CreateQuery(d, D3DQUERYTYPE_TIMESTAMPFREQ, &f->freq);
        if (SUCCEEDED(r))
            r = d->lpVtbl->CreateQuery(d, D3DQUERYTYPE_TIMESTAMPDISJOINT, &f->disjoint);
        if (FAILED(r)) {
            stats_gpu_error("CreateQuery", r);
            gpu_close();
            fprintf(stderr, "Podrace PC: GPU timestamp queries refused (0x%08lx)\n", (unsigned long)r);
            return;
        }
    }
    gpu.available = TRUE;
    fprintf(stderr, "Podrace PC: GPU timestamp queries active (BeginScene through picture copy)\n");
}

static BOOL gpu_check(HRESULT result, const char *stage) {
    if (SUCCEEDED(result))
        return TRUE;
    gpu.available = FALSE;
    stats_gpu_error(stage, result);
    return FALSE;
}

static void gpu_begin(void) {
    if (!gpu.available || gpu.recording || gpu.pending == GPU_TIMING_SLOTS)
        return;
    GpuFrame *f = &gpu.slots[gpu.next];
    f->start_submit_ms = pacing_now_ms();
    gpu.recording = gpu_check(f->disjoint->lpVtbl->Issue(f->disjoint, D3DISSUE_BEGIN), "disjoint_begin") &&
                    gpu_check(f->start->lpVtbl->Issue(f->start, D3DISSUE_END), "timestamp_begin");
}

static void gpu_cancel(void) {
    if (!gpu.recording)
        return;
    IDirect3DQuery9 *q = gpu.slots[gpu.next].disjoint;
    gpu.recording = FALSE;
    gpu_check(q->lpVtbl->Issue(q, D3DISSUE_END), "disjoint_cancel");
}

static GpuFrame *gpu_end(void) {
    if (!gpu.recording)
        return NULL;
    gpu.recording = FALSE;
    GpuFrame *f = &gpu.slots[gpu.next];
    f->end_submit_ms = pacing_now_ms();
    if (!gpu_check(f->end->lpVtbl->Issue(f->end, D3DISSUE_END), "timestamp_end") ||
        !gpu_check(f->freq->lpVtbl->Issue(f->freq, D3DISSUE_END), "timestamp_freq") ||
        !gpu_check(f->disjoint->lpVtbl->Issue(f->disjoint, D3DISSUE_END), "disjoint_end"))
        return NULL;
    return f;
}

static StatsGpuRelease gpu_probe_release(GpuFrame *f, double target, double copy_end, BOOL ready) {
    StatsGpuRelease state = stats_gpu_release(target, f->end_submit_ms, 0.0, copy_end, ready, FALSE);
    if (state != GPU_RELEASE_UNKNOWN)
        return state;
    // One status read at the Present boundary. No poll loop or extra flush.
    IDirect3DQuery9 *q = f->end;
    double probe = pacing_now_ms();
    HRESULT r = q->lpVtbl->GetData(q, NULL, 0, 0);
    double observed = pacing_now_ms();
    if (!gpu_check(r, "release_probe"))
        return GPU_RELEASE_UNKNOWN;
    return stats_gpu_release(target, f->end_submit_ms, probe, observed, r == S_OK, r == S_FALSE);
}

static void gpu_collect(void) {
    if (!gpu.available || !gpu.pending)
        return;
    unsigned oldest = (gpu.next + GPU_TIMING_SLOTS - gpu.pending) % GPU_TIMING_SLOTS;
    GpuFrame *f = &gpu.slots[oldest];
    UINT64 start, end, hz;
    BOOL disjoint;
    HRESULT r = f->disjoint->lpVtbl->GetData(f->disjoint, &disjoint, sizeof(disjoint), 0);
    if (r == S_OK)
        r = f->freq->lpVtbl->GetData(f->freq, &hz, sizeof(hz), 0);
    if (r == S_OK)
        r = f->end->lpVtbl->GetData(f->end, &end, sizeof(end), 0);
    if (r == S_OK)
        r = f->start->lpVtbl->GetData(f->start, &start, sizeof(start), 0);
    if (r == S_OK) {
        --gpu.pending;
        double ms = stats_gpu_elapsed_ms(start, end, hz, disjoint != FALSE);
        stats_record_gpu(ms, f->release_ms > 0.0,
                         stats_gpu_finished_late(f->release_ms, f->start_submit_ms, f->end_submit_ms, ms));
    } else {
        gpu_check(r, "GetData");
    }
}

static void gpu_commit(GpuFrame *frame, double release_ms) {
    frame->release_ms = release_ms;
    gpu.next = (gpu.next + 1) % GPU_TIMING_SLOTS;
    ++gpu.pending;
}
