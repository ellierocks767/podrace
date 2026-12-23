// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "link.h"

// D3D objects never enter the simulation image. Replaying the game's draw
// code matters (RNG, collision locators, input latch), but only the last frame
// of a replay is shown, so the others never submit their triangles to the GPU.
//
// The game makes 7 to 10 thousand state calls a frame, most of them to set what is already set.
// Each costs a lock and a queued command in Direct3D, so this passes on only real changes. In
// a replayed frame it only remembers them, and the first call of the next frame that is shown
// applies the last value of each. The game caches some state itself, so none can be dropped.
// Objects waiting here hold a reference. Bound ones don't need it: the device keeps them alive,
// so a new object can't turn up at the address of a bound one.
enum {
    RENDER_STATES = 256,
    SAMPLERS = 20, // 16 for pixel shaders, then the 4 for vertex shaders
    SAMPLER_STATES = 16,
    STAGES = 8,
    STAGE_STATES = 64,
    STREAMS = 16,
    TARGETS = 4,
    CONSTANTS = 256,

    AT_RENDER = 0,
    AT_SAMPLER = AT_RENDER + RENDER_STATES,
    AT_STAGE = AT_SAMPLER + SAMPLERS * SAMPLER_STATES,
    AT_OBJECTS = AT_STAGE + STAGES * STAGE_STATES,
    AT_TEXTURE = AT_OBJECTS,
    AT_VERTEX_SHADER = AT_TEXTURE + SAMPLERS,
    AT_PIXEL_SHADER,
    AT_DECLARATION,
    AT_INDICES,
    AT_STREAM,
    AT_TARGET = AT_STREAM + STREAMS,
    AT_DEPTH = AT_TARGET + TARGETS,
    CELLS
};

typedef struct {
    DWORD want, have; // a value or an object's address
    BOOL known, queued;
} Cell;

typedef struct {
    float want[CONSTANTS][4], have[CONSTANTS][4];
    BYTE known[CONSTANTS], queued[CONSTANTS];
    UINT low, high; // the queued ones are in [low, high)
} Constants;

static Cell cells[CELLS];
static WORD queue[CELLS];
static UINT queued;
static struct {
    UINT want_offset, want_stride, have_offset, have_stride;
} streams[STREAMS];
static Constants vertex_constants, pixel_constants;
static D3DVIEWPORT9 want_viewport;
static BOOL viewport_queued, deferred, filtering, recording;
static IDirect3DDevice9 *filter_device;
static DWORD filter_thread;
static volatile LONG foreign_calls;

static IDirect3DDevice9Vtbl stock;
static IDirect3DStateBlock9Vtbl stock_block;

static void clear_known(void) {
    for (UINT i = 0; i < CELLS; ++i)
        cells[i].known = FALSE;
    memset(vertex_constants.known, 0, sizeof(vertex_constants.known));
    memset(pixel_constants.known, 0, sizeof(pixel_constants.known));
}

static void let_go(UINT at, DWORD object) {
    if (at >= AT_OBJECTS && object)
        ((IUnknown *)object)->lpVtbl->Release((IUnknown *)object);
}

// The device was reset or is about to be replaced: its state is the default again.
static void filter_forget(void) {
    for (UINT i = 0; i < queued; ++i) {
        cells[queue[i]].queued = FALSE;
        let_go(queue[i], cells[queue[i]].want);
    }
    queued = 0;
    memset(vertex_constants.queued, 0, sizeof(vertex_constants.queued));
    memset(pixel_constants.queued, 0, sizeof(pixel_constants.queued));
    vertex_constants.low = pixel_constants.low = CONSTANTS;
    vertex_constants.high = pixel_constants.high = 0;
    viewport_queued = deferred = FALSE;
    clear_known();
}

static HRESULT apply(IDirect3DDevice9 *d, UINT at, DWORD value) {
    if (at < AT_SAMPLER)
        return stock.SetRenderState(d, at, value);
    if (at < AT_STAGE) {
        UINT i = at - AT_SAMPLER, sampler = i / SAMPLER_STATES;
        return stock.SetSamplerState(d, sampler < 16 ? sampler : D3DVERTEXTEXTURESAMPLER0 + sampler - 16,
                                     i % SAMPLER_STATES, value);
    }
    if (at < AT_TEXTURE)
        return stock.SetTextureStageState(d, (at - AT_STAGE) / STAGE_STATES,
                                          (at - AT_STAGE) % STAGE_STATES, value);
    if (at < AT_VERTEX_SHADER) {
        UINT sampler = at - AT_TEXTURE;
        return stock.SetTexture(d, sampler < 16 ? sampler : D3DVERTEXTEXTURESAMPLER0 + sampler - 16,
                                (IDirect3DBaseTexture9 *)value);
    }
    switch (at) {
    case AT_VERTEX_SHADER:
        return stock.SetVertexShader(d, (IDirect3DVertexShader9 *)value);
    case AT_PIXEL_SHADER:
        return stock.SetPixelShader(d, (IDirect3DPixelShader9 *)value);
    case AT_DECLARATION:
        return stock.SetVertexDeclaration(d, (IDirect3DVertexDeclaration9 *)value);
    case AT_INDICES:
        return stock.SetIndices(d, (IDirect3DIndexBuffer9 *)value);
    case AT_DEPTH:
        return stock.SetDepthStencilSurface(d, (IDirect3DSurface9 *)value);
    }
    if (at >= AT_TARGET)
        return stock.SetRenderTarget(d, at - AT_TARGET, (IDirect3DSurface9 *)value);
    UINT i = at - AT_STREAM;
    return stock.SetStreamSource(d, i, (IDirect3DVertexBuffer9 *)value, streams[i].want_offset,
                                 streams[i].want_stride);
}

static BOOL is_set(UINT at, DWORD value) {
    if (!cells[at].known || cells[at].have != value)
        return FALSE;
    // Setting a target also resets the viewport, even to the same target.
    if (at >= AT_TARGET)
        return at != AT_TARGET;
    if (at < AT_STREAM)
        return TRUE;
    UINT i = at - AT_STREAM;
    return streams[i].want_offset == streams[i].have_offset &&
           streams[i].want_stride == streams[i].have_stride;
}

static HRESULT pass(IDirect3DDevice9 *d, UINT at, DWORD value) {
    if (is_set(at, value))
        return D3D_OK;
    HRESULT result = apply(d, at, value);
    cells[at].known = SUCCEEDED(result);
    cells[at].have = value;
    if (at >= AT_STREAM && at < AT_TARGET) {
        streams[at - AT_STREAM].have_offset = streams[at - AT_STREAM].want_offset;
        streams[at - AT_STREAM].have_stride = streams[at - AT_STREAM].want_stride;
    }
    return result;
}

static HRESULT remember(UINT at, DWORD value) {
    Cell *c = &cells[at];
    if (at >= AT_OBJECTS && value)
        ((IUnknown *)value)->lpVtbl->AddRef((IUnknown *)value);
    if (c->queued)
        let_go(at, c->want);
    else
        queue[queued++] = at;
    c->want = value;
    c->queued = deferred = TRUE;
    return D3D_OK;
}

typedef HRESULT(WINAPI *SetConstants)(IDirect3DDevice9 *, UINT, const float *, UINT);

// Sends each run of registers that differ from what the device has.
static HRESULT send_constants(IDirect3DDevice9 *d, Constants *c, SetConstants set, UINT start,
                              const float *data, UINT count, BOOL only_queued) {
    const float(*in)[4] = (const float(*)[4])data;
    HRESULT result = D3D_OK;
    for (UINT i = 0; i < count;) {
        UINT n = 0;
        while (i + n < count && (!only_queued || c->queued[start + i + n]) &&
               !(c->known[start + i + n] && !memcmp(c->have[start + i + n], in[i + n], 16)))
            ++n;
        if (!n) {
            ++i;
            continue;
        }
        HRESULT r = set(d, start + i, in[i], n);
        memcpy(c->have[start + i], in[i], n * 16);
        memset(c->known + start + i, SUCCEEDED(r), n);
        if (FAILED(r))
            result = r;
        i += n;
    }
    return result;
}

static void send_queued(IDirect3DDevice9 *d, Constants *c, SetConstants set) {
    if (c->low < c->high) {
        send_constants(d, c, set, c->low, c->want[c->low], c->high - c->low, TRUE);
        memset(c->queued + c->low, 0, c->high - c->low);
    }
    c->low = CONSTANTS;
    c->high = 0;
}

static void flush(IDirect3DDevice9 *d) {
    deferred = FALSE;
    for (UINT i = 0; i < queued; ++i) {
        UINT at = queue[i];
        cells[at].queued = FALSE;
        pass(d, at, cells[at].want);
        let_go(at, cells[at].want);
    }
    queued = 0;
    send_queued(d, &vertex_constants, stock.SetVertexShaderConstantF);
    send_queued(d, &pixel_constants, stock.SetPixelShaderConstantF);
    // After the render target, which resets it.
    if (viewport_queued)
        stock.SetViewport(d, &want_viewport);
    viewport_queued = FALSE;
}

// Whether to pass a call straight on. Loading and movies may call from other threads, and what
// they set is unknown here.
static BOOL unfiltered(IDirect3DDevice9 *d) {
    if (!filtering || recording || d != filter_device)
        return TRUE;
    if (GetCurrentThreadId() != filter_thread) {
        InterlockedExchange(&foreign_calls, 1);
        return TRUE;
    }
    if (foreign_calls) {
        InterlockedExchange(&foreign_calls, 0);
        clear_known();
    }
    if (deferred && !link_replaying())
        flush(d);
    return FALSE;
}

static HRESULT set(IDirect3DDevice9 *d, UINT at, DWORD value) {
    return link_replaying() ? remember(at, value) : pass(d, at, value);
}

static HRESULT WINAPI set_render_state(IDirect3DDevice9 *d, D3DRENDERSTATETYPE state, DWORD value) {
    if ((UINT)state >= RENDER_STATES || unfiltered(d))
        return stock.SetRenderState(d, state, value);
    return set(d, AT_RENDER + state, value);
}

static HRESULT WINAPI get_render_state(IDirect3DDevice9 *d, D3DRENDERSTATETYPE state, DWORD *value) {
    if ((UINT)state >= RENDER_STATES || !value || unfiltered(d))
        return stock.GetRenderState(d, state, value);
    Cell *c = &cells[AT_RENDER + state];
    if (!c->queued && !c->known)
        return stock.GetRenderState(d, state, value);
    *value = c->queued ? c->want : c->have;
    return D3D_OK;
}

static int sampler_index(DWORD sampler) {
    if (sampler < 16)
        return sampler;
    return sampler >= D3DVERTEXTEXTURESAMPLER0 && sampler <= D3DVERTEXTEXTURESAMPLER3
               ? (int)(sampler - D3DVERTEXTEXTURESAMPLER0 + 16)
               : -1;
}

static HRESULT WINAPI set_sampler_state(IDirect3DDevice9 *d, DWORD sampler, D3DSAMPLERSTATETYPE type,
                                        DWORD value) {
    int i = sampler_index(sampler);
    if (i < 0 || (UINT)type >= SAMPLER_STATES || unfiltered(d))
        return stock.SetSamplerState(d, sampler, type, value);
    return set(d, AT_SAMPLER + i * SAMPLER_STATES + type, value);
}

static HRESULT WINAPI set_stage_state(IDirect3DDevice9 *d, DWORD stage, D3DTEXTURESTAGESTATETYPE type,
                                      DWORD value) {
    if (stage >= STAGES || (UINT)type >= STAGE_STATES || unfiltered(d))
        return stock.SetTextureStageState(d, stage, type, value);
    return set(d, AT_STAGE + stage * STAGE_STATES + type, value);
}

static HRESULT WINAPI set_texture(IDirect3DDevice9 *d, DWORD sampler, IDirect3DBaseTexture9 *texture) {
    int i = sampler_index(sampler);
    if (i < 0 || unfiltered(d))
        return stock.SetTexture(d, sampler, texture);
    return set(d, AT_TEXTURE + i, (DWORD)texture);
}

static HRESULT WINAPI set_vertex_shader(IDirect3DDevice9 *d, IDirect3DVertexShader9 *shader) {
    return unfiltered(d) ? stock.SetVertexShader(d, shader)
                         : set(d, AT_VERTEX_SHADER, (DWORD)shader);
}

static HRESULT WINAPI set_pixel_shader(IDirect3DDevice9 *d, IDirect3DPixelShader9 *shader) {
    return unfiltered(d) ? stock.SetPixelShader(d, shader) : set(d, AT_PIXEL_SHADER, (DWORD)shader);
}

static HRESULT WINAPI set_declaration(IDirect3DDevice9 *d, IDirect3DVertexDeclaration9 *declaration) {
    return unfiltered(d) ? stock.SetVertexDeclaration(d, declaration)
                         : set(d, AT_DECLARATION, (DWORD)declaration);
}

// An FVF replaces the declaration.
static HRESULT WINAPI set_fvf(IDirect3DDevice9 *d, DWORD fvf) {
    if (!unfiltered(d)) {
        if (deferred)
            flush(d);
        cells[AT_DECLARATION].known = FALSE;
    }
    return stock.SetFVF(d, fvf);
}

static HRESULT WINAPI set_indices(IDirect3DDevice9 *d, IDirect3DIndexBuffer9 *indices) {
    return unfiltered(d) ? stock.SetIndices(d, indices) : set(d, AT_INDICES, (DWORD)indices);
}

static HRESULT WINAPI set_stream(IDirect3DDevice9 *d, UINT stream, IDirect3DVertexBuffer9 *buffer,
                                 UINT offset, UINT stride) {
    if (stream >= STREAMS || unfiltered(d))
        return stock.SetStreamSource(d, stream, buffer, offset, stride);
    streams[stream].want_offset = offset;
    streams[stream].want_stride = stride;
    return set(d, AT_STREAM + stream, (DWORD)buffer);
}

static HRESULT set_constants(IDirect3DDevice9 *d, Constants *c, SetConstants real, UINT start,
                             const float *data, UINT count) {
    if (start >= CONSTANTS || count > CONSTANTS - start || !data || unfiltered(d))
        return real(d, start, data, count);
    if (!link_replaying())
        return send_constants(d, c, real, start, data, count, FALSE);
    if (!count)
        return D3D_OK;
    memcpy(c->want[start], data, count * 16);
    memset(c->queued + start, 1, count);
    c->low = min(c->low, start);
    c->high = max(c->high, start + count);
    deferred = TRUE;
    return D3D_OK;
}

static HRESULT WINAPI set_vertex_constants(IDirect3DDevice9 *d, UINT start, const float *data,
                                           UINT count) {
    return set_constants(d, &vertex_constants, stock.SetVertexShaderConstantF, start, data, count);
}

static HRESULT WINAPI set_pixel_constants(IDirect3DDevice9 *d, UINT start, const float *data,
                                          UINT count) {
    return set_constants(d, &pixel_constants, stock.SetPixelShaderConstantF, start, data, count);
}

static HRESULT WINAPI set_target(IDirect3DDevice9 *d, DWORD index, IDirect3DSurface9 *target) {
    if (index >= TARGETS || (!index && !target) || unfiltered(d))
        return stock.SetRenderTarget(d, index, target);
    if (!index)
        viewport_queued = FALSE;
    return set(d, AT_TARGET + index, (DWORD)target);
}

static HRESULT WINAPI set_depth(IDirect3DDevice9 *d, IDirect3DSurface9 *surface) {
    return unfiltered(d) ? stock.SetDepthStencilSurface(d, surface)
                         : set(d, AT_DEPTH, (DWORD)surface);
}

static HRESULT get_surface(UINT at, IDirect3DSurface9 **surface) {
    *surface = (IDirect3DSurface9 *)cells[at].want;
    if (!*surface)
        return D3DERR_NOTFOUND;
    (*surface)->lpVtbl->AddRef(*surface);
    return D3D_OK;
}

static HRESULT WINAPI get_target(IDirect3DDevice9 *d, DWORD index, IDirect3DSurface9 **target) {
    if (index >= TARGETS || !target || unfiltered(d) || !cells[AT_TARGET + index].queued)
        return stock.GetRenderTarget(d, index, target);
    return get_surface(AT_TARGET + index, target);
}

static HRESULT WINAPI get_depth(IDirect3DDevice9 *d, IDirect3DSurface9 **surface) {
    if (!surface || unfiltered(d) || !cells[AT_DEPTH].queued)
        return stock.GetDepthStencilSurface(d, surface);
    return get_surface(AT_DEPTH, surface);
}

static HRESULT WINAPI set_viewport(IDirect3DDevice9 *d, const D3DVIEWPORT9 *viewport) {
    if (!viewport || unfiltered(d) || !link_replaying())
        return stock.SetViewport(d, viewport);
    want_viewport = *viewport;
    viewport_queued = deferred = TRUE;
    return D3D_OK;
}

// Without the frame's draws, clearing or copying would only spoil what the last shown one left.
static HRESULT WINAPI clear(IDirect3DDevice9 *d, DWORD count, const D3DRECT *rects, DWORD flags,
                            D3DCOLOR color, float z, DWORD stencil) {
    if (!unfiltered(d) && link_replaying())
        return D3D_OK;
    return stock.Clear(d, count, rects, flags, color, z, stencil);
}

static HRESULT WINAPI stretch(IDirect3DDevice9 *d, IDirect3DSurface9 *from, const RECT *source,
                              IDirect3DSurface9 *to, const RECT *dest, D3DTEXTUREFILTERTYPE filter) {
    if (!unfiltered(d) && link_replaying())
        return D3D_OK;
    return stock.StretchRect(d, from, source, to, dest, filter);
}

static HRESULT WINAPI draw(IDirect3DDevice9 *d, D3DPRIMITIVETYPE type, UINT start, UINT count) {
    unfiltered(d);
    return link_replaying() ? D3D_OK : stock.DrawPrimitive(d, type, start, count);
}

static HRESULT WINAPI draw_indexed(IDirect3DDevice9 *d, D3DPRIMITIVETYPE type, INT base,
                                   UINT min_vertex, UINT vertices, UINT index, UINT count) {
    unfiltered(d);
    return link_replaying()
               ? D3D_OK
               : stock.DrawIndexedPrimitive(d, type, base, min_vertex, vertices, index, count);
}

// Drawing from memory unbinds the first stream, and the indices when there are any.
static HRESULT WINAPI draw_up(IDirect3DDevice9 *d, D3DPRIMITIVETYPE type, UINT count,
                              const void *vertices, UINT stride) {
    unfiltered(d);
    if (link_replaying())
        return D3D_OK;
    cells[AT_STREAM].known = FALSE;
    return stock.DrawPrimitiveUP(d, type, count, vertices, stride);
}

static HRESULT WINAPI draw_indexed_up(IDirect3DDevice9 *d, D3DPRIMITIVETYPE type, UINT min_vertex,
                                      UINT vertices, UINT count, const void *indices, D3DFORMAT format,
                                      const void *data, UINT stride) {
    unfiltered(d);
    if (link_replaying())
        return D3D_OK;
    cells[AT_STREAM].known = cells[AT_INDICES].known = FALSE;
    return stock.DrawIndexedPrimitiveUP(d, type, min_vertex, vertices, count, indices, format, data,
                                        stride);
}

// Overlays also draw from EndScene, where a frame that isn't shown has no place for them.
static HRESULT WINAPI begin_scene(IDirect3DDevice9 *d) {
    if (!unfiltered(d) && link_replaying())
        return D3D_OK;
    HRESULT result = stock.BeginScene(d);
    if (SUCCEEDED(result))
        measure_scene(d);
    return result;
}

static HRESULT WINAPI end_scene(IDirect3DDevice9 *d) {
    return !unfiltered(d) && link_replaying() ? D3D_OK : stock.EndScene(d);
}

// The game doesn't use state blocks, but an overlay puts the state back with one.
static HRESULT WINAPI apply_block(IDirect3DStateBlock9 *block) {
    HRESULT result = stock_block.Apply(block);
    clear_known();
    return result;
}

static HRESULT watch_block(HRESULT result, IDirect3DStateBlock9 **block) {
    if (SUCCEEDED(result) && block && *block)
        replace((void **)&(*block)->lpVtbl->Apply, apply_block, (void **)&stock_block.Apply);
    return result;
}

static HRESULT WINAPI create_block(IDirect3DDevice9 *d, D3DSTATEBLOCKTYPE type,
                                   IDirect3DStateBlock9 **block) {
    if (!unfiltered(d) && deferred)
        flush(d);
    return watch_block(stock.CreateStateBlock(d, type, block), block);
}

// What is set while recording goes to the block, not the device.
static HRESULT WINAPI begin_block(IDirect3DDevice9 *d) {
    if (!unfiltered(d) && deferred)
        flush(d);
    recording = TRUE;
    return stock.BeginStateBlock(d);
}

static HRESULT WINAPI end_block(IDirect3DDevice9 *d, IDirect3DStateBlock9 **block) {
    recording = FALSE;
    return watch_block(stock.EndStateBlock(d, block), block);
}

// D3DX's effects only set device state in a pass, so without draws there is nothing to set it
// for. A parameter set meanwhile stays marked as changed until the next pass that runs. The game
// keeps D3DX's state saving off, so no state is put back at End either.
typedef HRESULT(WINAPI *BeginPass)(void *effect, UINT pass);
typedef HRESULT(WINAPI *EffectCall)(void *effect);
static const BeginPass stock_begin_pass = (BeginPass)0x58c9e1;
static const EffectCall stock_commit_changes = (EffectCall)0x58c926;
static const EffectCall stock_end_pass = (EffectCall)0x579e1d;

static BOOL skip_pass(void) {
    return link_replaying() && filtering && GetCurrentThreadId() == filter_thread;
}

static HRESULT WINAPI begin_pass(void *effect, UINT pass_index) {
    return skip_pass() ? D3D_OK : stock_begin_pass(effect, pass_index);
}

static HRESULT WINAPI commit_changes(void *effect) {
    return skip_pass() ? D3D_OK : stock_commit_changes(effect);
}

static HRESULT WINAPI end_pass(void *effect) {
    return skip_pass() ? D3D_OK : stock_end_pass(effect);
}

// The methods are next to each other in the effect class's table at 0x712588.
static void skip_passes(void) {
    void **slots = (void **)(0x712588 + 0x108);
    if (slots[0] != (void *)stock_begin_pass || slots[1] != (void *)stock_commit_changes ||
        slots[2] != (void *)stock_end_pass)
        return;
    void *original;
    replace(&slots[0], begin_pass, &original);
    replace(&slots[1], commit_changes, &original);
    replace(&slots[2], end_pass, &original);
}

// PODRACE_PC_STATE_FILTER=0 turns the filter off, to tell whether it causes a wrong picture.
static void filter_install(IDirect3DDevice9 *d) {
    IDirect3DDevice9Vtbl *v = (IDirect3DDevice9Vtbl *)d->lpVtbl;
    const char *off = getenv("PODRACE_PC_STATE_FILTER");
    filter_forget();
    filter_device = d;
    filter_thread = GetCurrentThreadId();
    recording = FALSE;
    filtering = !off || strcmp(off, "0");
#define HOOK(name, hook) replace((void **)&v->name, hook, (void **)&stock.name)
    HOOK(DrawPrimitive, draw);
    HOOK(DrawIndexedPrimitive, draw_indexed);
    HOOK(DrawPrimitiveUP, draw_up);
    HOOK(DrawIndexedPrimitiveUP, draw_indexed_up);
    HOOK(Clear, clear);
    HOOK(StretchRect, stretch);
    HOOK(SetRenderState, set_render_state);
    HOOK(GetRenderState, get_render_state);
    HOOK(SetSamplerState, set_sampler_state);
    HOOK(SetTextureStageState, set_stage_state);
    HOOK(SetTexture, set_texture);
    HOOK(SetVertexShader, set_vertex_shader);
    HOOK(SetPixelShader, set_pixel_shader);
    HOOK(SetVertexDeclaration, set_declaration);
    HOOK(SetFVF, set_fvf);
    HOOK(SetIndices, set_indices);
    HOOK(SetStreamSource, set_stream);
    HOOK(SetVertexShaderConstantF, set_vertex_constants);
    HOOK(SetPixelShaderConstantF, set_pixel_constants);
    HOOK(SetRenderTarget, set_target);
    HOOK(GetRenderTarget, get_target);
    HOOK(SetDepthStencilSurface, set_depth);
    HOOK(GetDepthStencilSurface, get_depth);
    HOOK(SetViewport, set_viewport);
    HOOK(CreateStateBlock, create_block);
    HOOK(BeginStateBlock, begin_block);
    HOOK(EndStateBlock, end_block);
    HOOK(BeginScene, begin_scene);
    HOOK(EndScene, end_scene);
#undef HOOK
    skip_passes();
}
