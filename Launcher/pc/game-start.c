// SPDX-License-Identifier: GPL-2.0-or-later
#define _WIN32_WINNT 0x0a00
#include "game-start.h"
#include <bcrypt.h>
#include <shlobj.h>
#include <stdio.h>

// JP 1.0 has no signature or PE checksum. Only change the characteristics byte of this
// exact image. The launcher checks the install, but this may also be a copy in pc-link.
enum { JP_SIZE = 3821568, CHARACTERISTICS = 0x15e };
static const BYTE jp_sha256[32] = {
    0xe2, 0x24, 0x19, 0x7c, 0x7c, 0xa5, 0x88, 0x91, 0xd8, 0xbc, 0x0f, 0x3d, 0xa6, 0xa3, 0xd2, 0x9e,
    0xd9, 0xff, 0x21, 0x3f, 0x9b, 0x8e, 0xf5, 0x2e, 0x37, 0x08, 0xec, 0x0d, 0xb2, 0xf0, 0x92, 0x1b,
};

enum Verification { UNKNOWN, WRONG, JP };

static enum Verification jp_image(HANDLE file, BYTE *bytes) {
    LARGE_INTEGER size;
    DWORD read;
    if (!GetFileSizeEx(file, &size))
        return UNKNOWN;
    if (size.QuadPart != JP_SIZE)
        return WRONG;
    if (!ReadFile(file, bytes, JP_SIZE, &read, NULL) || read != JP_SIZE)
        return UNKNOWN;
    BCRYPT_ALG_HANDLE sha;
    BYTE hash[32];
    if (BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0)
        return UNKNOWN;
    NTSTATUS status = BCryptHash(sha, NULL, 0, bytes, JP_SIZE, hash, sizeof(hash));
    BCryptCloseAlgorithmProvider(sha, 0);
    if (status < 0)
        return UNKNOWN;
    return memcmp(hash, jp_sha256, sizeof(hash)) ? WRONG : JP;
}

static HANDLE verified_copy(const WCHAR *path, const BYTE *bytes) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return NULL;
    LARGE_INTEGER size;
    BYTE buffer[32768];
    if (GetFileSizeEx(file, &size) && size.QuadPart == JP_SIZE) {
        DWORD at = 0, read;
        while (at < JP_SIZE && ReadFile(file, buffer, min(sizeof(buffer), JP_SIZE - at), &read, NULL) &&
               read && !memcmp(buffer, bytes + at, read))
            at += read;
        if (at == JP_SIZE)
            return file;
    }
    CloseHandle(file);
    return NULL;
}

static BOOL directory(WCHAR *path, const WCHAR *part) {
    if (wcslen(path) + wcslen(part) >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    wcscat(path, part);
    if (CreateDirectoryW(path, NULL))
        return TRUE;
    if (GetLastError() != ERROR_ALREADY_EXISTS)
        return FALSE;
    DWORD attrs = GetFileAttributesW(path);
    return (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
}

// Stable name for the firewall and process watchers. Never open an existing file for write,
// even after a torn write or if a link points back into the install.
static void cache_image(GameImage *image, const BYTE *bytes) {
    WCHAR temp[MAX_PATH];
    image->fallback = "cache directory";
    if (!directory(image->path, L"\\Podrace") || !directory(image->path, L"\\pc-jp-laa")) {
        image->error = GetLastError();
        return;
    }
    if (wcslen(image->path) + 32 >= MAX_PATH) {
        image->error = ERROR_FILENAME_EXCED_RANGE;
        return;
    }
    // Wine can reuse the same process id on every start, even after an interrupted write.
    swprintf(temp, MAX_PATH, L"%ls\\%08lx-%08lx.tmp", image->path, GetCurrentProcessId(), GetTickCount());
    wcscat(image->path, L"\\LegoStarwars.exe");
    image->file = verified_copy(image->path, bytes);
    if (!image->file) {
        image->fallback = "writing cache";
        HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            image->error = GetLastError();
            return;
        }
        DWORD written;
        BOOL ok = WriteFile(file, bytes, JP_SIZE, &written, NULL);
        if (ok && written != JP_SIZE) {
            SetLastError(ERROR_DISK_FULL);
            ok = FALSE;
        }
        ok = ok && FlushFileBuffers(file);
        image->error = ok ? 0 : GetLastError();
        CloseHandle(file);
        if (!ok || !MoveFileExW(temp, image->path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            if (ok)
                image->error = GetLastError();
            DeleteFileW(temp);
        }
        // Another runner may have published its copy first.
        image->file = verified_copy(image->path, bytes);
        if (!image->file) {
            if (!image->error) {
                image->fallback = "verifying cache";
                image->error = ERROR_INVALID_DATA;
            }
            return;
        }
    }
    image->fallback = NULL;
    image->error = 0;
}

BOOL prepare_image(GameImage *image) {
    image->fallback = "reading original";
    HANDLE file = CreateFileW(L".\\LegoStarwars.exe", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        image->error = GetLastError();
        return TRUE;
    }
    BYTE *bytes = malloc(JP_SIZE);
    enum Verification check = bytes ? jp_image(file, bytes) : UNKNOWN;
    if (!bytes) {
        image->error = ERROR_OUTOFMEMORY;
    } else if (check != JP) {
        image->fallback = "could not verify JP 1.0";
    } else {
        bytes[CHARACTERISTICS] |= IMAGE_FILE_LARGE_ADDRESS_AWARE;
        HRESULT result = SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, image->path);
        if (result == S_OK && image->path[0])
            cache_image(image, bytes);
        else {
            image->fallback = "local application data unavailable";
            image->error = result;
        }
    }
    free(bytes);
    CloseHandle(file);
    return check != WRONG;
}

void game_dlls(BOOL on) {
    WCHAR folder[MAX_PATH];
    DWORD length = GetCurrentDirectoryW(ARRAYSIZE(folder), folder);
    SetDllDirectoryW(on && length && length < ARRAYSIZE(folder) ? folder : NULL);
}
