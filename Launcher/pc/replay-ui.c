// SPDX-License-Identifier: GPL-2.0-or-later
// D3D9 replay controls overlay and unified input handler for PC replays, matching the GameCube
// replay player's layout, shortcuts, markers, hover tooltip, drag scrubbing and 2.5 s auto-hide.
#include "replay-ui.h"
#include "pacing.h"
#include "present.h"
#include "replay.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <windowsx.h>
#include <xinput.h>

enum {
    STEP_SKIP_FRAMES = 60 * 5,  // 5 s (Left/Right)
    BIG_SKIP_FRAMES = 60 * 10,  // 10 s (J/L)
    AUTO_HIDE_MS = 2500,
    DRAG_SEEK_MS = 100,
    MAX_VERTS = 32768,
};

typedef struct {
    float x, y, z, rhw;
    D3DCOLOR color;
} UiVert;

typedef struct {
    float x0, y0, x1, y1;
} NRect;

static BOOL nrect_hit(NRect r, float x, float y) {
    return r.x1 > r.x0 && r.y1 > r.y0 && x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

typedef struct {
    BOOL valid;
    NRect bar;
    NRect track_hit;
    float track_x0, track_x1;
    NRect btn_prev_level, btn_back, btn_step_back, btn_play, btn_step_fwd, btn_fwd, btn_next_level;
    NRect btn_speed_down, btn_speed, btn_speed_up, btn_stop;
} UiLayout;

static HWND ui_hwnd;
static WNDPROC orig_wndproc;
static IDirect3DStateBlock9 *saved_state;
static UiVert verts[MAX_VERTS];
static UINT vert_count;

static volatile LONG ui_dirty;
static double last_activity_ms;
static double last_draw_ms = -1.0;
static float bar_alpha = 1.0f;

static float ptr_x = -1.0f, ptr_y = -1.0f;
static BOOL ptr_inside;
static BOOL dragging;
static uint32_t drag_frame;
static double last_drag_seek_ms;
static UiLayout cur_layout;
static WORD prev_xinput_buttons;
static double next_pad_poll_ms;

// --- Compact 5x7 bitmap font (ASCII 32..126 + middle dot 0xB7) -----------------------------------
// Each glyph is 5 columns (LSB = top row, 7 bits used).
static const uint8_t font5x7[96][5] = {
    {0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x00,0x00,0x5f,0x00,0x00}, // '!'
    {0x00,0x07,0x00,0x07,0x00}, // '"'
    {0x14,0x7f,0x14,0x7f,0x14}, // '#'
    {0x24,0x2a,0x7f,0x2a,0x12}, // '$'
    {0x23,0x13,0x08,0x64,0x62}, // '%'
    {0x36,0x49,0x55,0x22,0x50}, // '&'
    {0x00,0x05,0x03,0x00,0x00}, // '\''
    {0x00,0x1c,0x22,0x41,0x00}, // '('
    {0x00,0x41,0x22,0x1c,0x00}, // ')'
    {0x14,0x08,0x3e,0x08,0x14}, // '*'
    {0x08,0x08,0x3e,0x08,0x08}, // '+'
    {0x00,0x50,0x30,0x00,0x00}, // ','
    {0x08,0x08,0x08,0x08,0x08}, // '-'
    {0x00,0x60,0x60,0x00,0x00}, // '.'
    {0x20,0x10,0x08,0x04,0x02}, // '/'
    {0x3e,0x51,0x49,0x45,0x3e}, // '0'
    {0x00,0x42,0x7f,0x40,0x00}, // '1'
    {0x42,0x61,0x51,0x49,0x46}, // '2'
    {0x21,0x41,0x45,0x4b,0x31}, // '3'
    {0x18,0x14,0x12,0x7f,0x10}, // '4'
    {0x27,0x45,0x45,0x45,0x39}, // '5'
    {0x3c,0x4a,0x49,0x49,0x30}, // '6'
    {0x01,0x71,0x09,0x05,0x03}, // '7'
    {0x36,0x49,0x49,0x49,0x36}, // '8'
    {0x06,0x49,0x49,0x29,0x1e}, // '9'
    {0x00,0x36,0x36,0x00,0x00}, // ':'
    {0x00,0x56,0x36,0x00,0x00}, // ';'
    {0x08,0x14,0x22,0x41,0x00}, // '<'
    {0x14,0x14,0x14,0x14,0x14}, // '='
    {0x00,0x41,0x22,0x14,0x08}, // '>'
    {0x02,0x01,0x51,0x09,0x06}, // '?'
    {0x32,0x49,0x79,0x41,0x3e}, // '@'
    {0x7e,0x11,0x11,0x11,0x7e}, // 'A'
    {0x7f,0x49,0x49,0x49,0x36}, // 'B'
    {0x3e,0x41,0x41,0x41,0x22}, // 'C'
    {0x7f,0x41,0x41,0x22,0x1c}, // 'D'
    {0x7f,0x49,0x49,0x49,0x41}, // 'E'
    {0x7f,0x09,0x09,0x09,0x01}, // 'F'
    {0x3e,0x41,0x49,0x49,0x7a}, // 'G'
    {0x7f,0x08,0x08,0x08,0x7f}, // 'H'
    {0x00,0x41,0x7f,0x41,0x00}, // 'I'
    {0x20,0x40,0x41,0x3f,0x01}, // 'J'
    {0x7f,0x08,0x14,0x22,0x41}, // 'K'
    {0x7f,0x40,0x40,0x40,0x40}, // 'L'
    {0x7f,0x02,0x0c,0x02,0x7f}, // 'M'
    {0x7f,0x04,0x08,0x10,0x7f}, // 'N'
    {0x3e,0x41,0x41,0x41,0x3e}, // 'O'
    {0x7f,0x09,0x09,0x09,0x06}, // 'P'
    {0x3e,0x41,0x51,0x21,0x5e}, // 'Q'
    {0x7f,0x09,0x19,0x29,0x46}, // 'R'
    {0x46,0x49,0x49,0x49,0x31}, // 'S'
    {0x01,0x01,0x7f,0x01,0x01}, // 'T'
    {0x3f,0x40,0x40,0x40,0x3f}, // 'U'
    {0x1f,0x20,0x40,0x20,0x1f}, // 'V'
    {0x3f,0x40,0x38,0x40,0x3f}, // 'W'
    {0x63,0x14,0x08,0x14,0x63}, // 'X'
    {0x07,0x08,0x70,0x08,0x07}, // 'Y'
    {0x61,0x51,0x49,0x45,0x43}, // 'Z'
    {0x00,0x7f,0x41,0x41,0x00}, // '['
    {0x02,0x04,0x08,0x10,0x20}, // '\\'
    {0x00,0x41,0x41,0x7f,0x00}, // ']'
    {0x04,0x02,0x01,0x02,0x04}, // '^'
    {0x40,0x40,0x40,0x40,0x40}, // '_'
    {0x00,0x01,0x02,0x04,0x00}, // '`'
    {0x20,0x54,0x54,0x54,0x78}, // 'a'
    {0x7f,0x48,0x44,0x44,0x38}, // 'b'
    {0x38,0x44,0x44,0x44,0x20}, // 'c'
    {0x38,0x44,0x44,0x48,0x7f}, // 'd'
    {0x38,0x54,0x54,0x54,0x18}, // 'e'
    {0x08,0x7e,0x09,0x01,0x02}, // 'f'
    {0x0c,0x52,0x52,0x52,0x3e}, // 'g'
    {0x7f,0x08,0x04,0x04,0x78}, // 'h'
    {0x00,0x44,0x7d,0x40,0x00}, // 'i'
    {0x20,0x40,0x44,0x3d,0x00}, // 'j'
    {0x7f,0x10,0x28,0x44,0x00}, // 'k'
    {0x00,0x41,0x7f,0x40,0x00}, // 'l'
    {0x7c,0x04,0x18,0x04,0x78}, // 'm'
    {0x7c,0x08,0x04,0x04,0x78}, // 'n'
    {0x38,0x44,0x44,0x44,0x38}, // 'o'
    {0x7c,0x14,0x14,0x14,0x08}, // 'p'
    {0x08,0x14,0x14,0x18,0x7c}, // 'q'
    {0x7c,0x08,0x04,0x04,0x08}, // 'r'
    {0x48,0x54,0x54,0x54,0x20}, // 's'
    {0x04,0x3f,0x44,0x40,0x20}, // 't'
    {0x3c,0x40,0x40,0x20,0x7c}, // 'u'
    {0x1c,0x20,0x40,0x20,0x1c}, // 'v'
    {0x3c,0x40,0x30,0x40,0x3c}, // 'w'
    {0x44,0x28,0x10,0x28,0x44}, // 'x'
    {0x0c,0x50,0x50,0x50,0x3c}, // 'y'
    {0x44,0x64,0x54,0x4c,0x44}, // 'z'
    {0x00,0x08,0x36,0x41,0x00}, // '{'
    {0x00,0x00,0x7f,0x00,0x00}, // '|'
    {0x00,0x41,0x36,0x08,0x00}, // '}'
    {0x10,0x08,0x08,0x10,0x08}, // '~'
    {0x00,0x00,0x18,0x18,0x00}, // 127: middle dot placeholder
};

static D3DCOLOR rgba_a(int r, int g, int b, int a, float alpha) {
    int aa = (int)(a * alpha + 0.5f);
    if (aa < 0) aa = 0;
    if (aa > 255) aa = 255;
    return D3DCOLOR_ARGB(aa, r, g, b);
}

static void push_tri(float x0, float y0, float x1, float y1, float x2, float y2, D3DCOLOR c) {
    if (vert_count + 3 > MAX_VERTS)
        return;
    verts[vert_count++] = (UiVert){x0 - 0.5f, y0 - 0.5f, 0.0f, 1.0f, c};
    verts[vert_count++] = (UiVert){x1 - 0.5f, y1 - 0.5f, 0.0f, 1.0f, c};
    verts[vert_count++] = (UiVert){x2 - 0.5f, y2 - 0.5f, 0.0f, 1.0f, c};
}

static void push_rect(float x0, float y0, float x1, float y1, D3DCOLOR c) {
    if (x1 <= x0 || y1 <= y0)
        return;
    push_tri(x0, y0, x1, y0, x1, y1, c);
    push_tri(x0, y0, x1, y1, x0, y1, c);
}

static void push_border(float x0, float y0, float x1, float y1, float t, D3DCOLOR c) {
    push_rect(x0, y0, x1, y0 + t, c);
    push_rect(x0, y1 - t, x1, y1, c);
    push_rect(x0, y0 + t, x0 + t, y1 - t, c);
    push_rect(x1 - t, y0 + t, x1, y1 - t, c);
}

static void push_circle(float cx, float cy, float r, D3DCOLOR c) {
    const int segs = 12;
    for (int i = 0; i < segs; ++i) {
        float a0 = (float)i * (6.2831853f / segs);
        float a1 = (float)(i + 1) * (6.2831853f / segs);
        push_tri(cx, cy, cx + cosf(a0) * r, cy + sinf(a0) * r, cx + cosf(a1) * r, cy + sinf(a1) * r, c);
    }
}

static float text_width(const char *s, float scale) {
    size_t glyphs = 0;
    for (; *s; ++s, ++glyphs) {
        if ((unsigned char)s[0] == 0xc2 && (unsigned char)s[1] == 0xb7)
            ++s;
    }
    return glyphs ? (float)glyphs * 6.0f * scale - scale : 0.0f;
}

static void push_text(float x, float y, float scale, D3DCOLOR c, const char *s) {
    float cx = floorf(x + 0.5f), cy = floorf(y + 0.5f);
    for (; *s; ++s, cx += 6.0f * scale) {
        unsigned char ch = (unsigned char)*s;
        int idx;
        if (ch == 0xc2 && (unsigned char)s[1] == 0xb7) {
            ++s;
            idx = 95;
        } else {
            idx = (ch >= 32 && ch <= 126) ? (ch - 32) : (ch == 0xb7 ? 95 : 0);
        }
        const uint8_t *cols = font5x7[idx];
        for (int col = 0; col < 5; ++col) {
            uint8_t bits = cols[col];
            if (!bits)
                continue;
            for (int row = 0; row < 7; ++row) {
                if (bits & (1u << row)) {
                    float px = cx + (float)col * scale;
                    float py = cy + (float)row * scale;
                    push_rect(px, py, px + scale, py + scale, c);
                }
            }
        }
    }
}

static void fmt_time(uint32_t frame, char *out, size_t cap) {
    uint32_t secs = frame / 60;
    uint32_t h = secs / 3600, m = (secs / 60) % 60, s = secs % 60;
    if (h)
        snprintf(out, cap, "%u:%02u:%02u", h, m, s);
    else
        snprintf(out, cap, "%u:%02u", m, s);
}

static void fmt_split_time(uint32_t frames, char *out, size_t cap) {
    uint32_t cs = (frames % 60) * 100 / 60;
    uint32_t secs = frames / 60;
    uint32_t h = secs / 3600, m = (secs / 60) % 60, s = secs % 60;
    if (h)
        snprintf(out, cap, "%u:%02u:%02u.%02u", h, m, s, cs);
    else
        snprintf(out, cap, "%u:%02u.%02u", m, s, cs);
}

static const char *speed_label(int idx) {
    static const char *const labels[6] = {"0.25x", "0.5x", "1x", "2x", "4x", "8x"};
    if (idx < 0) idx = 0;
    if (idx > 5) idx = 5;
    return labels[idx];
}

static const char *level_at(const ReplayUiState *st, uint32_t f) {
    int32_t lvl = -1;
    for (uint32_t i = 0; i < st->marker_count; ++i) {
        if (st->markers[i].kind == REPLAY_MARKER_LEVEL && st->markers[i].frame <= f)
            lvl = st->markers[i].value;
        else if (st->markers[i].frame > f)
            break;
    }
    return lvl >= 0 ? replay_level_name(lvl) : NULL;
}

static uint32_t frame_for_x(float x, uint32_t total) {
    if (total <= 1 || cur_layout.track_x1 <= cur_layout.track_x0)
        return 1;
    float frac = (x - cur_layout.track_x0) / (cur_layout.track_x1 - cur_layout.track_x0);
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    uint32_t f = 1 + (uint32_t)(frac * (float)(total - 1) + 0.5f);
    return f > total ? total : f;
}

void replay_ui_touch(void) {
    last_activity_ms = pacing_now_ms();
    InterlockedExchange(&ui_dirty, 1);
}

BOOL replay_ui_take_dirty(void) { return InterlockedExchange(&ui_dirty, 0) != 0; }

void replay_ui_lost(void) {
    if (saved_state) {
        saved_state->lpVtbl->Release(saved_state);
        saved_state = NULL;
    }
}

void replay_ui_draw(IDirect3DDevice9 *device, UINT width, UINT height) {
    if (!replay_playing() || !device || width < 160 || height < 140)
        return;
    ReplayUiState st;
    replay_ui_snapshot(&st);
    if (!st.total)
        return;

    double now = pacing_now_ms();
    if (last_activity_ms == 0.0)
        last_activity_ms = now;
    BOOL hover_bar = ptr_inside && cur_layout.valid && nrect_hit(cur_layout.bar, ptr_x, ptr_y);
    BOOL want = st.paused || st.seeking || dragging || hover_bar || (now - last_activity_ms < AUTO_HIDE_MS);

    float dt = (last_draw_ms < 0.0 || now < last_draw_ms) ? 0.016f : (float)((now - last_draw_ms) / 1000.0);
    if (dt > 0.1f) dt = 0.1f;
    last_draw_ms = now;
    if (st.paused || st.seeking)
        bar_alpha = 1.0f;
    else if (want)
        bar_alpha = fminf(1.0f, bar_alpha + dt / 0.12f);
    else
        bar_alpha = fmaxf(0.0f, bar_alpha - dt / 0.25f);
    if (bar_alpha <= 0.01f)
        return;

    float w = (float)width, h = (float)height;
    float margin_x = fminf(36.0f, fmaxf(12.0f, w * 0.025f));
    float margin_b = fminf(24.0f, fmaxf(10.0f, h * 0.025f));
    float bar_h = fminf(88.0f, fmaxf(62.0f, h * 0.115f));
    float bar_x0 = margin_x, bar_x1 = w - margin_x;
    float bar_y1 = h - margin_b, bar_y0 = bar_y1 - bar_h;
    float pad_x = 14.0f;
    float track_x0 = bar_x0 + pad_x, track_x1 = bar_x1 - pad_x;
    float track_w = fmaxf(40.0f, track_x1 - track_x0);
    float track_y = bar_y0 + bar_h * 0.28f;
    float row_y0 = bar_y0 + bar_h * 0.48f, row_y1 = bar_y1 - 8.0f;
    float row_cy = (row_y0 + row_y1) * 0.5f;

    BOOL show_pm = track_w >= 540.0f;
    float gap = track_w >= 460.0f ? 5.0f : 3.0f;
    float bw_sm = fminf(40.0f, fmaxf(26.0f, bar_h * 0.44f));
    float bw_skip = bw_sm + 4.0f;
    float bw_play = fminf(76.0f, fmaxf(48.0f, bar_h * 0.85f));
    float bw_stop = fminf(66.0f, fmaxf(42.0f, bar_h * 0.72f));
    float bw_spd = fminf(64.0f, fmaxf(40.0f, bar_h * 0.72f));
    float bw_pm = show_pm ? fminf(32.0f, fmaxf(22.0f, bar_h * 0.36f)) : 0.0f;

    float left_raw = bw_sm * 4 + bw_skip * 2 + bw_play + gap * 6;
    float right_raw = bw_stop + bw_spd + (show_pm ? (bw_pm * 2 + gap * 3) : gap);
    float scale = 1.0f;
    if (left_raw + right_raw + 8.0f > track_w) {
        float gaps_total = gap * (show_pm ? 9.0f : 7.0f) + 8.0f;
        float widths_raw = (left_raw + right_raw) - gap * (show_pm ? 9.0f : 7.0f);
        scale = (track_w - gaps_total) / fmaxf(1.0f, widths_raw);
        if (scale < 0.45f) scale = 0.45f;
        if (scale > 1.0f) scale = 1.0f;
        bw_sm *= scale; bw_skip *= scale; bw_play *= scale;
        bw_stop *= scale; bw_spd *= scale; bw_pm *= scale;
    }

    float text_scale = (bar_h >= 74.0f && scale > 0.85f) ? 2.0f : 1.0f;

    UiLayout L = {.valid = TRUE};
    L.bar = (NRect){bar_x0 / w, bar_y0 / h, bar_x1 / w, bar_y1 / h};
    L.track_x0 = track_x0 / w;
    L.track_x1 = track_x1 / w;
    L.track_hit = (NRect){(track_x0 - 6.0f) / w, (bar_y0 + 2.0f) / h, (track_x1 + 6.0f) / w, (row_y0 - 2.0f) / h};

    float cx = track_x0;
#define PLACE_L(field, bw) do { L.field = (NRect){cx / w, row_y0 / h, (cx + (bw)) / w, row_y1 / h}; cx += (bw) + gap; } while (0)
    PLACE_L(btn_prev_level, bw_sm);
    PLACE_L(btn_back, bw_skip);
    PLACE_L(btn_step_back, bw_sm);
    PLACE_L(btn_play, bw_play);
    PLACE_L(btn_step_fwd, bw_sm);
    PLACE_L(btn_fwd, bw_skip);
    PLACE_L(btn_next_level, bw_sm);
#undef PLACE_L
    float left_end = cx;

    float rx = track_x1;
#define PLACE_R(field, bw) do { rx -= (bw); L.field = (NRect){rx / w, row_y0 / h, (rx + (bw)) / w, row_y1 / h}; rx -= gap; } while (0)
    PLACE_R(btn_stop, bw_stop);
    if (show_pm) PLACE_R(btn_speed_up, bw_pm);
    PLACE_R(btn_speed, bw_spd);
    if (show_pm) PLACE_R(btn_speed_down, bw_pm);
#undef PLACE_R
    float right_start = rx;
    cur_layout = L;

    vert_count = 0;
    // Floating bar background + subtle border.
    push_rect(bar_x0, bar_y0, bar_x1, bar_y1, rgba_a(16, 19, 26, 228, bar_alpha));
    push_border(bar_x0, bar_y0, bar_x1, bar_y1, 1.0f, rgba_a(255, 255, 255, 36, bar_alpha));

    // Timeline track.
    float span = (float)(st.total > 1 ? st.total - 1 : 1);
    float track_h = 5.0f;
    push_rect(track_x0, track_y - track_h * 0.5f, track_x1, track_y + track_h * 0.5f,
              rgba_a(75, 84, 98, 220, bar_alpha));

    if (st.max_cached > 1) {
        float cfrac = (float)(st.max_cached - 1) / span;
        if (cfrac > 1.0f) cfrac = 1.0f;
        push_rect(track_x0, track_y - track_h * 0.5f, track_x0 + track_w * cfrac, track_y + track_h * 0.5f,
                  rgba_a(115, 201, 255, 65, bar_alpha));
    }

    uint32_t shown_frame = (dragging && drag_frame >= 1) ? drag_frame : st.frame;
    float pfrac = shown_frame > 1 ? (float)(shown_frame - 1) / span : 0.0f;
    if (pfrac > 1.0f) pfrac = 1.0f;
    float cur_x = track_x0 + track_w * pfrac;
    push_rect(track_x0, track_y - track_h * 0.5f, cur_x, track_y + track_h * 0.5f,
              rgba_a(115, 201, 255, 255, bar_alpha));

    // Markers (Level cyan, Load amber, Pause lavender, Desync red).
    for (uint32_t i = 0; i < st.marker_count; ++i) {
        uint32_t mf = st.markers[i].frame;
        if (mf < 1 || mf > st.total)
            continue;
        float mx = track_x0 + track_w * ((float)(mf - 1) / span);
        D3DCOLOR mc = rgba_a(125, 211, 252, 235, bar_alpha);
        float hh = 6.5f, tw = 2.0f;
        if (st.markers[i].kind == REPLAY_MARKER_LOAD) {
            mc = rgba_a(242, 184, 75, 210, bar_alpha);
            hh = 5.0f; tw = 1.5f;
        } else if (st.markers[i].kind == REPLAY_MARKER_PAUSE) {
            mc = rgba_a(183, 148, 244, 210, bar_alpha);
            hh = 4.5f; tw = 1.5f;
        } else if (st.markers[i].kind == REPLAY_MARKER_DESYNC) {
            mc = rgba_a(245, 101, 101, 255, bar_alpha);
            hh = 8.0f; tw = 2.5f;
        }
        push_rect(mx - tw * 0.5f, track_y - hh, mx + tw * 0.5f, track_y + hh, mc);
    }

    // Little room-split markers along the track (subtle ice ticks, green New Game, gold Run End).
    for (uint32_t i = 0; i < st.room_count; ++i) {
        const ReplayRoom *r = &st.rooms[i];
        if (r->start_frame < 1 || r->start_frame > st.total)
            continue;
        float rmx = track_x0 + track_w * ((float)(r->start_frame - 1) / span);
        if (r->kind == ROOM_KIND_NEW_GAME) {
            push_rect(rmx - 1.0f, track_y - 8.0f, rmx + 1.0f, track_y + 8.0f,
                      rgba_a(74, 222, 128, 255, bar_alpha));
        } else if (r->kind == ROOM_KIND_RUN_END) {
            push_rect(rmx - 1.25f, track_y - 8.5f, rmx + 1.25f, track_y + 8.5f,
                      rgba_a(250, 204, 21, 255, bar_alpha));
        } else if (r->kind == ROOM_KIND_SPLIT || r->kind == ROOM_KIND_CHAPTER_END) {
            push_rect(rmx - 0.75f, track_y - 4.5f, rmx + 0.75f, track_y + 4.5f,
                      rgba_a(186, 230, 253, 200, bar_alpha));
        }
    }

    // Seek target indicator.
    if (st.seeking && st.target >= 1 && st.target <= st.total) {
        float tx = track_x0 + track_w * ((float)(st.target - 1) / span);
        push_circle(tx, track_y, 6.0f, rgba_a(242, 184, 75, 220, bar_alpha));
    }

    // Playhead thumb.
    BOOL hover_track = ptr_inside && nrect_hit(L.track_hit, ptr_x, ptr_y);
    float thumb_r = (dragging || hover_track) ? 7.5f : 5.5f;
    push_circle(cur_x, track_y, thumb_r + 1.0f, rgba_a(115, 201, 255, 255, bar_alpha));
    push_circle(cur_x, track_y, thumb_r - 0.5f, rgba_a(235, 245, 255, 255, bar_alpha));

    // Hover / drag tooltip above the track.
    if (dragging || hover_track) {
        uint32_t tip_f = (dragging && drag_frame >= 1) ? drag_frame : frame_for_x(ptr_x, st.total);
        float tip_x = track_x0 + track_w * ((float)(tip_f - 1) / span);
        char tbuf[32], sbuf[32], tip[192];
        fmt_time(tip_f, tbuf, sizeof(tbuf));
        const ReplayRoom *active_room = NULL;
        for (uint32_t i = 0; i < st.room_count; ++i) {
            const ReplayRoom *r = &st.rooms[i];
            if ((r->kind == ROOM_KIND_SPLIT || r->kind == ROOM_KIND_CHAPTER_END) &&
                r->start_frame <= tip_f && (r->end_frame == 0 || tip_f <= r->end_frame))
                active_room = r;
        }
        if (active_room && active_room->name[0]) {
            if (active_room->end_frame > active_room->start_frame) {
                fmt_split_time(active_room->end_frame - active_room->start_frame, sbuf, sizeof(sbuf));
                snprintf(tip, sizeof(tip), "%s \xb7 %s (%s)", tbuf, active_room->name, sbuf);
            } else {
                snprintf(tip, sizeof(tip), "%s \xb7 %s", tbuf, active_room->name);
            }
        } else {
            const char *lvl = level_at(&st, tip_f);
            if (lvl)
                snprintf(tip, sizeof(tip), "%s \xb7 %s", tbuf, lvl);
            else
                snprintf(tip, sizeof(tip), "%s", tbuf);
        }
        uint32_t near_f = st.total / 80;
        if (near_f < 30) near_f = 30;
        for (uint32_t i = 0; i < st.marker_count; ++i) {
            if (st.markers[i].kind == REPLAY_MARKER_LEVEL)
                continue;
            uint32_t mf = st.markers[i].frame;
            uint32_t diff = mf > tip_f ? mf - tip_f : tip_f - mf;
            if (diff <= near_f) {
                size_t used = strlen(tip);
                const char *ev = st.markers[i].kind == REPLAY_MARKER_DESYNC ? "Desync"
                                 : st.markers[i].kind == REPLAY_MARKER_LOAD ? "Load"
                                                                            : "Paused";
                snprintf(tip + used, sizeof(tip) - used, " \xb7 %s", ev);
                break;
            }
        }
        float tw = text_width(tip, text_scale) + 14.0f;
        float th = 7.0f * text_scale + 10.0f;
        float tx0 = tip_x - tw * 0.5f;
        if (tx0 < bar_x0) tx0 = bar_x0;
        if (tx0 + tw > bar_x1) tx0 = bar_x1 - tw;
        float ty1 = bar_y0 - 6.0f, ty0 = ty1 - th;
        push_rect(tx0, ty0, tx0 + tw, ty1, rgba_a(14, 17, 24, 242, bar_alpha));
        push_border(tx0, ty0, tx0 + tw, ty1, 1.0f, rgba_a(115, 201, 255, 120, bar_alpha));
        push_text(tx0 + 7.0f, ty0 + 5.0f, text_scale, rgba_a(240, 245, 252, 255, bar_alpha), tip);
    }

    // Buttons.
#define DRAW_BTN(nr, lbl, accent) do {                                                              \
    float bx0 = (nr).x0 * w, by0 = (nr).y0 * h, bx1 = (nr).x1 * w, by1 = (nr).y1 * h;              \
    BOOL hov = ptr_inside && nrect_hit((nr), ptr_x, ptr_y);                                        \
    D3DCOLOR bg = (accent) ? (hov ? rgba_a(115, 201, 255, 240, bar_alpha)                          \
                                  : rgba_a(80, 165, 230, 215, bar_alpha))                          \
                           : (hov ? rgba_a(255, 255, 255, 44, bar_alpha)                           \
                                  : rgba_a(255, 255, 255, 20, bar_alpha));                         \
    D3DCOLOR fg = (accent) ? rgba_a(12, 16, 22, 255, bar_alpha)                                    \
                           : rgba_a(236, 241, 248, 255, bar_alpha);                                \
    push_rect(bx0, by0, bx1, by1, bg);                                                             \
    float bts = text_scale;                                                                        \
    if (text_width((lbl), bts) > (bx1 - bx0) - 4.0f) bts = 1.0f;                                   \
    float bw_t = text_width((lbl), bts);                                                           \
    push_text((bx0 + bx1 - bw_t) * 0.5f, (by0 + by1 - 7.0f * bts) * 0.5f, bts, fg, (lbl));         \
} while (0)

    DRAW_BTN(L.btn_prev_level, "|<", FALSE);
    DRAW_BTN(L.btn_back, "-5s", FALSE);
    DRAW_BTN(L.btn_step_back, "<|", FALSE);
    DRAW_BTN(L.btn_play, st.paused ? "Play" : "Pause", TRUE);
    DRAW_BTN(L.btn_step_fwd, "|>", FALSE);
    DRAW_BTN(L.btn_fwd, "+5s", FALSE);
    DRAW_BTN(L.btn_next_level, ">|", FALSE);

    if (show_pm) DRAW_BTN(L.btn_speed_down, "-", FALSE);
    DRAW_BTN(L.btn_speed, speed_label(st.speed_index), FALSE);
    if (show_pm) DRAW_BTN(L.btn_speed_up, "+", FALSE);
    DRAW_BTN(L.btn_stop, "Stop", FALSE);
#undef DRAW_BTN

    // Center readout.
    float avail_c = right_start - left_end - 12.0f;
    if (avail_c > 56.0f) {
        char center[160], cur_t[32], tot_t[32];
        fmt_time(shown_frame, cur_t, sizeof(cur_t));
        fmt_time(st.total, tot_t, sizeof(tot_t));
        if (st.seeking) {
            char dst_t[32];
            fmt_time(st.target, dst_t, sizeof(dst_t));
            snprintf(center, sizeof(center), "Seeking %s \xb7 %d%%", dst_t, st.seek_percent);
        } else {
            const char *lvl = level_at(&st, shown_frame);
            if (lvl && st.seeked)
                snprintf(center, sizeof(center), "%s / %s \xb7 %s \xb7 Unverified", cur_t, tot_t, lvl);
            else if (lvl)
                snprintf(center, sizeof(center), "%s / %s \xb7 %s", cur_t, tot_t, lvl);
            else if (st.seeked)
                snprintf(center, sizeof(center), "%s / %s \xb7 Unverified", cur_t, tot_t);
            else
                snprintf(center, sizeof(center), "%s / %s", cur_t, tot_t);
        }
        float cts = text_scale;
        if (text_width(center, cts) > avail_c) {
            cts = 1.0f;
            if (text_width(center, cts) > avail_c) {
                if (st.seeking)
                    snprintf(center, sizeof(center), "Seeking %d%%", st.seek_percent);
                else
                    snprintf(center, sizeof(center), "%s / %s", cur_t, tot_t);
            }
        }
        float cw = text_width(center, cts);
        if (cw <= avail_c) {
            push_text((left_end + right_start - cw) * 0.5f, row_cy - 3.5f * cts, cts,
                      rgba_a(232, 238, 246, 255, bar_alpha), center);
        }
    }

    if (!vert_count)
        return;

    if (!saved_state) {
        if (FAILED(device->lpVtbl->CreateStateBlock(device, D3DSBT_ALL, &saved_state)))
            return;
    }
    saved_state->lpVtbl->Capture(saved_state);

    D3DVIEWPORT9 vp = {0, 0, width, height, 0.0f, 1.0f};
    device->lpVtbl->SetViewport(device, &vp);
    device->lpVtbl->SetVertexShader(device, NULL);
    device->lpVtbl->SetPixelShader(device, NULL);
    device->lpVtbl->SetTexture(device, 0, NULL);
    device->lpVtbl->SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE);
    device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, FALSE);
    device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
    device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE);
    device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->lpVtbl->SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->lpVtbl->SetRenderState(device, D3DRS_SCISSORTESTENABLE, FALSE);
    device->lpVtbl->SetRenderState(device, D3DRS_FOGENABLE, FALSE);
    device->lpVtbl->SetRenderState(device, D3DRS_STENCILENABLE, FALSE);
    device->lpVtbl->SetRenderState(device, D3DRS_SRGBWRITEENABLE, FALSE);
    device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);

    if (SUCCEEDED(device->lpVtbl->BeginScene(device))) {
        device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLELIST, vert_count / 3, verts, sizeof(UiVert));
        device->lpVtbl->EndScene(device);
    }

    saved_state->lpVtbl->Apply(saved_state);
}

// --- Window input subclass (mouse drag + unified keyboard shortcuts) -----------------------------

static BOOL handle_key(WPARAM vk, BOOL repeat) {
    switch (vk) {
    case VK_SPACE:
    case 'K':
        if (!repeat) replay_toggle_pause();
        return TRUE;
    case VK_LEFT:
        replay_request_relative(-STEP_SKIP_FRAMES);
        return TRUE;
    case VK_RIGHT:
        replay_request_relative(STEP_SKIP_FRAMES);
        return TRUE;
    case 'J':
        replay_request_relative(-BIG_SKIP_FRAMES);
        return TRUE;
    case 'L':
        replay_request_relative(BIG_SKIP_FRAMES);
        return TRUE;
    case VK_OEM_COMMA:
        replay_step_frame(-1);
        return TRUE;
    case VK_OEM_PERIOD:
        replay_step_frame(1);
        return TRUE;
    case VK_OEM_MINUS:
    case VK_OEM_4: // '['
        if (!repeat) replay_adjust_speed(-1);
        return TRUE;
    case VK_OEM_PLUS:
    case VK_OEM_6: // ']'
        if (!repeat) replay_adjust_speed(1);
        return TRUE;
    case '0':
        if (!repeat) replay_reset_speed();
        return TRUE;
    case 'P':
    case VK_PRIOR:
        if (!repeat) replay_jump_level(-1);
        return TRUE;
    case 'N':
    case VK_NEXT:
        if (!repeat) replay_jump_level(1);
        return TRUE;
    case VK_HOME:
        if (!repeat) replay_request_seek(1);
        return TRUE;
    case 'Q':
    case VK_ESCAPE:
        if (!repeat) replay_stop_now();
        return TRUE;
    default:
        return FALSE;
    }
}

static LRESULT CALLBACK replay_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (replay_playing()) {
        RECT client;
        if (msg == WM_MOUSEMOVE && GetClientRect(hwnd, &client) && client.right > 0 && client.bottom > 0) {
            float nx = (float)GET_X_LPARAM(lParam) / (float)client.right;
            float ny = (float)GET_Y_LPARAM(lParam) / (float)client.bottom;
            BOOL moved = !ptr_inside || fabsf(nx - ptr_x) > 0.0015f || fabsf(ny - ptr_y) > 0.0015f;
            ptr_x = nx;
            ptr_y = ny;
            ptr_inside = (nx >= 0.0f && nx <= 1.0f && ny >= 0.0f && ny <= 1.0f);
            if (dragging && cur_layout.valid) {
                ReplayUiState st;
                replay_ui_snapshot(&st);
                drag_frame = frame_for_x(nx, st.total);
                double now = pacing_now_ms();
                if (now - last_drag_seek_ms >= DRAG_SEEK_MS) {
                    last_drag_seek_ms = now;
                    replay_request_seek(drag_frame);
                }
                replay_ui_touch();
                return 0;
            }
            if (moved)
                replay_ui_touch();
        } else if (msg == WM_LBUTTONDOWN && GetClientRect(hwnd, &client) && client.right > 0 && client.bottom > 0) {
            float nx = (float)GET_X_LPARAM(lParam) / (float)client.right;
            float ny = (float)GET_Y_LPARAM(lParam) / (float)client.bottom;
            ptr_x = nx;
            ptr_y = ny;
            ptr_inside = TRUE;
            if (cur_layout.valid && nrect_hit(cur_layout.bar, nx, ny)) {
                replay_ui_touch();
                if (nrect_hit(cur_layout.track_hit, nx, ny)) {
                    ReplayUiState st;
                    replay_ui_snapshot(&st);
                    dragging = TRUE;
                    drag_frame = frame_for_x(nx, st.total);
                    last_drag_seek_ms = pacing_now_ms();
                    SetCapture(hwnd);
                    replay_request_seek(drag_frame);
                } else if (nrect_hit(cur_layout.btn_stop, nx, ny)) {
                    replay_stop_now();
                } else if (nrect_hit(cur_layout.btn_play, nx, ny)) {
                    replay_toggle_pause();
                } else if (nrect_hit(cur_layout.btn_back, nx, ny)) {
                    replay_request_relative(-STEP_SKIP_FRAMES);
                } else if (nrect_hit(cur_layout.btn_fwd, nx, ny)) {
                    replay_request_relative(STEP_SKIP_FRAMES);
                } else if (nrect_hit(cur_layout.btn_step_back, nx, ny)) {
                    replay_step_frame(-1);
                } else if (nrect_hit(cur_layout.btn_step_fwd, nx, ny)) {
                    replay_step_frame(1);
                } else if (nrect_hit(cur_layout.btn_prev_level, nx, ny)) {
                    replay_jump_level(-1);
                } else if (nrect_hit(cur_layout.btn_next_level, nx, ny)) {
                    replay_jump_level(1);
                } else if (nrect_hit(cur_layout.btn_speed_down, nx, ny)) {
                    replay_adjust_speed(-1);
                } else if (nrect_hit(cur_layout.btn_speed_up, nx, ny)) {
                    replay_adjust_speed(1);
                } else if (nrect_hit(cur_layout.btn_speed, nx, ny)) {
                    replay_cycle_speed();
                }
                return 0;
            }
        } else if (msg == WM_LBUTTONUP && dragging) {
            dragging = FALSE;
            if (GetCapture() == hwnd)
                ReleaseCapture();
            if (GetClientRect(hwnd, &client) && client.right > 0 && client.bottom > 0) {
                float nx = (float)GET_X_LPARAM(lParam) / (float)client.right;
                ReplayUiState st;
                replay_ui_snapshot(&st);
                drag_frame = frame_for_x(nx, st.total);
            }
            if (drag_frame >= 1)
                replay_request_seek(drag_frame);
            drag_frame = 0;
            return 0;
        } else if (msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
            if (bar_alpha > 0.05f) {
                SetCursor(LoadCursorA(NULL, IDC_ARROW));
                return TRUE;
            }
        } else if (msg == WM_KEYDOWN) {
            BOOL repeat = (lParam & (1 << 30)) != 0;
            if (handle_key(wParam, repeat))
                return 0;
        }
    }
    return CallWindowProcW(orig_wndproc, hwnd, msg, wParam, lParam);
}

void replay_ui_attach(HWND hwnd) {
    if (!hwnd || !replay_playing() || hwnd == ui_hwnd)
        return;
    WNDPROC prev = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)replay_wndproc);
    if (prev && prev != replay_wndproc) {
        orig_wndproc = prev;
        ui_hwnd = hwnd;
        replay_ui_touch();
    }
}

void replay_ui_poll_pad(void) {
    if (!replay_playing())
        return;
    double now = pacing_now_ms();
    if (now < next_pad_poll_ms)
        return;
    next_pad_poll_ms = now + 16.0;
    XINPUT_STATE st;
    if (XInputGetState(0, &st) != ERROR_SUCCESS)
        return;
    WORD buttons = st.Gamepad.wButtons;
    WORD pressed = buttons & (WORD)~prev_xinput_buttons;
    prev_xinput_buttons = buttons;
    if (!pressed)
        return;
    if (pressed & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_START))
        replay_toggle_pause();
    else if (pressed & XINPUT_GAMEPAD_DPAD_LEFT)
        replay_request_relative(-STEP_SKIP_FRAMES);
    else if (pressed & XINPUT_GAMEPAD_DPAD_RIGHT)
        replay_request_relative(STEP_SKIP_FRAMES);
    else if (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER)
        replay_jump_level(-1);
    else if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER)
        replay_jump_level(1);
    else if (pressed & XINPUT_GAMEPAD_X)
        replay_step_frame(-1);
    else if (pressed & XINPUT_GAMEPAD_Y)
        replay_step_frame(1);
    else if (pressed & XINPUT_GAMEPAD_BACK)
        replay_cycle_speed();
    else if (pressed & XINPUT_GAMEPAD_B)
        replay_ui_touch();
}
