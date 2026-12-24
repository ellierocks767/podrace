// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "picture.h"

// Fullscreen without a mode the monitor or driver would stretch, in exclusive fullscreen or a
// window that covers the monitor. The screen keeps the desktop's resolution. An ordinary window
// goes the same way in Wine, where a tiling desktop picks its size and shape. The game draws into a surface of its own size, which it gets as its back buffer,
// and each frame shown is scaled from there onto the real one.
static BOOL cfg_output;
static SRWLOCK picture_lock = SRWLOCK_INIT;
static HWND display_window;
static BOOL cfg_borderless;
static BOOL cfg_fit_window; // the window may get another size than it asked for
static _Thread_local BOOL showing; // the thread in the real Present, where overlays want the real back buffer
static IDirect3DDevice9 *picture_device;
static IDirect3DSurface9 *picture, *picture_depth, *picture_resolved;
static HRESULT(WINAPI *stock_back_buffer)(IDirect3DDevice9 *, UINT, UINT, D3DBACKBUFFER_TYPE,
                                          IDirect3DSurface9 **);

static HRESULT WINAPI hooked_back_buffer(IDirect3DDevice9 *device, UINT chain, UINT index,
                                         D3DBACKBUFFER_TYPE type, IDirect3DSurface9 **out) {
    if (showing || chain || !out)
        return stock_back_buffer(device, chain, index, type, out);
    AcquireSRWLockShared(&picture_lock);
    IDirect3DSurface9 *surface = device == picture_device ? picture : NULL;
    if (surface)
        surface->lpVtbl->AddRef(surface);
    ReleaseSRWLockShared(&picture_lock);
    if (!surface)
        return stock_back_buffer(device, chain, index, type, out);
    *out = surface;
    return D3D_OK;
}

static IDirect3DSurface9 *real_back_buffer(IDirect3DDevice9 *device) {
    IDirect3DSurface9 *real = NULL;
    return SUCCEEDED(stock_back_buffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &real)) ? real : NULL;
}

static void drop(IDirect3DSurface9 **surface) {
    if (*surface)
        (*surface)->lpVtbl->Release(*surface);
    *surface = NULL;
}

// Before a Reset, which fails while any of these is alive, or a new device. Without `device`
// the old one is already gone from the game's side.
static void output_close_locked(IDirect3DDevice9 *device) {
    if (device && picture) {
        IDirect3DSurface9 *real = real_back_buffer(device);
        if (real) {
            stock.SetRenderTarget(device, 0, real);
            real->lpVtbl->Release(real);
        }
        if (picture_depth)
            stock.SetDepthStencilSurface(device, NULL);
    }
    picture_device = NULL;
    drop(&picture);
    drop(&picture_depth);
    drop(&picture_resolved);
}

// The monitor the game's window is on.
static RECT monitor_rect(void) {
    MONITORINFO info = {.cbSize = sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(display_window, MONITOR_DEFAULTTOPRIMARY), &info))
        return (RECT){0};
    return info.rcMonitor;
}

// Where the picture goes in a back buffer of this size. A window manager may give the window
// another size than the monitor's. The whole buffer is then scaled to it, so allow for that.
static RECT picture_in(LONG width, LONG height) {
    RECT client;
    if (!cfg_fit_window || !GetClientRect(display_window, &client) || IsRectEmpty(&client) ||
        (client.right == width && client.bottom == height))
        return picture_on(width, height);
    RECT at = picture_on(client.right, client.bottom);
    return (RECT){MulDiv(at.left, width, client.right), MulDiv(at.top, height, client.bottom),
                  MulDiv(at.right, width, client.right), MulDiv(at.bottom, height, client.bottom)};
}

// What the device really gets, for what the game asked for.
static BOOL output_mode(const D3DPRESENT_PARAMETERS *game, D3DPRESENT_PARAMETERS *real) {
    *real = *game;
    if (!cfg_output || (game->Windowed && !cfg_fit_window))
        return FALSE;
    if (game->Windowed) {
        // Presenting only the picture's part of the window would leave the bars to whatever it
        // held before, and DXVK would copy each frame through GDI.
        if (cfg_borderless) {
            RECT screen = monitor_rect();
            if (IsRectEmpty(&screen))
                return FALSE;
            real->BackBufferWidth = screen.right - screen.left;
            real->BackBufferHeight = screen.bottom - screen.top;
        }
    } else {
        // The game never changes the resolution this way, so the current one is the desktop's.
        DEVMODEW desktop;
        memset(&desktop, 0, sizeof(desktop));
        desktop.dmSize = sizeof(desktop);
        if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &desktop))
            return FALSE;
        if (!desktop.dmPelsWidth || !desktop.dmPelsHeight)
            return FALSE;
        real->BackBufferWidth = desktop.dmPelsWidth;
        real->BackBufferHeight = desktop.dmPelsHeight;
        // 0 and 1 mean the hardware's default.
        real->FullScreen_RefreshRateInHz = desktop.dmDisplayFrequency > 1 ? desktop.dmDisplayFrequency : 0;
    }
    real->MultiSampleType = D3DMULTISAMPLE_NONE;
    real->MultiSampleQuality = 0;
    real->EnableAutoDepthStencil = FALSE;
    real->Flags &= ~(DWORD)(D3DPRESENTFLAG_DISCARD_DEPTHSTENCIL | D3DPRESENTFLAG_LOCKABLE_BACKBUFFER);
    return TRUE;
}

// After the device was made or reset. The game finds its own size and depth buffer bound.
static HRESULT output_open_locked(IDirect3DDevice9 *device, const D3DPRESENT_PARAMETERS *game) {
    IDirect3DSurface9 *real = real_back_buffer(device);
    if (!real)
        return D3DERR_NOTFOUND;
    D3DSURFACE_DESC desc;
    HRESULT result = real->lpVtbl->GetDesc(real, &desc);
    UINT w = game->BackBufferWidth, h = game->BackBufferHeight;
    D3DMULTISAMPLE_TYPE samples = game->MultiSampleType;
    BOOL lockable = !samples && (game->Flags & D3DPRESENTFLAG_LOCKABLE_BACKBUFFER) != 0;
    if (SUCCEEDED(result))
        result = device->lpVtbl->CreateRenderTarget(device, w, h, desc.Format, samples, game->MultiSampleQuality,
                                                    lockable, &picture, NULL);
    // Samples are resolved at the same size first: not every driver also scales them.
    if (SUCCEEDED(result) && samples)
        result = device->lpVtbl->CreateRenderTarget(device, w, h, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE,
                                                    &picture_resolved, NULL);
    if (SUCCEEDED(result) && game->EnableAutoDepthStencil)
        result = device->lpVtbl->CreateDepthStencilSurface(
            device, w, h, game->AutoDepthStencilFormat, samples, game->MultiSampleQuality,
            (game->Flags & D3DPRESENTFLAG_DISCARD_DEPTHSTENCIL) != 0, &picture_depth, NULL);
    if (SUCCEEDED(result))
        result = stock.SetRenderTarget(device, 0, picture);
    if (SUCCEEDED(result) && picture_depth)
        result = stock.SetDepthStencilSurface(device, picture_depth);
    // A device made with a depth buffer starts with testing on, one without starts with it off.
    if (SUCCEEDED(result) && picture_depth)
        result = stock.SetRenderState(device, D3DRS_ZENABLE, D3DZB_TRUE);
    if (SUCCEEDED(result)) {
        picture_device = device;
        device->lpVtbl->ColorFill(device, picture, NULL, 0);
        fprintf(stderr, "Podrace PC: display: %ux%u picture on a %ux%u screen\n", w, h, desc.Width, desc.Height);
    } else {
        output_close_locked(device);
    }
    real->lpVtbl->Release(real);
    return result;
}

// Changes no device state, so neither the game nor the state filter notices. False if the frame
// didn't reach the back buffer.
static BOOL output_show_locked(IDirect3DDevice9 *device) {
    if (!picture)
        return TRUE;
    IDirect3DSurface9 *real = real_back_buffer(device);
    if (!real)
        return FALSE;
    HRESULT result = D3D_OK;
    D3DSURFACE_DESC from, to;
    picture->lpVtbl->GetDesc(picture, &from);
    real->lpVtbl->GetDesc(real, &to);
    RECT at = picture_in((LONG)to.Width, (LONG)to.Height);
    const RECT bars[] = {{0, 0, (LONG)to.Width, at.top},
                         {0, at.bottom, (LONG)to.Width, (LONG)to.Height},
                         {0, at.top, at.left, at.bottom},
                         {at.right, at.top, (LONG)to.Width, at.bottom}};
    for (UINT i = 0; i < ARRAYSIZE(bars); ++i)
        if (bars[i].left < bars[i].right && bars[i].top < bars[i].bottom)
            device->lpVtbl->ColorFill(device, real, &bars[i], 0);
    IDirect3DSurface9 *source = picture;
    if (picture_resolved) {
        result = stock.StretchRect(device, picture, NULL, picture_resolved, NULL, D3DTEXF_NONE);
        source = picture_resolved;
    }
    BOOL same = at.right - at.left == (LONG)from.Width && at.bottom - at.top == (LONG)from.Height;
    if (SUCCEEDED(result))
        result = stock.StretchRect(device, source, NULL, real, &at, same ? D3DTEXF_NONE : D3DTEXF_LINEAR);
    real->lpVtbl->Release(real);
    return SUCCEEDED(result);
}

static void output_close(IDirect3DDevice9 *device) {
    AcquireSRWLockExclusive(&picture_lock);
    output_close_locked(device);
    ReleaseSRWLockExclusive(&picture_lock);
}

static HRESULT output_open(IDirect3DDevice9 *device, const D3DPRESENT_PARAMETERS *game) {
    AcquireSRWLockExclusive(&picture_lock);
    HRESULT result = output_open_locked(device, game);
    ReleaseSRWLockExclusive(&picture_lock);
    return result;
}

static BOOL output_show(IDirect3DDevice9 *device) {
    AcquireSRWLockShared(&picture_lock);
    BOOL drew = output_show_locked(device);
    ReleaseSRWLockShared(&picture_lock);
    return drew;
}
