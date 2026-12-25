// SPDX-License-Identifier: GPL-2.0-or-later
// Translates menu, option, prompt, level, chapter, and character labels from the Japanese 1.0 text
// table into English at draw time without writing to any game memory, so one player can turn it on
// while the other keeps the stock Japanese text.
#include "mod.h"
#include "strings.h"

enum { STRING_TABLE = 0x3289a80, BUF_SIZE = 1024 };

// Non-ASCII characters are stored in the game's strings as 0x08 followed by a 16-bit codepoint.
// Any pure-ASCII string (numbers, debug menu, already-English labels, or text already translated
// by an outer hook) returns immediately without scanning the table.
static const char *translate(const char *src, char *buf, size_t size) {
    if (!src || !*src || !strchr(src, 8))
        return src;

    const char *const *table = (const char *const *)STRING_TABLE;

    // 1. Direct pointer match (covers almost every menu, prompt, label, and header).
    for (size_t i = 0; i < ENTRY_COUNT; ++i) {
        if (table[entries[i].id] == src)
            return entries[i].text;
    }

    // 2. Exact byte-string match (covers copies such as ExtraItems[].name and NuStrUpr buffers).
    for (size_t i = 0; i < ENTRY_COUNT; ++i) {
        const char *jp = table[entries[i].id];
        if (jp && !strcmp(jp, src))
            return entries[i].text;
    }

    // 3. Labels put together, such as "Auto-Save: On", "Chapter 1" and "9s - Restore previous display":
    // the longest label at each place. If anything Japanese is left over it's a hint or a story crawl
    // that only mentions a label, so it stays as it was.
    size_t out = 0;
    const char *p = src;
    while (*p) {
        size_t best_len = 1;
        const char *best_en = NULL;
        for (size_t i = 0; i < ENTRY_COUNT; ++i) {
            const char *jp = table[entries[i].id];
            size_t len = jp ? strlen(jp) : 0;
            if (len > best_len && !strncmp(p, jp, len)) {
                best_len = len;
                best_en = entries[i].text;
            }
        }
        size_t en_len = best_en ? strlen(best_en) : 1;
        if ((*p == 8 && !best_en) || out + en_len >= size)
            return src;
        memcpy(buf + out, best_en ? best_en : p, en_len);
        out += en_len;
        p += best_len;
    }
    buf[out] = 0;
    return buf;
}

// The three functions below call each other. The outermost decides for the whole text, so a piece of a
// wrapped Japanese hint is never taken for a label. Always back to 0 before the draw returns.
typedef struct {
    int inside;
} Depth;

MOD_KEEP(Depth, depth);

MOD_ORIGINAL(void, orig_draw_text,
             (const char *text, float x, float y, float z, float sx, float sy, float sz,
              int align, int r, int g, int b, int a));
static void hook_draw_text(const char *text, float x, float y, float z, float sx, float sy, float sz,
                           int align, int r, int g, int b, int a) {
    char buf[BUF_SIZE];
    const char *shown = depth->inside ? text : translate(text, buf, sizeof(buf));
    ++depth->inside;
    orig_draw_text(shown, x, y, z, sx, sy, sz, align, r, g, b, a);
    --depth->inside;
}

MOD_ORIGINAL(void, orig_draw_text_wrapped,
             (const char *text, float x, float y, float z, float sx, float sy, float sz,
              int align, int r, int g, int b, float max_w, int max_lines, void *unk, int unk2, int a));
static void hook_draw_text_wrapped(const char *text, float x, float y, float z, float sx, float sy, float sz,
                                   int align, int r, int g, int b, float max_w, int max_lines, void *unk,
                                   int unk2, int a) {
    char buf[BUF_SIZE];
    const char *shown = depth->inside ? text : translate(text, buf, sizeof(buf));
    ++depth->inside;
    orig_draw_text_wrapped(shown, x, y, z, sx, sy, sz, align, r, g, b, max_w, max_lines, unk, unk2, a);
    --depth->inside;
}

MOD_ORIGINAL(void, orig_decode_glyphs, (const char *src, uint16_t *dst));
static void hook_decode_glyphs(const char *src, uint16_t *dst) {
    char buf[BUF_SIZE];
    orig_decode_glyphs(depth->inside ? src : translate(src, buf, sizeof(buf)), dst);
}

static const ModChange changes[] = {
    MOD_WRAP(0x4f29d0, hook_draw_text, &orig_draw_text, 0xb8, 0x34, 0x50, 0x00, 0x00),
    MOD_WRAP(0x4f2f00, hook_draw_text_wrapped, &orig_draw_text_wrapped, 0xb8, 0x20, 0x50, 0x00, 0x00),
    MOD_WRAP(0x4f2950, hook_decode_glyphs, &orig_decode_glyphs, 0x56, 0x8b, 0x74, 0x24, 0x08),
};

const Mod mod = {.made_for = MOD_INTERFACE, MOD_CHANGES(changes), MOD_MEMORY(depth)};
