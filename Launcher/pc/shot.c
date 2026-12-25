// SPDX-License-Identifier: GPL-2.0-or-later
#include "shot.h"
#include <stdio.h>
#include <stdlib.h>

static BOOL save(IDirect3DDevice9 *device, IDirect3DSurface9 *shown, unsigned frame) {
    D3DSURFACE_DESC desc;
    IDirect3DSurface9 *copy = NULL;
    D3DLOCKED_RECT bits;
    if (FAILED(shown->lpVtbl->GetDesc(shown, &desc)) ||
        (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8) ||
        FAILED(device->lpVtbl->CreateOffscreenPlainSurface(device, desc.Width, desc.Height, desc.Format,
                                                           D3DPOOL_SYSTEMMEM, &copy, NULL)))
        return FALSE;
    BOOL saved = FALSE;
    if (SUCCEEDED(device->lpVtbl->GetRenderTargetData(device, shown, copy)) &&
        SUCCEEDED(copy->lpVtbl->LockRect(copy, &bits, NULL, D3DLOCK_READONLY))) {
        char name[32];
        snprintf(name, sizeof(name), "shot-%u.bmp", frame);
        FILE *file = fopen(name, "wb");
        if (file) {
            unsigned row = desc.Width * 4;
            BITMAPFILEHEADER head = {.bfType = 0x4d42, .bfOffBits = sizeof(head) + sizeof(BITMAPINFOHEADER)};
            BITMAPINFOHEADER info = {.biSize = sizeof(info), .biWidth = (LONG)desc.Width,
                                     .biHeight = -(LONG)desc.Height, .biPlanes = 1, .biBitCount = 32};
            head.bfSize = head.bfOffBits + row * desc.Height;
            saved = fwrite(&head, sizeof(head), 1, file) && fwrite(&info, sizeof(info), 1, file);
            for (unsigned y = 0; saved && y < desc.Height; ++y)
                saved = fwrite((const BYTE *)bits.pBits + y * bits.Pitch, row, 1, file);
            saved &= !fclose(file);
        }
        copy->lpVtbl->UnlockRect(copy);
    }
    copy->lpVtbl->Release(copy);
    return saved;
}

void shot_take(IDirect3DDevice9 *device, IDirect3DSurface9 *shown, unsigned frame) {
    static char list[512];
    static char *next;
    if (!next) {
        if (GetEnvironmentVariableA("PODRACE_PC_TEST_SHOTS", list, sizeof(list)) >= sizeof(list))
            list[0] = 0;
        next = list;
    }
    unsigned wanted = 0;
    // Only the last of those that have passed, if a loading screen went over several.
    while (*next && strtoul(next, NULL, 10) <= frame) {
        wanted = strtoul(next, &next, 10);
        next += strcspn(next, "0123456789");
    }
    if (!wanted)
        return;
    fprintf(stderr, "Podrace PC: picture of frame %u %s\n", wanted,
            save(device, shown, wanted) ? "saved" : "couldn't be saved");
    fflush(stderr);
}
