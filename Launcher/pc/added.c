// SPDX-License-Identifier: GPL-2.0-or-later
// The launcher checks a mod's file and unpacks it (podrace/src/pc_mod_files.rs). Its folder holds:
//   mod.txt    1 if it changes the game or 0, then its name, each on its own line
//   mod.dll    the code, if it has any, as mods.py packs it
//   textures/  the pictures, as in mods/
#include "added.h"
#include <stdio.h>
#include <stdlib.h>

// A mod's file holds these as they were when it was packed, so MOD_INTERFACE rises when any of them changes.
_Static_assert(MOD_INTERFACE == 1 && sizeof(Mod) == 32 && sizeof(ModChange) == 32 && sizeof(ModStep) == 36,
               "raise MOD_INTERFACE, then change this");

static BYTE *read_file(const WCHAR *path, DWORD most, DWORD *size) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return NULL;
    DWORD length = GetFileSize(file, NULL);
    BYTE *data = length <= most ? malloc(length + 1) : NULL;
    if (data && (!ReadFile(file, data, length, size, NULL) || *size != length)) {
        free(data);
        data = NULL;
    }
    if (data)
        data[length] = 0;
    CloseHandle(file);
    return data;
}

static void *find_call(const char *name) {
    for (const ModCall *c = mod_calls; c->name; ++c)
        if (!strcmp(c->name, name))
            return c->call;
    return NULL;
}

static BOOL load_code(const WCHAR *path, ModEntry *entry, char *why, size_t size) {
    HMODULE module = LoadLibraryW(path);
    if (!module) {
        snprintf(why, size,
                 "Windows didn't load the code of the mod %s (error %lu). An antivirus may have blocked it.",
                 entry->name, GetLastError());
        return FALSE;
    }
    const Mod *(*start)(void *(*)(const char *)) = (void *)GetProcAddress(module, "podrace_mod");
    entry->mod = start ? start(find_call) : NULL;
    if (!entry->mod)
        snprintf(why, size, "The mod %s was made for a different version of Podrace", entry->name);
    return entry->mod != NULL;
}

// The texture that a file is for, by its name: 256x256-0123456789abcdef.png
static BOOL texture_name(const WCHAR *file, ModTexture *texture) {
    char name[64];
    unsigned long long hash;
    int end = 0;
    if (!WideCharToMultiByte(CP_ACP, 0, file, -1, name, sizeof(name), NULL, NULL) ||
        sscanf(name, "%4ux%4u-%16llx%n", &texture->width, &texture->height, &hash, &end) != 3 ||
        strcmp(name + end, ".png"))
        return FALSE;
    for (int i = 7; i >= 0; --i, hash >>= 8)
        texture->hash[i] = (BYTE)hash;
    name[end] = 0;
    return (texture->name = strdup(name)) != NULL;
}

static BOOL load_textures(const WCHAR *folder, ModEntry *entry) {
    enum { MOST = 4096 };
    WCHAR path[1024];
    WIN32_FIND_DATAW found;
    _snwprintf(path, ARRAYSIZE(path), L"%ls\\textures\\*.png", folder);
    HANDLE search = FindFirstFileW(path, &found);
    if (search == INVALID_HANDLE_VALUE)
        return TRUE; // It has none.
    ModTexture *list = calloc(MOST, sizeof(*list));
    BOOL good = list != NULL;
    unsigned count = 0;
    do {
        DWORD size;
        good = good && count < MOST && texture_name(found.cFileName, &list[count]);
        _snwprintf(path, ARRAYSIZE(path), L"%ls\\textures\\%ls", folder, found.cFileName);
        good = good && (list[count].png = read_file(path, 32 << 20, &size));
        if (good)
            list[count++].size = size;
    } while (good && FindNextFileW(search, &found));
    FindClose(search);
    entry->textures = list;
    entry->texture_count = count;
    return good;
}

const ModEntry *added_load(const char *name, char *why, size_t size) {
    static const Mod no_code = {.made_for = MOD_INTERFACE};
    WCHAR folder[800], path[1024];
    DWORD root = GetEnvironmentVariableW(L"PODRACE_PC_MOD_FILES", folder, 700), length = 0;
    size_t id = strcspn(name, "@");
    snprintf(why, size, "The files of the mod %.60s are missing. Remove it on the Mods page and add it again.", name);
    // It becomes part of a path.
    if (!root || root >= 700 || strlen(name) > 60 ||
        strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-@") != strlen(name))
        return NULL;
    _snwprintf(folder + root, ARRAYSIZE(folder) - root, L"\\%hs", name);
    _snwprintf(path, ARRAYSIZE(path), L"%ls\\mod.txt", folder);
    char *text = (char *)read_file(path, 1024, &length);
    ModEntry *entry = calloc(1, sizeof(*entry));
    char *own_id = strdup(name);
    if (!text || !entry || !own_id || (text[0] != '0' && text[0] != '1') || text[1] != '\n')
        return NULL;
    own_id[id] = 0;
    text[2 + strcspn(text + 2, "\r\n")] = 0;
    *entry = (ModEntry){.mod = &no_code, .id = own_id, .name = text + 2, .changes_game = text[0] == '1'};
    if (!load_textures(folder, entry))
        return NULL;
    _snwprintf(path, ARRAYSIZE(path), L"%ls\\mod.dll", folder);
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        // One that changes the game has code, so an antivirus or the player has taken it away.
        return entry->changes_game || !entry->texture_count ? NULL : entry;
    return load_code(path, entry, why, size) ? entry : NULL;
}
