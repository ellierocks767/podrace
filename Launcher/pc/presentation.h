// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "link.h"
#include "window.h"

// D3D objects never enter the simulation image. Replaying the game's draw
// code matters (RNG, collision locators, input latch). Only the final D3D
// submission can be discarded when checking an unchanged input history.
static HRESULT(WINAPI *primitive)(IDirect3DDevice9 *, D3DPRIMITIVETYPE, UINT, UINT);
static HRESULT(WINAPI *indexed)(IDirect3DDevice9 *, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);

static HRESULT WINAPI draw(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type, UINT start,
                           UINT count) {
    return link_verifying() ? D3D_OK : primitive(device, type, start, count);
}

static HRESULT WINAPI draw_indexed(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type, INT base,
                                   UINT min_vertex, UINT vertices, UINT index, UINT count) {
    return link_verifying() ? D3D_OK
                            : indexed(device, type, base, min_vertex, vertices, index, count);
}

typedef struct {
    IDirect3DSurface9 *surface;
    unsigned frame;
} Picture;
static Picture pictures[WINDOW + 1];
static unsigned shown;

static void release_pictures(void) {
    for (unsigned i = 0; i < ARRAYSIZE(pictures); ++i) {
        IDirect3DSurface9 *surface = pictures[i].surface;
        if (surface)
            surface->lpVtbl->Release(surface);
        pictures[i] = (Picture){0};
    }
}

// Hold speculative pictures until their inputs agree. A correction replaces
// the old picture in the same slot. Never present an intermediate replay.
static BOOL confirmed_picture(IDirect3DDevice9 *device) {
    if (link_verifying())
        return FALSE;
    unsigned frame = link_current(), final = link_confirmed();
    if (frame <= final && !link_replaying()) {
        shown = frame;
        return TRUE;
    }
    Picture *slot = &pictures[frame % ARRAYSIZE(pictures)];
    IDirect3DSurface9 *back;
    if (FAILED(device->lpVtbl->GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) {
        link_fallback();
        return FALSE;
    }
    if (!slot->surface) {
        D3DSURFACE_DESC d;
        if (SUCCEEDED(back->lpVtbl->GetDesc(back, &d)))
            device->lpVtbl->CreateRenderTarget(device, d.Width, d.Height, d.Format,
                                               d.MultiSampleType, d.MultiSampleQuality, FALSE,
                                               &slot->surface, NULL);
    }
    slot->frame = 0;
    if (slot->surface && SUCCEEDED(device->lpVtbl->StretchRect(device, back, NULL, slot->surface,
                                                               NULL, D3DTEXF_NONE)))
        slot->frame = frame;
    else
        link_fallback();
    Picture *ready = &pictures[final % ARRAYSIZE(pictures)];
    BOOL show = !link_replaying() && final > shown && ready->frame == final;
    if (show) {
        if (SUCCEEDED(device->lpVtbl->StretchRect(device, ready->surface, NULL, back, NULL,
                                                  D3DTEXF_NONE)))
            shown = final;
        else {
            link_fallback();
            show = FALSE;
        }
    }
    back->lpVtbl->Release(back);
    return show;
}
