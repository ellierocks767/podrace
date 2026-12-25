// SPDX-License-Identifier: GPL-2.0-or-later
// Pictures of the game for pair.py --shots: PODRACE_PC_TEST_SHOTS lists the frames, with commas between.
#pragma once
#include <d3d9.h>

// Just before the picture is shown. The first one shown from each of those frames on is saved in the
// current folder, as shot-FRAME.bmp.
void shot_take(IDirect3DDevice9 *device, IDirect3DSurface9 *shown, unsigned frame);
