// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "link.h"

// D3D objects never enter the simulation image. Replaying the game's draw
// code matters (RNG, collision locators, input latch), but only the last frame
// of a replay is shown, so the others never submit their triangles to the GPU.
static HRESULT(WINAPI *primitive)(IDirect3DDevice9 *, D3DPRIMITIVETYPE, UINT, UINT);
static HRESULT(WINAPI *indexed)(IDirect3DDevice9 *, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);

static HRESULT WINAPI draw(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type, UINT start,
                           UINT count) {
    return link_replaying() ? D3D_OK : primitive(device, type, start, count);
}

static HRESULT WINAPI draw_indexed(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type, INT base,
                                   UINT min_vertex, UINT vertices, UINT index, UINT count) {
    return link_replaying() ? D3D_OK
                            : indexed(device, type, base, min_vertex, vertices, index, count);
}
