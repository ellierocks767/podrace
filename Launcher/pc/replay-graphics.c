// SPDX-License-Identifier: GPL-2.0-or-later
#include "replay-graphics.h"
#include "code.h"
#include "link.h"
#include "pacing.h"
#include "present.h"
#include "replay-cache.h"
#include "replay-pack.h"
#include "replay.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE = 4096, PROXIES = 8192, WORKSPACE = 0x1d000 };
enum { TEXTURE, VERTICES, INDICES, KINDS };
enum {
    MOVES = 1024,  // More than the pieces that any buffer gets filled in.
    UNDOABLE = 60, // More steps than can be gone back to without a moment.
};

typedef struct Proxy {
    void **methods;
    unsigned refs, asset;
    BYTE kind, pool, levels;
    BYTE picture; // The game's copy of the screen, which it goes on showing.
    union {
        struct {
            WORD width, height;
        };
        unsigned bytes;
    };
    DWORD usage, format, vertex;
} Proxy;
_Static_assert(sizeof(Proxy) == 32, "Proxies keep their addresses");

// All of this is part of the game's state, except the methods and the collision workspaces' padding.
typedef struct {
    unsigned next_asset, top, exposures;
    DWORD used[PROXIES / 32];
    BYTE pad[PAGE - 12 - PROXIES / 8];
    Proxy proxies[PROXIES];
    BYTE workspace[WORKSPACE];
} Region;
typedef struct {
    Region saved;
    void *methods[KINDS][32];
    Proxy renderer[8];
} Fixed;

static Fixed *fixed;
#define R (&fixed->saved)

// The real objects, which stay in this process.
typedef struct {
    IUnknown *object; // Made or written by the game here. Those from kept contents are in `shared`.
    unsigned stamp, moved, from; // from: one past its place in `shared`.
    unsigned until; // If nothing holds it: the step from which nothing can come back that does.
    BYTE own, kept, video, picture;
} Asset;
static Asset *assets;
static unsigned asset_room;
static IDirect3DDevice9Vtbl real;
static IDirect3DDevice9 *device;
static GraphicsFind source;
static unsigned missing, stamp;
static BOOL resetting;
static unsigned started_with; // The assets before the first moment.
static unsigned own_number;   // The last one that only means something to this game, or 0 before there are any.
static unsigned parked[256], parked_count;
typedef struct {
    void **at;
    unsigned proxy;
} Held;
static Held held[128]; // Which of the game's globals have what is in video memory.
static unsigned held_count;

// Objects made from what was kept, once for all that hold the same.
typedef struct {
    uint64_t key;
    IUnknown *object;
    unsigned bytes, stamp;
} Shared;
static Shared *shared;
static unsigned shared_count, shared_room;
static uint64_t shared_bytes;
enum { SHARED_LIMIT = 384 << 20, AHEAD_LIMIT = 320 << 20 };

static BOOL from_game(const void *caller) { return (DWORD)caller >= 0x401000 && (DWORD)caller < 0x74f000; }
// D3DX's effects also hold what was last set on them, in memory of their own that isn't part of any state.
// The game keeps its own hold on what it draws with, so theirs isn't needed.
static BOOL counted(const void *caller) {
    return from_game(caller) && ((DWORD)caller < 0x560000 || (DWORD)caller >= 0x5b0000);
}

// The renderer also makes a few buffers as it first draws with them, and keeps those in globals that no
// moment includes. They last as long as this process, each with a stand-in at a place for that global.
static const DWORD renderer_slots[] = {0x2c006a4, 0x2f519f4, 0x2fcdd8c, 0x300a4d4, 0x303aaf0, 0x303ab88, 0x3286120};
static IUnknown *renderer_objects[ARRAYSIZE(renderer_slots)];

static Proxy *proxy_of(const void *object) {
    DWORD at = (DWORD)object - (DWORD)(fixed ? R->proxies : 0), end = sizeof(R->proxies);
    if (fixed && (at < end || (DWORD)object - (DWORD)fixed->renderer < sizeof(fixed->renderer)))
        return (Proxy *)object;
    return NULL;
}

static IUnknown **renderer_object(const Proxy *p) {
    return p >= fixed->renderer ? &renderer_objects[p - fixed->renderer] : NULL;
}

static Asset *asset(unsigned id) {
    if (id >= asset_room) {
        unsigned room = asset_room ? asset_room : 4096;
        while (room <= id)
            room *= 2;
        Asset *grown = realloc(assets, room * sizeof(*assets));
        if (!grown)
            abort();
        memset(grown + asset_room, 0, (room - asset_room) * sizeof(*assets));
        assets = grown;
        asset_room = room;
    }
    return &assets[id];
}

// What a moment holds goes by these numbers, so up to the first one this game gives the same as the game that
// prepares. After that it draws other steps and makes other things, so its own are odd, and never used twice.
static unsigned next_number(void) {
    if (own_number)
        return own_number += 2;
    R->next_asset += 2;
    return R->next_asset - 2;
}

static void drop_object(Asset *a) {
    if (a->object)
        a->object->lpVtbl->Release(a->object);
    a->object = NULL;
    a->own = a->video = a->picture = FALSE;
}

static IUnknown *blank(const Proxy *p) {
    IUnknown *object = NULL;
    void **out = (void **)&object;
    if (p->kind == TEXTURE)
        real.CreateTexture(device, p->width, p->height, p->levels, p->usage, p->format, p->pool, (void *)out, NULL);
    else if (p->kind == VERTICES)
        real.CreateVertexBuffer(device, p->bytes, p->usage, p->vertex, p->pool, (void *)out, NULL);
    else
        real.CreateIndexBuffer(device, p->bytes, p->usage, p->format, p->pool, (void *)out, NULL);
    if (!object)
        fprintf(stderr, "Podrace PC: replay graphics: %p can't be made (asset %u kind %u, %u, usage %#lx format %#lx pool %u refs %u)\n",
                p, p->asset, p->kind, p->bytes, p->usage, p->format, p->pool, p->refs);
    return object;
}

// Whether its contents outlast the frame, and can be read back.
static BOOL lasting(const Proxy *p) {
    return p->picture ||
           (p->pool != D3DPOOL_DEFAULT && !(p->usage & (D3DUSAGE_DYNAMIC | D3DUSAGE_RENDERTARGET)));
}

static unsigned pixel_bits(DWORD format) {
    switch (format) {
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: case D3DFMT_G16R16:
    case D3DFMT_Q8W8V8U8: case D3DFMT_V16U16: case D3DFMT_R32F: case D3DFMT_G16R16F: case D3DFMT_A2B10G10R10:
    case D3DFMT_A2R10G10B10: case D3DFMT_X8L8V8U8:
        return 32;
    case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_X4R4G4B4:
    case D3DFMT_A8L8: case D3DFMT_L16: case D3DFMT_V8U8: case D3DFMT_L6V5U5: case D3DFMT_R16F:
        return 16;
    case D3DFMT_R8G8B8:
        return 24;
    case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_A4L4:
        return 8;
    case D3DFMT_A16B16G16R16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F:
        return 64;
    default:
        return 0;
    }
}

static BOOL level_size(DWORD format, UINT width, UINT height, unsigned *row, unsigned *rows) {
    unsigned bits = pixel_bits(format);
    unsigned block = format == D3DFMT_DXT1 ? 8
                     : format == D3DFMT_DXT2 || format == D3DFMT_DXT3 || format == D3DFMT_DXT4 || format == D3DFMT_DXT5
                         ? 16
                         : 0;
    *row = block ? (width + 3) / 4 * block : (width * bits + 7) / 8;
    *rows = block ? (height + 3) / 4 : height;
    return bits || block;
}

// Only a surface in system memory can be read and written, so a picture goes through one.
static BOOL through_memory(IDirect3DTexture9 *picture, IDirect3DTexture9 *memory, BOOL write) {
    IDirect3DSurface9 *shown = NULL, *copy = NULL;
    BOOL good = SUCCEEDED(picture->lpVtbl->GetSurfaceLevel(picture, 0, &shown)) &&
                SUCCEEDED(memory->lpVtbl->GetSurfaceLevel(memory, 0, &copy)) &&
                SUCCEEDED(write ? device->lpVtbl->UpdateSurface(device, copy, NULL, shown, NULL)
                                : device->lpVtbl->GetRenderTargetData(device, shown, copy));
    if (shown)
        shown->lpVtbl->Release(shown);
    if (copy)
        copy->lpVtbl->Release(copy);
    return good;
}

// Between an object and one block of its contents without gaps. Reading makes the block, which lasts until
// the next call.
static BOOL copy_contents(const Proxy *p, IUnknown *object, GraphicsContent *c, BOOL write) {
    static BYTE *block;
    static unsigned room;
    unsigned size = 0, levels = 0, row, rows;
    if (p->picture) {
        Proxy plain = *p;
        plain.usage = plain.picture = 0;
        plain.pool = D3DPOOL_SYSTEMMEM;
        IUnknown *memory = blank(&plain);
        BOOL good = memory && (write || through_memory((void *)object, (void *)memory, FALSE)) &&
                    copy_contents(&plain, memory, c, write) &&
                    (!write || through_memory((void *)object, (void *)memory, TRUE));
        if (memory)
            memory->lpVtbl->Release(memory);
        return good;
    }
    IDirect3DTexture9 *texture = (void *)object;
    IDirect3DVertexBuffer9 *buffer = (void *)object; // An index buffer's methods are the same.
    if (p->kind == TEXTURE) {
        levels = texture->lpVtbl->GetLevelCount(texture);
        for (unsigned i = 0; i < levels; ++i) {
            if (!level_size(p->format, max(p->width >> i, 1), max(p->height >> i, 1), &row, &rows))
                return FALSE;
            size += row * rows;
        }
    } else {
        size = p->bytes;
    }
    if (write && c->size != size)
        return FALSE;
    if (!write && size > room) {
        free(block);
        if (!(block = malloc(room = size + size / 4)))
            return room = 0;
    }
    BYTE *at = write ? (BYTE *)c->data : block;
    if (p->kind == TEXTURE) {
        for (unsigned i = 0; i < levels; ++i) {
            D3DLOCKED_RECT rect;
            level_size(p->format, max(p->width >> i, 1), max(p->height >> i, 1), &row, &rows);
            if (FAILED(texture->lpVtbl->LockRect(texture, i, &rect, NULL, write ? 0 : D3DLOCK_READONLY)))
                return FALSE;
            for (unsigned y = 0; y < rows; ++y, at += row)
                memcpy(write ? (BYTE *)rect.pBits + y * rect.Pitch : at,
                       write ? at : (BYTE *)rect.pBits + y * rect.Pitch, row);
            texture->lpVtbl->UnlockRect(texture, i);
        }
    } else {
        void *data;
        if (FAILED(buffer->lpVtbl->Lock(buffer, 0, 0, &data, write ? 0 : D3DLOCK_READONLY)))
            return FALSE;
        memcpy(write ? data : at, write ? at : data, size);
        buffer->lpVtbl->Unlock(buffer);
    }
    if (!write) {
        *c = (GraphicsContent){block, size, 0,
                               {p->kind | p->pool << 8 | p->levels << 16, p->bytes, p->usage, p->format, p->vertex}};
        PackHash hash = pack_hash(block, size), more = pack_hash(c->about, sizeof(c->about));
        c->key = pack_mix(hash.low ^ pack_mix(more.low)) | 1;
    }
    return TRUE;
}

static unsigned shared_place(uint64_t key) {
    unsigned i = (unsigned)key & (shared_room - 1);
    while (shared[i].key && shared[i].key != key)
        i = (i + 1) & (shared_room - 1);
    return i;
}

// The object with these contents, made if there is none.
static Shared *share(unsigned id, const GraphicsContent *about, const Proxy *p) {
    if (shared_count * 2 >= shared_room) {
        Shared *old = shared;
        unsigned count = shared_room;
        Shared *grown = calloc(count ? count * 2 : 8192, sizeof(*grown));
        if (!grown)
            return NULL;
        shared = grown;
        shared_room = count ? count * 2 : 8192;
        for (unsigned i = 0; i < count; ++i)
            if (old[i].key)
                shared[shared_place(old[i].key)] = old[i];
        free(old);
        for (unsigned i = 0; i < asset_room; ++i)
            assets[i].from = 0;
    }
    Shared *s = &shared[shared_place(about->key)];
    if (!s->object) {
        GraphicsContent c = {0};
        IUnknown *object;
        if (!source(id, &c, TRUE) || !(object = blank(p)))
            return NULL;
        if (!copy_contents(p, object, &c, TRUE)) {
            object->lpVtbl->Release(object);
            return NULL;
        }
        shared_count += !s->key;
        *s = (Shared){.key = c.key, .object = object, .bytes = c.size};
        shared_bytes += c.size;
    }
    return s;
}

static IUnknown *from_kept(const Proxy *p, Asset *a) {
    Shared *s = a->from && shared[a->from - 1].object ? &shared[a->from - 1] : NULL;
    GraphicsContent c = {0};
    if (!s && (!source || !source(p->asset, &c, FALSE) || !(s = share(p->asset, &c, p))))
        return NULL;
    s->stamp = stamp;
    a->from = s - shared + 1;
    return s->object;
}

// Over the limit, what was shown longest ago goes. It comes back from what is kept.
static void trim(void) {
    while (shared_bytes > SHARED_LIMIT) {
        const Shared *oldest = NULL;
        for (unsigned i = 0; i < shared_room; ++i)
            if (shared[i].object && shared[i].stamp + 1 < stamp && (!oldest || shared[i].stamp < oldest->stamp))
                oldest = &shared[i];
        if (!oldest)
            break;
        // All from the same visit, as finding each one takes a while.
        unsigned gone = oldest->stamp;
        for (unsigned i = 0; i < shared_room && shared_bytes > SHARED_LIMIT; ++i)
            if (shared[i].object && shared[i].stamp == gone) {
                shared[i].object->lpVtbl->Release(shared[i].object);
                shared[i].object = NULL;
                shared_bytes -= shared[i].bytes;
            }
    }
}

// A picture is in video memory, so it's only there while the game holds it.
static IUnknown *picture_from_kept(const Proxy *p, Asset *a) {
    GraphicsContent c = {0};
    IUnknown *object = source && source(p->asset, &c, TRUE) ? blank(p) : NULL;
    if (object && !copy_contents(p, object, &c, TRUE)) {
        object->lpVtbl->Release(object);
        return NULL;
    }
    if (object)
        *a = (Asset){.object = object, .own = TRUE, .kept = TRUE, .video = TRUE, .picture = TRUE, .stamp = stamp};
    return object;
}

static IUnknown *real_of(Proxy *p) {
    if (renderer_object(p))
        return *renderer_object(p);
    Asset *a = asset(p->asset);
    if (a->object)
        return a->object;
    IUnknown *object = !lasting(p) ? NULL : p->picture ? picture_from_kept(p, a) : from_kept(p, a);
    if (object)
        return object;
    for (unsigned next = a->moved, i = 0; next && i < MOVES; next = assets[next].moved, ++i)
        if (asset(next)->object)
            return assets[next].object;
    if (lasting(p) && !missing++)
        fprintf(stderr, "Podrace PC: replay graphics %u aren't kept\n", p->asset);
    a = asset(p->asset);
    a->own = TRUE;
    a->video = p->pool == D3DPOOL_DEFAULT;
    a->picture = p->picture;
    return a->object = blank(p);
}

static IUnknown *unwrap(void *object) {
    Proxy *p = proxy_of(object);
    return !p ? object : p->refs ? real_of(p) : NULL;
}

static void free_proxy(unsigned at) {
    // D3DX's effects may still let go of it later.
    R->proxies[at] = (Proxy){.methods = fixed->methods[TEXTURE]};
    R->used[at / 32] &= ~(1u << at % 32);
}

static void note_held(void) {
    held_count = 0;
    // The renderer's, up to the end of the game's list of textures.
    for (void **at = (void **)0x2c00000; at < (void **)0x3312000 && held_count < ARRAYSIZE(held); ++at) {
        unsigned within = (DWORD)*at - (DWORD)R->proxies, i = within / sizeof(Proxy);
        if (within < sizeof(R->proxies) && within % sizeof(Proxy) == 0 && R->proxies[i].refs &&
            R->proxies[i].pool == D3DPOOL_DEFAULT)
            held[held_count++] = (Held){at, i};
    }
}

// The stand-in that the same thing had before the reset. The game makes them in another order than it let go of them.
static Proxy *parked_for(void **out, const Proxy *like) {
    for (unsigned i = 0; i < held_count; ++i) {
        Proxy *p = &R->proxies[held[i].proxy];
        if (held[i].at == out && !p->refs && p->kind == like->kind)
            return p;
    }
    for (unsigned i = 0, k; i < parked_count; ++i) {
        Proxy *p = &R->proxies[parked[i]];
        for (k = 0; k < held_count && held[k].proxy != parked[i]; ++k)
            ;
        if (k == held_count && !p->refs && p->kind == like->kind && p->usage == like->usage &&
            p->format == like->format && p->bytes == like->bytes)
            return p;
    }
    return NULL;
}

static HRESULT adopt(HRESULT result, void **out, Proxy like, const void *caller) {
    if (FAILED(result) || !fixed || !from_game(caller))
        return result;
    for (unsigned i = 0; like.kind != TEXTURE && i < ARRAYSIZE(renderer_slots); ++i)
        if ((DWORD)out == renderer_slots[i]) {
            like.methods = fixed->methods[like.kind];
            like.refs = 1;
            fixed->renderer[i] = like;
            renderer_objects[i] = *out;
            *out = &fixed->renderer[i];
            present_forget_state();
            return result;
        }
    Proxy *p = resetting && like.pool == D3DPOOL_DEFAULT ? parked_for(out, &like) : NULL;
    if (p) {
        like.methods = p->methods;
        like.asset = p->asset;
        like.refs = 1;
        like.picture = p->picture;
        *p = like;
        drop_object(asset(p->asset));
        *asset(p->asset) = (Asset){.object = *out, .own = TRUE, .video = like.pool == D3DPOOL_DEFAULT,
                                   .picture = like.picture, .stamp = stamp};
        GraphicsContent c = {0};
        if (like.picture && source && source(p->asset, &c, TRUE))
            asset(p->asset)->kept = copy_contents(p, *out, &c, TRUE);
        *out = p;
        present_forget_state();
        return result;
    }
    unsigned at = 0;
    while (at < PROXIES / 32 && R->used[at] == ~0u)
        ++at;
    if (at == PROXIES / 32) {
        fprintf(stderr, "Podrace PC: too many replay graphics\n");
        return result;
    }
    at = at * 32 + __builtin_ctz(~R->used[at]);
    R->used[at / 32] |= 1u << at % 32;
    R->top = max(R->top, at + 1);
    like.methods = fixed->methods[like.kind];
    like.refs = 1;
    like.asset = next_number();
    drop_object(asset(like.asset));
    *asset(like.asset) = (Asset){.object = *out, .own = TRUE, .video = like.pool == D3DPOOL_DEFAULT, .stamp = stamp};
    R->proxies[at] = like;
    *out = &R->proxies[at];
    present_forget_state();
    return result;
}

static HRESULT WINAPI create_texture(IDirect3DDevice9 *d, UINT width, UINT height, UINT levels, DWORD usage,
                                     D3DFORMAT format, D3DPOOL pool, IDirect3DTexture9 **out, HANDLE *shared) {
    HRESULT result = real.CreateTexture(d, width, height, levels, usage, format, pool, out, shared);
    return adopt(result, (void **)out,
                 (Proxy){.kind = TEXTURE, .pool = pool, .levels = levels, .width = width, .height = height,
                         .usage = usage, .format = format},
                 __builtin_return_address(0));
}

static HRESULT WINAPI create_vertices(IDirect3DDevice9 *d, UINT bytes, DWORD usage, DWORD fvf, D3DPOOL pool,
                                      IDirect3DVertexBuffer9 **out, HANDLE *shared) {
    HRESULT result = real.CreateVertexBuffer(d, bytes, usage, fvf, pool, out, shared);
    return adopt(result, (void **)out,
                 (Proxy){.kind = VERTICES, .pool = pool, .bytes = bytes, .usage = usage, .vertex = fvf},
                 __builtin_return_address(0));
}

static HRESULT WINAPI create_indices(IDirect3DDevice9 *d, UINT bytes, DWORD usage, D3DFORMAT format, D3DPOOL pool,
                                     IDirect3DIndexBuffer9 **out, HANDLE *shared) {
    HRESULT result = real.CreateIndexBuffer(d, bytes, usage, format, pool, out, shared);
    return adopt(result, (void **)out,
                 (Proxy){.kind = INDICES, .pool = pool, .bytes = bytes, .usage = usage, .format = format},
                 __builtin_return_address(0));
}

static HRESULT WINAPI set_texture_real(IDirect3DDevice9 *d, DWORD stage, IDirect3DBaseTexture9 *texture) {
    const Proxy *p = proxy_of(texture);
    return real.SetTexture(d, stage, p && p->kind != TEXTURE ? NULL : (void *)unwrap(texture));
}

static HRESULT WINAPI set_stream_real(IDirect3DDevice9 *d, UINT stream, IDirect3DVertexBuffer9 *buffer, UINT offset,
                                      UINT stride) {
    return real.SetStreamSource(d, stream, (void *)unwrap(buffer), offset, stride);
}

static HRESULT WINAPI set_indices_real(IDirect3DDevice9 *d, IDirect3DIndexBuffer9 *indices) {
    return real.SetIndices(d, (void *)unwrap(indices));
}

static HRESULT WINAPI update_texture(IDirect3DDevice9 *d, IDirect3DBaseTexture9 *from, IDirect3DBaseTexture9 *to) {
    return real.UpdateTexture(d, (void *)unwrap(from), (void *)unwrap(to));
}

// --- The stand-ins' own methods -------------------------------------------------------------------

static ULONG WINAPI add_ref(Proxy *p) {
    // Only what the game itself holds is part of its state.
    return counted(__builtin_return_address(0)) ? ++p->refs : p->refs;
}

static ULONG WINAPI let_go(Proxy *p) {
    if (!counted(__builtin_return_address(0)) || !p->refs)
        return p->refs;
    if (--p->refs)
        return p->refs;
    if (renderer_object(p)) {
        IUnknown *object = *renderer_object(p);
        *renderer_object(p) = NULL;
        return object ? object->lpVtbl->Release(object) : 0;
    }
    unsigned at = p - R->proxies;
    if (p->pool == D3DPOOL_DEFAULT || replay_unseen()) // That never goes back.
        drop_object(asset(p->asset));
    else
        asset(p->asset)->until = replay_current() + UNDOABLE;
    if (resetting && p->pool == D3DPOOL_DEFAULT && parked_count < ARRAYSIZE(parked))
        parked[parked_count++] = at;
    else
        free_proxy(at);
    return 0;
}

static HRESULT WINAPI query(Proxy *p, const GUID *id, void **out) {
    IUnknown *object = real_of(p);
    HRESULT result = object->lpVtbl->QueryInterface(object, id, out);
    if (SUCCEEDED(result) && *out == object) {
        object->lpVtbl->Release(object);
        *out = p;
        ++p->refs;
    }
    return result;
}

// From here on this is another asset, so that what an earlier state shows stays as it was.
static void renumber(Proxy *p, IUnknown *object) {
    unsigned old = p->asset, next = next_number();
    asset(next);
    assets[old].object = NULL;
    assets[old].own = assets[old].video = assets[old].picture = FALSE;
    assets[old].moved = next;
    drop_object(&assets[next]);
    assets[next] = (Asset){.object = object, .own = TRUE, .video = p->pool == D3DPOOL_DEFAULT,
                           .picture = p->picture, .stamp = stamp};
    p->asset = next;
}

// As a pause or a wipe begins, the game draws the screen into a texture and shows only that from then on.
static void (*copy_screen)(void);
static void picture(void) {
    int at = *(const int *)0x7995a0;
    Proxy *p = at ? proxy_of(*(void **)(0x32ee1c4 + (at - 1) * 0x30)) : NULL;
    if (p && !p->refs)
        p = NULL;
    if (p) {
        IUnknown *object = asset(p->asset)->object;
        p->picture = TRUE;
        renumber(p, object ? object : blank(p));
    }
    copy_screen();
    // A game that is on its way somewhere didn't draw the steps before this one, and what shines in it reflects the
    // last of them. The game that prepares did, so its picture is used.
    GraphicsContent c = {0};
    if (p && replay_preparing() && copy_contents(p, real_of(p), &c, FALSE))
        replay_cache_freeze(replay_current(), &c);
    else if (p && replay_skip_render() && replay_cache_frozen(replay_current(), &c))
        copy_contents(p, real_of(p), &c, TRUE);
    else if (p && replay_makes_picture() && copy_contents(p, real_of(p), &c, FALSE))
        replay_cache_made(replay_current(), &c);
}

// Behind a menu, as it wipes from there to the next room, or in between.
BOOL replay_graphics_frozen(void) {
    return *(const DWORD *)0x799598 || *(const DWORD *)0x7995a4 || *(const float *)0x799584 < 0;
}

// A step that draws a shiny character ends with a small copy of the screen, and the next shows that on it.
static unsigned mirrored;   // The step that the last one was made for.
static uint64_t mirror_key; // What a moment put there, until the game makes another.
static int copy_mirror(void *from, void *whole, void *to, void *all, int filter) {
    mirrored = replay_current() + 1;
    mirror_key = 0;
    return ((int (*)(void *, void *, void *, void *, int))0x527700)(from, whole, to, all, filter);
}

static BOOL copy_mirror_contents(GraphicsContent *c, BOOL write) {
    Proxy *p = proxy_of(*(void **)0x300a4ec), like = p && p->refs ? *p : (Proxy){0};
    like.picture = TRUE;
    return like.refs && copy_contents(&like, real_of(p), c, write);
}

unsigned replay_graphics_mirrored(void) { return mirrored; }
BOOL replay_graphics_mirror(GraphicsContent *c) { return copy_mirror_contents(c, FALSE); }

BOOL replay_graphics_put_mirror(unsigned step, GraphicsContent *c) {
    if ((!mirror_key || mirror_key != c->key) && !copy_mirror_contents(c, TRUE))
        return FALSE;
    mirrored = step;
    mirror_key = c->key;
    return TRUE;
}

BOOL replay_graphics_shiny(unsigned step) {
    enum { A_WHILE = 2 * REPLAY_CACHE_EVERY };
    return mirrored && mirrored + A_WHILE > step && mirrored < step + A_WHILE;
}

// In rooms with HDR, such as the podrace's, the game adapts to the light like an eye does: it shows each picture with
// an exposure between the last one's and what this one needs (4cd720). So each comes from all before it, and only the
// graphics card has it. The latest stay in a strip, for going back a few steps, and moments keep that.
enum { EXPOSURES = 128 }; // More than there are steps from one moment to the next.
static struct {
    IDirect3DTexture9 *texture;
    unsigned last, count; // Each has its number, counted from the start, and is at that in the strip.
} strip;
static unsigned exposed; // The one that the game has now.
typedef struct {
    unsigned last, count;
    float values[EXPOSURES];
} Exposures;

BOOL replay_graphics_adapts(void) { return *(const BYTE *)0x2c1b6ac; }

static BOOL copy_strip(GraphicsContent *c, BOOL write) {
    const Proxy like = {.kind = TEXTURE, .levels = 1, .picture = TRUE, .width = EXPOSURES, .height = 1,
                        .usage = D3DUSAGE_RENDERTARGET, .format = D3DFMT_R32F};
    if (!strip.texture)
        strip.texture = (void *)blank(&like);
    return strip.texture && (!c || copy_contents(&like, (IUnknown *)strip.texture, c, write));
}

static BOOL copy_exposure(unsigned number, BOOL to_game) {
    // The game has two, for the last one and the next.
    IDirect3DSurface9 *theirs = ((IDirect3DSurface9 **)0x2c1b684)[!*(const DWORD *)0x2c1b6b0], *ours;
    const RECT at = {number % EXPOSURES, 0, number % EXPOSURES + 1, 1};
    if (!theirs || !copy_strip(NULL, FALSE) || FAILED(strip.texture->lpVtbl->GetSurfaceLevel(strip.texture, 0, &ours)))
        return FALSE;
    HRESULT done = to_game ? device->lpVtbl->StretchRect(device, ours, &at, theirs, NULL, D3DTEXF_NONE)
                           : device->lpVtbl->StretchRect(device, theirs, NULL, ours, &at, D3DTEXF_NONE);
    ours->lpVtbl->Release(ours);
    return SUCCEEDED(done);
}

static void find_exposure(unsigned number) {
    GraphicsContent c;
    if (strip.last - number >= strip.count && replay_cache_exposures(replay_current(), &c) &&
        c.size == sizeof(Exposures)) {
        const Exposures *e = (const void *)c.data;
        if (copy_strip(&(GraphicsContent){.data = (const BYTE *)e->values, .size = sizeof(e->values)}, TRUE)) {
            strip.last = e->last;
            strip.count = e->count;
        }
    }
    if (strip.last - number >= strip.count || !copy_exposure(number, TRUE))
        return;
    *(BYTE *)0x2c1b6b8 = TRUE; // After a lost device the game would start with what this picture needs.
}

static void expose(int flag) {
    const BOOL drawn = replay_graphics_adapts() && !link_undrawn();
    if (drawn && exposed != R->exposures)
        find_exposure(R->exposures);
    R->exposures += replay_graphics_adapts();
    ((void (*)(int))0x4cd720)(flag);
    if (!drawn)
        return;
    exposed = R->exposures;
    if (strip.last - exposed < strip.count || !copy_exposure(exposed, FALSE))
        return;
    strip.count = exposed == strip.last + 1 ? min(strip.count + 1, EXPOSURES) : 1;
    strip.last = exposed;
}

static void forget_last_pictures(void) {
    if (strip.texture)
        strip.texture->lpVtbl->Release(strip.texture);
    memset(&strip, 0, sizeof(strip));
    exposed = 0;
    mirror_key = 0;
}

BOOL replay_graphics_exposures(GraphicsContent *c) {
    static Exposures e;
    if (exposed != R->exposures || e.last == exposed || !copy_strip(c, FALSE))
        return FALSE;
    e.last = strip.last;
    e.count = strip.count;
    memcpy(e.values, c->data, sizeof(e.values));
    *c = (GraphicsContent){.data = (const BYTE *)&e, .size = sizeof(e), .key = pack_hash(&e, sizeof(e)).low | 1};
    return TRUE;
}

static IUnknown *writable(Proxy *p, DWORD flags) {
    IUnknown *object = real_of(p);
    if (renderer_object(p) || flags & D3DLOCK_READONLY || !lasting(p))
        return object;
    if (assets[p->asset].object != object) { // Others show the same one.
        GraphicsContent c = {0};
        IUnknown *copy = blank(p);
        if (copy && source && source(p->asset, &c, TRUE))
            copy_contents(p, copy, &c, TRUE);
        object = copy;
        present_forget_state(); // The device may still have the other one.
    }
    renumber(p, object);
    return object;
}

// As the device is lost, D3DX's effects ask this of every texture that they were last given. After going somewhere,
// those can be gone, or other things. They let go of one only if it's in video memory.
static HRESULT WINAPI level_about(Proxy *p, UINT level, D3DSURFACE_DESC *out) {
    if (p->refs && p->kind == TEXTURE) {
        IDirect3DTexture9 *object = (void *)real_of(p);
        return object->lpVtbl->GetLevelDesc(object, level, out);
    }
    *out = (D3DSURFACE_DESC){.Type = D3DRTYPE_SURFACE, .Pool = D3DPOOL_MANAGED};
    return D3D_OK;
}

static HRESULT WINAPI lock_buffer(Proxy *p, UINT offset, UINT size, void **data, DWORD flags) {
    IDirect3DVertexBuffer9 *object = (void *)writable(p, flags); // An index buffer's methods are the same.
    return object->lpVtbl->Lock(object, offset, size, data, flags);
}

static HRESULT WINAPI lock_rect(Proxy *p, UINT level, D3DLOCKED_RECT *out, const RECT *rect, DWORD flags) {
    IDirect3DTexture9 *object = (void *)writable(p, flags);
    return object->lpVtbl->LockRect(object, level, out, rect, flags);
}

static IUnknown *__cdecl __attribute__((used)) forward_to(Proxy *p) { return real_of(p); }

// Passes method N on to the real object with the same arguments.
#define FORWARD(n)                                                                                             \
    static void __attribute__((naked)) forward_##n(void) {                                                     \
        __asm__("pushl 4(%esp)\n\tcall _forward_to\n\taddl $4, %esp\n\tmovl %eax, 4(%esp)\n\t"                 \
                "movl (%eax), %eax\n\tjmp *4*" #n "(%eax)");                                                   \
    }
FORWARD(3) FORWARD(4) FORWARD(5) FORWARD(6) FORWARD(7) FORWARD(8) FORWARD(9) FORWARD(10) FORWARD(11) FORWARD(12)
FORWARD(13) FORWARD(14) FORWARD(15) FORWARD(16) FORWARD(18) FORWARD(19) FORWARD(20) FORWARD(21)

static void fill_methods(void) {
    void *all[22] = {query,      add_ref,    let_go,     forward_3,  forward_4,  forward_5,  forward_6,  forward_7,
                     forward_8,  forward_9,  forward_10, forward_11, forward_12, forward_13, forward_14, forward_15,
                     forward_16, NULL,       forward_18, forward_19, forward_20, forward_21};
    for (unsigned kind = 0; kind < KINDS; ++kind) {
        memcpy(fixed->methods[kind], all, sizeof(all));
        fixed->methods[kind][kind == TEXTURE ? 19 : 11] = kind == TEXTURE ? (void *)lock_rect : (void *)lock_buffer;
        fixed->methods[kind][17] = level_about; // Buffers have none, but may be taken for a texture.
    }
}

// --- The collision workspaces ---------------------------------------------------------------------

// JP allocates four of these as they are first needed and never frees them, and rooms point into them. Here
// they are at the same place each time, so a state from before or after that fits.
static const struct {
    int line; // In terrain.c, which tells them apart.
    unsigned size, at;
} workspaces[] = {{0x65f, 0xc800, 0}, {0x661, 0xc800, 0xd000}, {0x663, 0x2000, 0x1a000}, {0x665, 0x600, 0x1c000}};
_Static_assert(WORKSPACE == 0x1d000, "They fit");

static void *workspace(unsigned size, const char *file, int line) {
    for (unsigned i = 0; i < ARRAYSIZE(workspaces); ++i)
        if (workspaces[i].line == line && workspaces[i].size == size)
            return memset(R->workspace + workspaces[i].at, 0, size);
    return ((void *(*)(unsigned, const char *, int))0x528920)(size, file, line);
}

BYTE *replay_graphics_workspace(unsigned i, unsigned *size) {
    // The last is made last, all of them at once.
    if (!fixed || i >= ARRAYSIZE(workspaces) || !*(DWORD *)0x79b780)
        return NULL;
    *size = workspaces[i].size;
    return R->workspace + workspaces[i].at;
}

// --- What the rest of playback uses ---------------------------------------------------------------

BOOL replay_graphics_install(void) {
    // Next to where the arena goes. Elsewhere it still works, but nothing kept there fits another game.
    const DWORD type = MEM_COMMIT | MEM_RESERVE;
    fixed = VirtualAlloc((void *)0x28000000, sizeof(*fixed), type, PAGE_READWRITE);
    if (!fixed)
        fixed = VirtualAlloc(NULL, sizeof(*fixed), type, PAGE_READWRITE);
    if (!fixed)
        return FALSE;
    R->next_asset = 2;
    fill_methods();
    for (unsigned i = 0; i < PROXIES; ++i)
        free_proxy(i);
    static const DWORD sites[] = {0x49895b, 0x498980, 0x4989a5, 0x4989ca};
    for (unsigned i = 0; i < ARRAYSIZE(sites); ++i)
        if (!redirect((BYTE *)sites[i], 0x528920, workspace))
            return FALSE;
    copy_screen = wrap(0x4559c0, (const BYTE[]){0x51, 0xa1, 0xa0, 0x9d, 0x78, 0x00}, 6, picture);
    return copy_screen != NULL && redirect((BYTE *)0x51f17c, 0x527700, copy_mirror) &&
           redirect((BYTE *)0x4cd942, 0x4cd720, expose) &&
           // Each time it draws water, the game asks to write in the room's buffer, but it only reads there.
           patch(0x51e4ea, (const BYTE[]){0x6a, 0x00, 0x8d, 0x44, 0x24, 0x0c},
                 (const BYTE[]){0x6a, D3DLOCK_READONLY, 0x8d, 0x44, 0x24, 0x0c}, 6);
}

static void hook(void **slot, void *with, void **original) {
    DWORD old;
    if (*slot == with || !VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old))
        return;
    *original = *slot;
    *slot = with;
    VirtualProtect(slot, sizeof(*slot), old, &old);
}

void replay_graphics_device(IDirect3DDevice9 *d) {
    if (!fixed)
        return;
    device = d;
    IDirect3DDevice9Vtbl *v = d->lpVtbl;
#define HOOK(name, with) hook((void **)&v->name, with, (void **)&real.name)
    HOOK(CreateTexture, create_texture);
    HOOK(CreateVertexBuffer, create_vertices);
    HOOK(CreateIndexBuffer, create_indices);
    HOOK(SetTexture, set_texture_real);
    HOOK(SetStreamSource, set_stream_real);
    HOOK(SetIndices, set_indices_real);
    HOOK(UpdateTexture, update_texture);
#undef HOOK
}

BYTE *replay_graphics_memory(unsigned *size, unsigned *objects) {
    *size = fixed ? sizeof(*R) : 0;
    *objects = fixed ? offsetof(Region, workspace) : 0;
    return (BYTE *)fixed;
}

// A device reset takes what is in video memory away from the game, which makes the same things again. They
// keep their stand-ins, so nothing that was saved before changes.
void replay_graphics_reset(BOOL done) {
    if (!fixed)
        return;
    resetting = !done;
    if (!done) {
        note_held();
        forget_last_pictures();
    }
    for (unsigned i = 0; done && i < parked_count; ++i)
        if (!R->proxies[parked[i]].refs)
            free_proxy(parked[i]);
    parked_count = 0;
}

void replay_graphics_source(GraphicsFind find) { source = find; }

void replay_graphics_started(BOOL prepares) {
    started_with = R->next_asset;
    if (!prepares && !own_number)
        own_number = 1;
}

// Another recording numbers its own. Only what the game made in video memory as it started is the same in each.
void replay_graphics_forget(void) {
    for (unsigned i = 0; i < asset_room; ++i)
        if (!assets[i].video || assets[i].picture || i >= started_with || i % 2) {
            drop_object(&assets[i]);
            assets[i] = (Asset){0};
        }
    forget_last_pictures();
}

// A room has a thousand objects or more, and letting go of them all at once takes longer than a picture should.
static BOOL drop_left(double end) {
    static unsigned next;
    for (unsigned i = 0; i < 8192 && asset_room; ++i) {
        next = next + 1 < asset_room ? next + 1 : 0;
        Asset *a = &assets[next];
        if (!a->object || !a->until || a->until > replay_current())
            continue;
        drop_object(a);
        if (pacing_now_ms() >= end)
            return TRUE;
    }
    return FALSE;
}

BOOL replay_graphics_ahead(unsigned count, double ms) {
    static unsigned from = UINT_MAX, below, above;
    double end = pacing_now_ms() + ms;
    if (!device || drop_left(end))
        return device != NULL;
    if (!count)
        return FALSE;
    // Assets are numbered as the replay goes on, so the closest numbers are the closest moments.
    if (from != stamp) {
        from = stamp;
        below = above = R->next_asset;
    }
    while (shared_bytes < AHEAD_LIMIT && (below > 1 || above < count)) {
        unsigned id = below > 1 && (above >= count || (below + above) % 2) ? --below : above++;
        GraphicsContent c = {0};
        if ((id < asset_room && assets[id].object) || !source(id, &c, FALSE) || c.about[2] & D3DUSAGE_RENDERTARGET ||
            (shared_room && shared[shared_place(c.key)].object))
            continue;
        const Proxy like = {.kind = c.about[0], .pool = c.about[0] >> 8, .levels = c.about[0] >> 16, .bytes = c.about[1],
                            .usage = c.about[2], .format = c.about[3], .vertex = c.about[4]};
        Shared *s = share(id, &c, &like);
        if (s)
            ((IDirect3DResource9 *)s->object)->lpVtbl->PreLoad((IDirect3DResource9 *)s->object);
        if (pacing_now_ms() >= end)
            return TRUE;
    }
    return FALSE;
}

void replay_graphics_restored(BOOL moment) {
    ++stamp;
    for (unsigned i = 0; i < R->top; ++i)
        if (R->proxies[i].refs) {
            Asset *a = asset(R->proxies[i].asset);
            a->stamp = stamp;
            a->until = 0;
        }
    for (unsigned i = 0; i < asset_room; ++i) {
        Asset *a = &assets[i];
        if (!a->object || a->stamp == stamp)
            continue;
        // What is in video memory can't stay past a reset, so only the game may hold any.
        if (a->video)
            drop_object(a);
        else if (moment || !a->until)
            a->until = 1; // No earlier step has it, or can be gone back to.
    }
    trim();
    present_forget_state();
}

BOOL replay_graphics_keep(GraphicsKeep keep) {
    for (unsigned i = 0; i < R->top; ++i) {
        Proxy *p = &R->proxies[i];
        if (!p->refs || !lasting(p))
            continue;
        Asset *a = asset(p->asset);
        if (a->kept || !a->own || !a->object)
            continue;
        GraphicsContent content = {0};
        if (!copy_contents(p, a->object, &content, FALSE)) {
            fprintf(stderr, "Podrace PC: can't keep replay graphics of kind %u, format %#lx\n", p->kind, p->format);
            a->kept = TRUE;
            continue;
        }
        if (!keep(p->asset, &content))
            return FALSE;
        a->kept = TRUE;
    }
    return TRUE;
}
