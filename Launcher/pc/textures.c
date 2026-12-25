// SPDX-License-Identifier: GPL-2.0-or-later
#include "textures.h"
#include "code.h"
#include <bcrypt.h>
#include <stdio.h>

static struct {
    const ModTexture *list;
    unsigned count;
    const char *mod;
} sets[64];
static unsigned set_count;

static BCRYPT_ALG_HANDLE sha256;
static void(__cdecl *from_memory)(const BYTE *data, unsigned size, void **texture);
static void(__cdecl *from_file)(const char *path, void **texture);

const char *texture_taken(const ModTexture *texture) {
    for (unsigned s = 0; s < set_count; ++s)
        for (unsigned i = 0; i < sets[s].count; ++i)
            if (!strcmp(sets[s].list[i].name, texture->name))
                return sets[s].mod;
    return NULL;
}

BOOL textures_add(const ModTexture *list, unsigned count, const char *mod) {
    if (set_count == ARRAYSIZE(sets))
        return FALSE;
    sets[set_count].list = list;
    sets[set_count].count = count;
    sets[set_count++].mod = mod;
    return TRUE;
}

// The bytes of a DDS file's image, all its smaller copies included, or 0 if it is no plain picture. In the
// game's own files filler can follow, so that isn't part of a texture's name. modkit.py does the same.
static unsigned image_size(const BYTE *dds, unsigned size) {
    const DWORD *header = (const DWORD *)dds;
    if (size < 128 || memcmp(dds, "DDS \x7c\0\0", 8) || header[28]) // A cube map or a volume.
        return 0;
    ULONGLONG total = 128;
    DWORD height = header[3], width = header[4], levels = header[7] ? header[7] : 1;
    if (!width || !height || width > 4096 || height > 4096 || levels > 13)
        return 0;
    for (unsigned i = 0; i < levels; ++i) {
        ULONGLONG w = max(width >> i, 1), h = max(height >> i, 1);
        if (header[20] & 4) // Compressed, in blocks of 4 by 4.
            total += (w + 3) / 4 * ((h + 3) / 4) * (header[21] == MAKEFOURCC('D', 'X', 'T', '1') ? 8 : 16);
        else
            total += w * h * header[22] / 8;
    }
    return total <= size ? (unsigned)total : 0;
}

static BOOL hash_of(const BYTE *data, unsigned size, BYTE out[32]) {
    BCRYPT_HASH_HANDLE hash;
    if (BCryptCreateHash(sha256, &hash, NULL, 0, NULL, 0, 0) < 0)
        return FALSE;
    BOOL done = BCryptHashData(hash, (BYTE *)data, size, 0) >= 0 && BCryptFinishHash(hash, out, 32, 0) >= 0;
    BCryptDestroyHash(hash);
    return done;
}

static const ModTexture *find(const BYTE *data, unsigned size, const char **mod) {
    BYTE hash[32];
    BOOL hashed = FALSE;
    unsigned image = image_size(data, size);
    if (!image)
        return NULL;
    unsigned height = ((const DWORD *)data)[3], width = ((const DWORD *)data)[4];
    for (unsigned s = 0; s < set_count; ++s) {
        for (unsigned i = 0; i < sets[s].count; ++i) {
            const ModTexture *t = &sets[s].list[i];
            if (t->width != width || t->height != height)
                continue;
            if (!hashed && !(hashed = hash_of(data, image, hash)))
                return NULL;
            if (!memcmp(t->hash, hash, sizeof(t->hash))) {
                *mod = sets[s].mod;
                return t;
            }
        }
    }
    return NULL;
}

static BOOL replace(const BYTE *data, unsigned size, void **texture) {
    const char *mod;
    const ModTexture *found = find(data, size, &mod);
    if (!found)
        return FALSE;
    // The game's own D3DXCreateTextureFromFileInMemory, which reads PNG and makes the smaller copies.
    HRESULT result = ((HRESULT(__stdcall *)(void *, const void *, UINT, void **))0x54913b)(
        *(void **)0x3014d54, found->png, found->size, texture);
    fprintf(stderr, "Podrace PC: %s texture %s from the mod %s\n", SUCCEEDED(result) ? "showing" : "can't show",
            found->name, mod);
    fflush(stderr);
    return SUCCEEDED(result);
}

static void __cdecl load_memory(const BYTE *data, unsigned size, void **texture) {
    if (!replace(data, size, texture))
        from_memory(data, size, texture);
}

static void __cdecl load_file(const char *path, void **texture) {
    BOOL replaced = FALSE;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD size = GetFileSize(file, NULL), got = 0;
        BYTE *data = size < (64 << 20) ? HeapAlloc(GetProcessHeap(), 0, size) : NULL;
        if (data && ReadFile(file, data, size, &got, NULL))
            replaced = replace(data, got, texture);
        if (data)
            HeapFree(GetProcessHeap(), 0, data);
        CloseHandle(file);
    }
    if (!replaced)
        from_file(path, texture);
}

BOOL textures_install(void) {
    if (!set_count)
        return TRUE;
    // Every texture in a scene goes through the first, and the few with a file of their own the second.
    static const BYTE memory_start[] = {0x8b, 0x44, 0x24, 0x0c, 0x8b, 0x4c, 0x24, 0x08};
    static const BYTE file_start[] = {0x8b, 0x44, 0x24, 0x08, 0x8b, 0x4c, 0x24, 0x04};
    return BCryptOpenAlgorithmProvider(&sha256, BCRYPT_SHA256_ALGORITHM, NULL, 0) >= 0 &&
           (from_memory = wrap(0x527950, memory_start, sizeof(memory_start), load_memory)) &&
           (from_file = wrap(0x527810, file_start, sizeof(file_start), load_file));
}
