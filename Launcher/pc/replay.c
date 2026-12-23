// SPDX-License-Identifier: GPL-2.0-or-later
// PC replay recording and playback (PODP chunked container).
//
// Header (8 bytes): "PODP" + u16 LE version + u16 LE flags (0). Version 2 pads can hold a stick
//                   position (pad-word.h). Version 1 is the same without them.
// Chunks: u8 tag + u32 LE len + payload[len]
//   0x01 META:   UTF-8 JSON metadata (written by launcher)
//   0x02 SAVES:  starting save files blob (written by launcher)
//   0x03 FRAMES: u32 first_frame (1-based) + u16 frame_count (N) + u16 hash_count (H)
//                + N * (u16 pad0, u16 pad1) + H * (u32 frame, u32 hash)
//   0x05 DESYNC: u32 kind (1 found, 2 repaired, 3 not repaired) + u32 recording seat + u32 first
//                frame that differed + u32 frame repaired at, or given up at + u32 last frame whose
//                hash the repair replaced + u32 cause (repair.c). Only in version 3, which is
//                version 2 with at least one of these.
//   0x04 FOOTER: u32 total_frames + u32 total_hashes + "ENDP" (optional on crash)
#include "pad-word.h"
#include "replay.h"
#include "tour.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PODP_VERSION = 2,
    PODP_HEADER_SIZE = 8,
    PODP_CHUNK_HDR = 5,
    PODP_TAG_META = 0x01,
    PODP_TAG_SAVES = 0x02,
    PODP_TAG_FRAMES = 0x03,
    PODP_TAG_FOOTER = 0x04,
    PODP_TAG_DESYNC = 0x05,
    PODP_VERSION_DESYNC = 3,
    DESYNC_WORDS = 6,
    MAX_DESYNCS = 64,
    REC_RING_SIZE = 4096, // Must be a power of two (~68 seconds buffer).
    REC_BATCH_FRAMES = 30,
    REC_MAX_CHUNK = 600,
    DEFAULT_HASH_EVERY = 30,
};

static const BYTE PODP_MAGIC[4] = {'P', 'O', 'D', 'P'};
static const BYTE PODR_MAGIC[4] = {'P', 'O', 'D', 'R'};
static const BYTE PODP_FOOTER_MAGIC[4] = {'E', 'N', 'D', 'P'};

static void put_u16(BYTE *p, uint16_t v) {
    p[0] = (BYTE)(v & 0xffu);
    p[1] = (BYTE)((v >> 8) & 0xffu);
}

static void put_u32(BYTE *p, uint32_t v) {
    p[0] = (BYTE)(v & 0xffu);
    p[1] = (BYTE)((v >> 8) & 0xffu);
    p[2] = (BYTE)((v >> 16) & 0xffu);
    p[3] = (BYTE)((v >> 24) & 0xffu);
}

static uint16_t get_u16(const BYTE *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get_u32(const BYTE *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void emit_lk(const char *line) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(out, line, (DWORD)strlen(line), &written, NULL);
}

// Normalize a Unix absolute path to Z:\... when running under Wine so CLI tests
// and launchers can pass either form.
static BOOL resolve_env_path(const WCHAR *var, WCHAR *out, DWORD cap) {
    WCHAR raw[4096];
    DWORD n = GetEnvironmentVariableW(var, raw, (DWORD)(sizeof(raw) / sizeof(raw[0])));
    if (!n || n >= (DWORD)(sizeof(raw) / sizeof(raw[0])))
        return FALSE;
    BOOL wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != NULL;
    if (wine && raw[0] == L'/') {
        if (n + 3 > cap)
            return FALSE;
        out[0] = L'Z';
        out[1] = L':';
        for (DWORD i = 0; i <= n; ++i)
            out[2 + i] = raw[i] == L'/' ? L'\\' : raw[i];
        return TRUE;
    }
    if (n + 1 > cap)
        return FALSE;
    memcpy(out, raw, (n + 1) * sizeof(WCHAR));
    return TRUE;
}

// Same 72-byte FNV-1a game state hash as link.c's state_hash().
typedef struct {
    uint32_t level, cutscene, menu, paused, game_seed, nu_seed;
    struct {
        uint32_t flags, action, health;
        float position[3];
    } player[2];
} ReplayGameState;
_Static_assert(sizeof(ReplayGameState) == 18 * 4, "State hash must not include padding");

ReplayGameState play_state;

static uint32_t compute_state_hash(void) {
    BYTE *level = *(BYTE **)0x7731fc;
    int id = level ? *(int *)(level + 0x198) : -1;
    ReplayGameState state = {
        .level = (uint32_t)id,
        .cutscene = *(DWORD *)0x32a02e8,
        .menu = *(DWORD *)0x77b248,
        .paused = *(DWORD *)0x78b348,
        .game_seed = *(DWORD *)0x76b024,
        .nu_seed = *(DWORD *)0x2c1b588,
    };
    for (unsigned i = 0; i < 2; ++i) {
        BYTE *player = ((BYTE **)0x78b2b4)[i];
        if (level && player) {
            state.player[i].flags = *(DWORD *)(player + 0x204);
            state.player[i].action = *(DWORD *)(player + 0xf14);
            state.player[i].health = 0x10000u | *(WORD *)(player + 0x1070);
            memcpy(state.player[i].position, player + 0x68, sizeof(state.player[i].position));
        }
    }
    uint32_t hash = 2166136261u;
    const BYTE *bytes = (const BYTE *)&state;
    for (unsigned i = 0; i < sizeof(state); ++i)
        hash = (hash ^ bytes[i]) * 16777619u;
    play_state = state;
    return hash;
}

// --- Recording (lock-free SPSC ring + background writer thread) --------------

typedef struct {
    uint32_t frame;
    uint16_t pad[2];
    uint32_t hash;
    uint8_t has_hash;
} RecEntry;

static BOOL rec_active;
static BOOL rec_trace;
static HANDLE rec_file = INVALID_HANDLE_VALUE;
static HANDLE rec_wake;
static HANDLE rec_thread;
static unsigned rec_last;
static unsigned rec_hash_every = DEFAULT_HASH_EVERY;
static RecEntry rec_ring[REC_RING_SIZE];
static _Atomic uint32_t rec_head;
static _Atomic uint32_t rec_tail;
static _Atomic int rec_stopping;
static _Atomic int rec_closed;
static _Atomic int rec_overflowed;

// Background writer chunk buffer (only touched by writer thread).
static BYTE rec_chunk_buf[PODP_CHUNK_HDR + 8 + REC_MAX_CHUNK * 4 + REC_MAX_CHUNK * 8];
static uint32_t rec_written_frames;
static uint32_t rec_written_hashes;

static BOOL write_all(HANDLE file, const BYTE *data, DWORD len) {
    DWORD offset = 0;
    while (offset < len) {
        DWORD wrote = 0;
        if (!WriteFile(file, data + offset, len - offset, &wrote, NULL) || wrote == 0)
            return FALSE;
        offset += wrote;
    }
    return TRUE;
}

static BOOL flush_batch(uint32_t tail, uint32_t count) {
    if (count == 0)
        return TRUE;
    uint32_t first_frame = rec_ring[tail & (REC_RING_SIZE - 1)].frame;
    uint16_t hash_count = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (rec_ring[(tail + i) & (REC_RING_SIZE - 1)].has_hash)
            ++hash_count;
    }
    uint32_t payload_len = 8u + count * 4u + (uint32_t)hash_count * 8u;
    rec_chunk_buf[0] = PODP_TAG_FRAMES;
    put_u32(rec_chunk_buf + 1, payload_len);
    BYTE *p = rec_chunk_buf + PODP_CHUNK_HDR;
    put_u32(p, first_frame);
    put_u16(p + 4, (uint16_t)count);
    put_u16(p + 6, hash_count);
    p += 8;
    for (uint32_t i = 0; i < count; ++i) {
        const RecEntry *e = &rec_ring[(tail + i) & (REC_RING_SIZE - 1)];
        put_u16(p, e->pad[0]);
        put_u16(p + 2, e->pad[1]);
        p += 4;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const RecEntry *e = &rec_ring[(tail + i) & (REC_RING_SIZE - 1)];
        if (e->has_hash) {
            put_u32(p, e->frame);
            put_u32(p + 4, e->hash);
            p += 8;
        }
    }
    if (!write_all(rec_file, rec_chunk_buf, PODP_CHUNK_HDR + payload_len))
        return FALSE;
    rec_written_frames += count;
    rec_written_hashes += hash_count;
    return TRUE;
}

static uint32_t rec_events[MAX_DESYNCS][DESYNC_WORDS];
static _Atomic uint32_t rec_event_count;

// Game thread. The first event is kept whatever happens, and it's what marks the file.
void replay_event(unsigned kind, unsigned seat, unsigned mismatch, unsigned at, unsigned through,
                  uint32_t cause) {
    uint32_t n = atomic_load_explicit(&rec_event_count, memory_order_relaxed);
    if (!rec_active || n == MAX_DESYNCS)
        return;
    const uint32_t event[DESYNC_WORDS] = {kind, seat, mismatch, at, through, cause};
    memcpy(rec_events[n], event, sizeof(event));
    atomic_store_explicit(&rec_event_count, n + 1, memory_order_release);
    SetEvent(rec_wake);
}

static BOOL write_event(const uint32_t *event) {
    BYTE version[2], chunk[PODP_CHUNK_HDR + DESYNC_WORDS * 4];
    LARGE_INTEGER at = {.QuadPart = 4}, end = {0};
    put_u16(version, PODP_VERSION_DESYNC);
    chunk[0] = PODP_TAG_DESYNC;
    put_u32(chunk + 1, DESYNC_WORDS * 4);
    for (unsigned i = 0; i < DESYNC_WORDS; ++i)
        put_u32(chunk + PODP_CHUNK_HDR + i * 4, event[i]);
    return SetFilePointerEx(rec_file, at, NULL, FILE_BEGIN) &&
           write_all(rec_file, version, sizeof(version)) &&
           SetFilePointerEx(rec_file, end, NULL, FILE_END) && write_all(rec_file, chunk, sizeof(chunk)) &&
           FlushFileBuffers(rec_file);
}

static DWORD WINAPI writer_thread(void *unused) {
    (void)unused;
    BOOL io_ok = TRUE;
    uint32_t events = 0;
    for (;;) {
        WaitForSingleObject(rec_wake, 500);
        for (; io_ok && events < atomic_load_explicit(&rec_event_count, memory_order_acquire); ++events)
            io_ok = write_event(rec_events[events]);
        for (;;) {
            uint32_t tail = atomic_load_explicit(&rec_tail, memory_order_relaxed);
            uint32_t head = atomic_load_explicit(&rec_head, memory_order_acquire);
            uint32_t avail = head - tail;
            if (avail == 0)
                break;
            // Write contiguous batches of at most REC_MAX_CHUNK frames.
            uint32_t count = avail > REC_MAX_CHUNK ? REC_MAX_CHUNK : avail;
            if (io_ok)
                io_ok = flush_batch(tail, count);
            atomic_store_explicit(&rec_tail, tail + count, memory_order_release);
        }
        if (atomic_load_explicit(&rec_stopping, memory_order_acquire)) {
            uint32_t tail = atomic_load_explicit(&rec_tail, memory_order_relaxed);
            uint32_t head = atomic_load_explicit(&rec_head, memory_order_acquire);
            if (tail == head &&
                (!io_ok || events == atomic_load_explicit(&rec_event_count, memory_order_acquire)))
                break;
        }
    }
    if (io_ok && rec_written_frames > 0 &&
        !atomic_load_explicit(&rec_overflowed, memory_order_acquire)) {
        BYTE footer[PODP_CHUNK_HDR + 12];
        footer[0] = PODP_TAG_FOOTER;
        put_u32(footer + 1, 12);
        put_u32(footer + PODP_CHUNK_HDR, rec_written_frames);
        put_u32(footer + PODP_CHUNK_HDR + 4, rec_written_hashes);
        memcpy(footer + PODP_CHUNK_HDR + 8, PODP_FOOTER_MAGIC, 4);
        write_all(rec_file, footer, sizeof(footer));
        FlushFileBuffers(rec_file);
    }
    if (rec_file != INVALID_HANDLE_VALUE) {
        CloseHandle(rec_file);
        rec_file = INVALID_HANDLE_VALUE;
    }
    if (rec_trace) {
        fprintf(stderr, "Podrace PC: replay recorded frames=%u hashes=%u\n", rec_written_frames,
                rec_written_hashes);
        fflush(stderr);
    }
    return 0;
}

static void(WINAPI *real_exit_process)(UINT);

static void WINAPI hooked_exit_process(UINT code) {
    replay_close();
    real_exit_process(code);
}

static void hook_exit_process(void) {
    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *nt = (void *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR *imports =
        (void *)(base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    void *target = k32 ? (void *)GetProcAddress(k32, "ExitProcess") : NULL;
    if (!target)
        return;
    for (; imports->Name; ++imports) {
        if (_stricmp((char *)(base + imports->Name), "kernel32.dll"))
            continue;
        void **slot = (void **)(base + imports->FirstThunk);
        for (; *slot; ++slot) {
            if (*slot != target)
                continue;
            DWORD old;
            if (VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) {
                real_exit_process = (void(WINAPI *)(UINT)) * slot;
                *slot = (void *)hooked_exit_process;
                VirtualProtect(slot, sizeof(void *), old, &old);
            }
            return;
        }
    }
}

static BOOL init_recording(const WCHAR *path) {
    rec_file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (rec_file == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Podrace PC: could not open replay file for recording (%lu)\n",
                GetLastError());
        fflush(stderr);
        return FALSE;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(rec_file, &size)) {
        CloseHandle(rec_file);
        rec_file = INVALID_HANDLE_VALUE;
        return FALSE;
    }
    if (size.QuadPart == 0) {
        BYTE hdr[PODP_HEADER_SIZE] = {0};
        memcpy(hdr, PODP_MAGIC, 4);
        put_u16(hdr + 4, PODP_VERSION);
        if (!write_all(rec_file, hdr, sizeof(hdr))) {
            CloseHandle(rec_file);
            rec_file = INVALID_HANDLE_VALUE;
            return FALSE;
        }
    } else if (size.QuadPart >= PODP_HEADER_SIZE) {
        BYTE hdr[PODP_HEADER_SIZE];
        DWORD got = 0;
        if (!ReadFile(rec_file, hdr, sizeof(hdr), &got, NULL) || got != sizeof(hdr) ||
            memcmp(hdr, PODP_MAGIC, 4) != 0 || get_u16(hdr + 4) != PODP_VERSION) {
            fprintf(stderr, "Podrace PC: refusing to append to non-PODP replay file\n");
            fflush(stderr);
            CloseHandle(rec_file);
            rec_file = INVALID_HANDLE_VALUE;
            return FALSE;
        }
        LARGE_INTEGER zero = {0};
        if (!SetFilePointerEx(rec_file, zero, NULL, FILE_END)) {
            CloseHandle(rec_file);
            rec_file = INVALID_HANDLE_VALUE;
            return FALSE;
        }
    } else {
        fprintf(stderr, "Podrace PC: replay file header is truncated\n");
        fflush(stderr);
        CloseHandle(rec_file);
        rec_file = INVALID_HANDLE_VALUE;
        return FALSE;
    }

    char every[16] = {0};
    if (GetEnvironmentVariableA("PODRACE_PC_HASH_EVERY", every, sizeof(every))) {
        unsigned parsed = (unsigned)strtoul(every, NULL, 10);
        if (parsed >= 1 && parsed <= 600)
            rec_hash_every = parsed;
    }

    rec_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!rec_wake) {
        CloseHandle(rec_file);
        rec_file = INVALID_HANDLE_VALUE;
        return FALSE;
    }
    rec_thread = CreateThread(NULL, 64 * 1024, writer_thread, NULL, 0, NULL);
    if (!rec_thread) {
        CloseHandle(rec_wake);
        rec_wake = NULL;
        CloseHandle(rec_file);
        rec_file = INVALID_HANDLE_VALUE;
        return FALSE;
    }
    SetThreadPriority(rec_thread, THREAD_PRIORITY_BELOW_NORMAL);
    hook_exit_process();
    rec_active = TRUE;
    if (rec_trace) {
        fprintf(stderr, "Podrace PC: recording replay (hash every %u frames)\n", rec_hash_every);
        fflush(stderr);
    }
    return TRUE;
}

static void push_recorded_frame(uint32_t frame, WORD pad0, WORD pad1, uint32_t hash) {
    if (!rec_active || atomic_load_explicit(&rec_overflowed, memory_order_relaxed))
        return;
    uint32_t head = atomic_load_explicit(&rec_head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&rec_tail, memory_order_acquire);
    if (head - tail >= REC_RING_SIZE) {
        atomic_store_explicit(&rec_overflowed, 1, memory_order_release);
        fprintf(stderr, "Podrace PC: replay ring buffer overflow at frame %u\n", frame);
        return;
    }
    RecEntry *e = &rec_ring[head & (REC_RING_SIZE - 1)];
    e->frame = frame;
    e->pad[0] = pad0;
    e->pad[1] = pad1;
    e->hash = hash;
    e->has_hash = (frame == 1 || (frame % rec_hash_every) == 0) ? 1 : 0;
    atomic_store_explicit(&rec_head, head + 1, memory_order_release);
    if (head + 1 - tail >= REC_BATCH_FRAMES)
        SetEvent(rec_wake);
}

void replay_confirm(unsigned confirmed, unsigned cursor, unsigned history_len,
                    const WORD (*used)[2], const uint32_t *hashes) {
    if (!rec_active || !history_len)
        return;
    unsigned limit = confirmed < cursor ? confirmed : cursor;
    while (rec_last < limit) {
        unsigned f = ++rec_last;
        unsigned i = f % history_len;
        push_recorded_frame(f, used[i][0], used[i][1], hashes[i]);
    }
}

void replay_close(void) {
    if (!rec_active)
        return;
    if (atomic_exchange_explicit(&rec_closed, 1, memory_order_acq_rel) != 0)
        return;
    atomic_store_explicit(&rec_stopping, 1, memory_order_release);
    if (rec_wake)
        SetEvent(rec_wake);
    if (rec_thread) {
        WaitForSingleObject(rec_thread, 2000);
        CloseHandle(rec_thread);
        rec_thread = NULL;
    }
    if (rec_wake) {
        CloseHandle(rec_wake);
        rec_wake = NULL;
    }
    rec_active = FALSE;
}

// --- Playback ----------------------------------------------------------------

typedef struct {
    uint32_t frame;
    uint32_t hash;
} ReplayHash;

static BOOL play_active;
static BOOL play_fast_mode;
static BOOL play_strict_mode;
static uint16_t (*play_pads)[2];
static uint32_t play_count;
static uint32_t play_cap;
static ReplayHash *play_hashes;
static uint32_t play_hash_count;
static uint32_t play_hash_cap;
static uint32_t play_frame;
static uint32_t play_hash_idx;
static uint32_t play_hashes_checked;
static uint32_t play_mismatch_frame;
static uint32_t play_mismatch_expected;
static uint32_t play_mismatch_actual;

static BOOL read_all(HANDLE file, BYTE *buf, DWORD len) {
    DWORD offset = 0;
    while (offset < len) {
        DWORD got = 0;
        if (!ReadFile(file, buf + offset, len - offset, &got, NULL) || got == 0)
            return FALSE;
        offset += got;
    }
    return TRUE;
}

static BOOL ensure_pads(uint32_t need) {
    if (need <= play_cap)
        return TRUE;
    uint32_t next = play_cap ? play_cap * 2 : 4096;
    while (next < need)
        next *= 2;
    void *mem = realloc(play_pads, (size_t)next * sizeof(*play_pads));
    if (!mem)
        return FALSE;
    play_pads = mem;
    play_cap = next;
    return TRUE;
}

static BOOL ensure_hashes(uint32_t need) {
    if (need <= play_hash_cap)
        return TRUE;
    uint32_t next = play_hash_cap ? play_hash_cap * 2 : 256;
    while (next < need)
        next *= 2;
    void *mem = realloc(play_hashes, (size_t)next * sizeof(*play_hashes));
    if (!mem)
        return FALSE;
    play_hashes = mem;
    play_hash_cap = next;
    return TRUE;
}

static DWORD WINAPI playback_commands(void *unused) {
    (void)unused;
    char buffer[256], chunk[256];
    DWORD size;
    unsigned used = 0;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), chunk, sizeof(chunk), &size, NULL) && size) {
        for (DWORD i = 0; i < size; ++i) {
            if (chunk[i] == '\r')
                continue;
            if (chunk[i] != '\n') {
                if (used < sizeof(buffer) - 1)
                    buffer[used++] = chunk[i];
                continue;
            }
            buffer[used] = 0;
            char quote;
            if (sscanf(buffer, "lk { \"stop\" : %c", &quote) == 1 && quote == '"') {
                emit_lk("lk {\"status\":\"ended\",\"detail\":\"stopped\"}\n");
                TerminateProcess(GetCurrentProcess(), 0);
            }
            used = 0;
        }
    }
    return 0;
}

static uint32_t play_desyncs[MAX_DESYNCS][DESYNC_WORDS];
static unsigned play_desync_count, play_skipped;
static char play_note[96]; // Ends every line about the result of a run with a desync.

static void describe_desyncs(unsigned version) {
    unsigned found = 0, repaired = 0;
    for (unsigned i = 0; i < play_desync_count; ++i) {
        const uint32_t *d = play_desyncs[i];
        found += d[0] == REPLAY_DESYNC;
        repaired += d[0] == REPLAY_REPAIRED;
        fprintf(stderr, "Podrace PC: replay %s frame=%u at=%u through=%u cause=%08x\n",
                d[0] == REPLAY_DESYNC     ? "desync found"
                : d[0] == REPLAY_REPAIRED ? "desync repaired"
                                          : "desync not repaired",
                d[2], d[3], d[4], d[5]);
    }
    if (version == PODP_VERSION_DESYNC)
        snprintf(play_note, sizeof(play_note), "; NOT A CLEAN RUN: the games desynced %u time%s, %u repaired",
                 found, found == 1 ? "" : "s", repaired);
}

// The guest's file still holds the pads and hashes of the steps that its repair replaced.
static BOOL replaced(uint32_t frame) {
    for (unsigned i = 0; i < play_desync_count; ++i) {
        const uint32_t *d = play_desyncs[i];
        if (d[0] == REPLAY_REPAIRED && d[1] == 1 && frame >= d[2] && frame <= d[4])
            return TRUE;
    }
    return FALSE;
}

static BOOL init_playback(const WCHAR *path) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Podrace PC: could not open replay file (%lu)\n", GetLastError());
        fflush(stderr);
        emit_lk("lk {\"status\":\"ended\",\"detail\":\"Could not open the replay file\"}\n");
        return FALSE;
    }
    LARGE_INTEGER file_size;
    if (!GetFileSizeEx(file, &file_size) || file_size.QuadPart < PODP_HEADER_SIZE) {
        CloseHandle(file);
        fprintf(stderr, "Podrace PC: replay file is too short\n");
        fflush(stderr);
        emit_lk("lk {\"status\":\"ended\",\"detail\":\"Replay file is invalid or empty\"}\n");
        return FALSE;
    }
    BYTE hdr[PODP_HEADER_SIZE];
    if (!read_all(file, hdr, sizeof(hdr))) {
        CloseHandle(file);
        return FALSE;
    }
    if (memcmp(hdr, PODR_MAGIC, 4) == 0) {
        CloseHandle(file);
        fprintf(stderr, "Podrace PC: refusing to open GameCube (PODR) replay on PC\n");
        fflush(stderr);
        emit_lk("lk {\"status\":\"ended\",\"detail\":\"This is a GameCube replay, not a PC replay\"}\n");
        return FALSE;
    }
    uint16_t version = get_u16(hdr + 4);
    if (memcmp(hdr, PODP_MAGIC, 4) != 0 || !version || version > PODP_VERSION_DESYNC) {
        CloseHandle(file);
        fprintf(stderr, "Podrace PC: unsupported replay format (version %u)\n", version);
        fflush(stderr);
        emit_lk("lk {\"status\":\"ended\",\"detail\":\"Unsupported PC replay format\"}\n");
        return FALSE;
    }

    uint64_t pos = PODP_HEADER_SIZE;
    uint64_t total_len = (uint64_t)file_size.QuadPart;
    while (pos + PODP_CHUNK_HDR <= total_len) {
        BYTE ch[PODP_CHUNK_HDR];
        if (!read_all(file, ch, sizeof(ch)))
            break;
        BYTE tag = ch[0];
        uint32_t len = get_u32(ch + 1);
        pos += PODP_CHUNK_HDR;
        if ((uint64_t)len > total_len - pos)
            break; // Truncated tail from a crash: keep all complete chunks before it.
        if (tag == PODP_TAG_FRAMES) {
            if (len < 8)
                break;
            BYTE *payload = malloc(len);
            if (!payload || !read_all(file, payload, len)) {
                free(payload);
                break;
            }
            uint32_t first = get_u32(payload);
            uint16_t frame_count = get_u16(payload + 4);
            uint16_t hash_count = get_u16(payload + 6);
            uint64_t expected_len = 8ull + (uint64_t)frame_count * 4ull + (uint64_t)hash_count * 8ull;
            if (expected_len != len || first != play_count + 1) {
                free(payload);
                break;
            }
            if (!ensure_pads(play_count + frame_count) ||
                !ensure_hashes(play_hash_count + hash_count)) {
                free(payload);
                CloseHandle(file);
                return FALSE;
            }
            const BYTE *p = payload + 8;
            BOOL valid = TRUE;
            for (uint16_t i = 0; i < frame_count; ++i) {
                uint16_t p0 = get_u16(p);
                uint16_t p1 = get_u16(p + 2);
                if (!pad_valid(p0) || !pad_valid(p1)) {
                    valid = FALSE;
                    break;
                }
                play_pads[play_count + i][0] = p0;
                play_pads[play_count + i][1] = p1;
                p += 4;
            }
            if (!valid) {
                free(payload);
                break;
            }
            for (uint16_t i = 0; i < hash_count; ++i) {
                uint32_t f = get_u32(p);
                uint32_t h = get_u32(p + 4);
                p += 8;
                if (f >= first && f < first + frame_count &&
                    (play_hash_count == 0 || f > play_hashes[play_hash_count - 1].frame)) {
                    play_hashes[play_hash_count].frame = f;
                    play_hashes[play_hash_count].hash = h;
                    ++play_hash_count;
                }
            }
            play_count += frame_count;
            free(payload);
            pos += len;
        } else if (tag == PODP_TAG_FOOTER) {
            break;
        } else if (tag == PODP_TAG_DESYNC && len == DESYNC_WORDS * 4) {
            BYTE payload[DESYNC_WORDS * 4];
            if (!read_all(file, payload, sizeof(payload)))
                break;
            for (unsigned i = 0; play_desync_count < MAX_DESYNCS && i < DESYNC_WORDS; ++i)
                play_desyncs[play_desync_count][i] = get_u32(payload + i * 4);
            play_desync_count += play_desync_count < MAX_DESYNCS;
            pos += len;
        } else {
            pos += len;
            LARGE_INTEGER next;
            next.QuadPart = (LONGLONG)pos;
            if (!SetFilePointerEx(file, next, NULL, FILE_BEGIN))
                break;
        }
    }
    CloseHandle(file);

    if (play_count == 0) {
        fprintf(stderr, "Podrace PC: replay contains no frames\n");
        fflush(stderr);
        emit_lk("lk {\"status\":\"ended\",\"detail\":\"Replay contains no frames\"}\n");
        return FALSE;
    }

    describe_desyncs(version);
    play_fast_mode = GetEnvironmentVariableW(L"PODRACE_PC_REPLAY_FAST", NULL, 0) != 0;
    play_strict_mode = GetEnvironmentVariableW(L"PODRACE_PC_REPLAY_STRICT", NULL, 0) != 0;
    if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE) {
        HANDLE t = CreateThread(NULL, 64 * 1024, playback_commands, NULL, 0, NULL);
        if (t)
            CloseHandle(t);
    }

    play_active = TRUE;
    tour_init();
    fprintf(stderr, "Podrace PC: playing replay (%u frames, %u hashes)\n", play_count,
            play_hash_count);
    fflush(stderr);
    return TRUE;
}

void replay_play_frame(WORD pads[2]) {
    if (!play_active)
        return;
    ++play_frame;
    if (play_frame > play_count) {
        if (play_mismatch_frame) {
            char msg[192];
            fprintf(stderr,
                    "Podrace PC: replay finished with mismatch frame=%u expected=%08x actual=%08x "
                    "frames=%u hashes=%u%s\n",
                    play_mismatch_frame, play_mismatch_expected, play_mismatch_actual, play_count,
                    play_hashes_checked, play_note);
            fflush(stderr);
            snprintf(msg, sizeof(msg),
                     "lk {\"status\":\"ended\",\"detail\":\"hash mismatch at frame %u "
                     "(expected %08x, got %08x)\"}\n",
                     play_mismatch_frame, play_mismatch_expected, play_mismatch_actual);
            emit_lk(msg);
            TerminateProcess(GetCurrentProcess(), 5);
        }
        fprintf(stderr, "Podrace PC: replay complete frames=%u hashes=%u mismatches=0 skipped=%u%s\n",
                play_count, play_hashes_checked, play_skipped, play_note);
        fflush(stderr);
        char msg[192];
        snprintf(msg, sizeof(msg), "lk {\"status\":\"ended\",\"detail\":\"end of the replay%s\"}\n",
                 play_note);
        emit_lk(msg);
        TerminateProcess(GetCurrentProcess(), 0);
    }

    uint32_t actual = compute_state_hash();
    while (play_hash_idx < play_hash_count && play_hashes[play_hash_idx].frame < play_frame)
        ++play_hash_idx;
    if (play_hash_idx < play_hash_count && play_hashes[play_hash_idx].frame == play_frame &&
        replaced(play_frame)) {
        ++play_skipped;
        ++play_hash_idx;
    }
    if (play_hash_idx < play_hash_count && play_hashes[play_hash_idx].frame == play_frame) {
        uint32_t expected = play_hashes[play_hash_idx].hash;
        ++play_hashes_checked;
        if (actual != expected && !play_mismatch_frame) {
            play_mismatch_frame = play_frame;
            play_mismatch_expected = expected;
            play_mismatch_actual = actual;
            fprintf(stderr, "PC replay mismatch frame %u expected=%08x actual=%08x\n", play_frame,
                    expected, actual);
            fflush(stderr);
            char msg[192];
            snprintf(msg, sizeof(msg),
                     "lk {\"status\":\"mismatch\",\"detail\":\"Frame %u differed "
                     "(expected %08x, got %08x)\"}\n",
                     play_frame, expected, actual);
            emit_lk(msg);
            if (play_strict_mode) {
                snprintf(msg, sizeof(msg),
                         "lk {\"status\":\"ended\",\"detail\":\"hash mismatch at frame %u "
                         "(expected %08x, got %08x)\"}\n",
                         play_frame, expected, actual);
                emit_lk(msg);
                TerminateProcess(GetCurrentProcess(), 5);
            }
        }
        ++play_hash_idx;
    }

    tour_step(play_frame);
    if (play_frame == 1 || (play_frame % 60) == 0) {
        char msg[96];
        snprintf(msg, sizeof(msg), "lk {\"status\":\"playing\",\"detail\":\"%u/%u\"}\n",
                 play_frame, play_count);
        emit_lk(msg);
    }
    pads[0] = play_pads[play_frame - 1][0];
    pads[1] = play_pads[play_frame - 1][1];
}

// --- Public entry points -----------------------------------------------------

BOOL replay_init(BOOL linked) {
    rec_trace = GetEnvironmentVariableW(L"PODRACE_PC_TRACE", NULL, 0) != 0;
    WCHAR path[4096];
    if (resolve_env_path(L"PODRACE_PC_REPLAY", path, (DWORD)(sizeof(path) / sizeof(path[0])))) {
        if (linked) {
            fprintf(stderr, "Podrace PC: cannot link and play a replay at the same time\n");
            fflush(stderr);
            return FALSE;
        }
        return init_playback(path);
    }
    if (linked &&
        resolve_env_path(L"PODRACE_PC_RECORD", path, (DWORD)(sizeof(path) / sizeof(path[0])))) {
        // The run matters more than its recording, so co-op goes on without one.
        if (!init_recording(path)) {
            fprintf(stderr, "Podrace PC: playing on without a replay\n");
            fflush(stderr);
        }
    }
    return TRUE;
}

BOOL replay_recording(void) { return rec_active; }
unsigned replay_current(void) { return play_frame; }
BOOL replay_playing(void) { return play_active; }
BOOL replay_fast(void) { return play_active && play_fast_mode; }
