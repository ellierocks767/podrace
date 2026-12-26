// SPDX-License-Identifier: GPL-2.0-or-later
// Records what plays a run back: the pads of every step, and enough about the game to tell whether
// a playback is right and to put it right. The game's thread only queues; one of our own writes.
#include "pacing.h"
#include "repair.h"
#include "replay-format.h"
#include "replay.h"
#include "snapshot.h"
#include "splits.h"
#include "tour.h"

#include <bcrypt.h>
#include <stdatomic.h>
#include <stdio.h>

enum {
    RING = 4096, // About 68 seconds of steps. A power of two, like BLOBS.
    BLOBS = 256,
    BATCH = 30,
    MAX_BATCH = 600,
    HASH_EVERY = 30,
    STATE_FIRST = 60,   // Steps from a room's start to its first state: it has settled by then.
    STATE_EVERY = 1800, // 30 seconds.
    ALONE = 16,         // Steps remembered when nothing is predicted.
};

typedef struct {
    uint32_t frame, hash, ms, state[STATE_WORDS];
    PadWord pad[2];
    BOOL has_hash;
} Step;

// Everything but the steps. The writer frees them.
typedef struct {
    uint8_t tag;
    uint32_t size;
    uint8_t *data;
} Blob;

static BOOL active, trace, alone;
static HANDLE file = INVALID_HANDLE_VALUE, wake, thread;
static double began;
static unsigned last, hash_every = HASH_EVERY;
static Step steps[RING];
static Blob blobs[BLOBS];
static _Atomic uint32_t step_head, step_tail, blob_head, blob_tail;
static _Atomic int stopping, closed, lost; // Lost: something didn't fit, so the file isn't whole.
static uint32_t crc, written_steps, written_hashes, written_states;

static DWORD write_error;

static BOOL write_all(const void *data, DWORD size) {
    DWORD written = 0;
    if (!size || (WriteFile(file, data, size, &written, NULL) && written == size))
        return TRUE;
    write_error = GetLastError();
    return FALSE;
}

static BOOL write_chunk(uint8_t tag, const uint8_t *data, uint32_t size) {
    uint8_t head[PODP_CHUNK_HEAD] = {tag}, tail[PODP_CHUNK_TAIL];
    put_u32(head + 1, size);
    crc = podp_crc(podp_crc(crc, head, sizeof(head)), data, size);
    put_u32(tail, crc);
    return write_all(head, sizeof(head)) && write_all(data, size) && write_all(tail, sizeof(tail));
}

static BOOL write_steps(uint32_t from, uint32_t count) {
    static uint8_t frames[8 + MAX_BATCH * 12], summary[MAX_BATCH * SUMMARY_BYTES], switches[MAX_BATCH * 5];
    uint32_t hashes = 0, switched = 0;
    uint8_t *pads = frames + 8, *hash = pads + count * 4;
    for (uint32_t i = 0; i < count; ++i) {
        const Step *s = &steps[(from + i) % RING];
        put_u16(pads + i * 4, (uint16_t)s->pad[0]);
        put_u16(pads + i * 4 + 2, (uint16_t)s->pad[1]);
        if ((s->pad[0] | s->pad[1]) & PAD_SWITCHES) {
            put_u32(switches + switched, s->frame);
            switches[switched + 4] = (uint8_t)(s->pad[0] >> 16 | s->pad[1] >> 16 << 2);
            switched += 5;
        }
        if (!s->has_hash)
            continue;
        put_u32(hash + hashes * 8, s->frame);
        put_u32(hash + hashes * 8 + 4, s->hash);
        uint8_t *entry = summary + hashes++ * SUMMARY_BYTES;
        put_u32(entry, s->frame);
        put_u32(entry + 4, s->ms);
        for (unsigned w = 0; w < STATE_WORDS; ++w)
            put_u32(entry + 8 + w * 4, s->state[w]);
    }
    put_u32(frames, steps[from % RING].frame);
    put_u16(frames + 4, (uint16_t)count);
    put_u16(frames + 6, (uint16_t)hashes);
    if (!write_chunk(PODP_FRAMES, frames, 8 + count * 4 + hashes * 8) ||
        (switched && !write_chunk(PODP_SWITCHES, switches, switched)) ||
        (hashes && !write_chunk(PODP_SUMMARY, summary, hashes * SUMMARY_BYTES)))
        return FALSE;
    written_steps += count;
    written_hashes += hashes;
    return TRUE;
}

static DWORD WINAPI writer(void *unused) {
    (void)unused;
    BOOL ok = TRUE, stop, told = FALSE;
    do {
        WaitForSingleObject(wake, 500);
        stop = atomic_load(&stopping); // Before looking, so that nothing queued by then is missed.
        for (uint32_t at; (at = atomic_load(&blob_tail)) != atomic_load(&blob_head);
             atomic_store(&blob_tail, at + 1)) {
            Blob *b = &blobs[at % BLOBS];
            ok = ok && write_chunk(b->tag, b->data, b->size);
            written_states += b->tag == PODP_STATE;
            free(b->data);
        }
        for (uint32_t at, count; (at = atomic_load(&step_tail)) != atomic_load(&step_head);
             atomic_store(&step_tail, at + count)) {
            count = atomic_load(&step_head) - at;
            if (count > MAX_BATCH)
                count = MAX_BATCH;
            ok = ok && write_steps(at, count);
        }
        if (!ok && !told) {
            DWORD error = write_error;
            fprintf(stderr, "Podrace PC: the replay stops at frame %u, as its file couldn't be written (%lu)\n",
                    written_steps, error);
            fflush(stderr);
            told = TRUE;
        }
    } while (!stop);
    if (ok && written_steps && !atomic_load(&lost)) {
        uint8_t footer[12] = {0, 0, 0, 0, 0, 0, 0, 0, 'E', 'N', 'D', 'P'};
        put_u32(footer, written_steps);
        put_u32(footer + 4, written_hashes);
        write_chunk(PODP_FOOTER, footer, sizeof(footer));
        FlushFileBuffers(file);
    }
    CloseHandle(file);
    if (trace)
        fprintf(stderr, "Podrace PC: replay recorded frames=%u hashes=%u states=%u%s\n",
                written_steps, written_hashes, written_states,
                !ok || atomic_load(&lost) ? " INCOMPLETE" : "");
    fflush(stderr);
    return 0;
}

static void drop(const char *what) {
    if (!atomic_exchange(&lost, 1))
        fprintf(stderr, "Podrace PC: the replay is missing a %s, so it ends early\n", what);
}

// Takes `data`, from malloc.
static void post(uint8_t tag, uint8_t *data, uint32_t size) {
    uint32_t head = atomic_load(&blob_head);
    if (!data || head - atomic_load(&blob_tail) >= BLOBS) {
        free(data);
        drop("note");
        return;
    }
    blobs[head % BLOBS] = (Blob){tag, size, data};
    atomic_store(&blob_head, head + 1);
    SetEvent(wake);
}

static void post_words(uint8_t tag, const uint32_t *words, unsigned count) {
    uint8_t *data = malloc(count * 4);
    for (unsigned i = 0; data && i < count; ++i)
        put_u32(data + i * 4, words[i]);
    post(tag, data, count * 4);
}

static uint32_t elapsed(double at) { return at > began ? (uint32_t)(at - began) : 0; }

static void push(uint32_t frame, const PadWord pad[2], uint32_t hash, const uint32_t *state, double at) {
    static uint32_t before[STATE_WORDS];
    uint32_t head = atomic_load(&step_head), queued = head - atomic_load(&step_tail);
    if (atomic_load(&lost)) // The steps have to be contiguous.
        return;
    if (queued >= RING) {
        drop("step");
        return;
    }
    Step *s = &steps[head % RING];
    // The level, a cutscene, the menu and pause, wherever they change.
    BOOL turned = memcmp(before, state, WORD_FIRST_SEED * sizeof(*before)) != 0;
    *s = (Step){.frame = frame, .hash = hash, .ms = elapsed(at), .pad = {pad[0], pad[1]}};
    s->has_hash = frame == 1 || frame % hash_every == 0 || turned;
    memcpy(s->state, state, sizeof(s->state));
    memcpy(before, state, sizeof(before));
    atomic_store(&step_head, head + 1);
    if (queued + 1 >= BATCH)
        SetEvent(wake);
}

// --- States --------------------------------------------------------------------------------------

static unsigned state_from, state_at, repaired_at; // The last one's base and frame.
static double state_ms;                            // The longest one took.
static SplitTracker room_splits;

static void sample_splits(uint32_t frame) {
    SplitSample s;
    memset(&s, 0, sizeof(s));
    s.status = *(const uint8_t *)0x79a845;
    s.start = *(const uint8_t *)0x799390;
    s.title = *(const uint8_t *)0x77b248;
    s.cutscene = *(const uint8_t *)0x78b30c;
    s.currscene = *(const uint8_t *)0x772434;
    s.level = -1;
    memcpy(s.door, (const char *)0x7993a0, 16);
    s.door[16] = '\0';
    const BYTE *world = *(const BYTE *const *)0x7731fc;
    if (world) {
        s.level = *(const int32_t *)(world + 0x198);
        memcpy(s.levelpath, (const char *)world, 64);
        s.levelpath[64] = '\0';
    }
    splits_step(&room_splits, frame, &s);
}

static BOOL sha256_file_hex(const WCHAR *path, char hex[65]) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return FALSE;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    BYTE digest[32];
    BOOL ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) == 0 &&
              BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) == 0;
    BYTE buf[4096];
    DWORD got = 0;
    uint64_t total = 0;
    while (ok && ReadFile(f, buf, sizeof(buf), &got, NULL) && got > 0) {
        total += got;
        ok = BCryptHashData(hash, buf, got, 0) == 0;
    }
    CloseHandle(f);
    ok = ok && total > 0 && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0;
    if (hash)
        BCryptDestroyHash(hash);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok)
        return FALSE;
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        hex[i * 2] = digits[digest[i] >> 4];
        hex[i * 2 + 1] = digits[digest[i] & 15];
    }
    hex[64] = '\0';
    return TRUE;
}

static void post_end_saves(void) {
    char *json = malloc(4096);
    if (!json)
        return;
    size_t used = (size_t)snprintf(json, 4096, "{\"slots\":{");
    BOOL first = TRUE;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW(L"lsw_*", &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            const WCHAR *slot = fd.cFileName;
            // Match lsw_<digits> only (1 or 2 digits, matching pc_saves.rs).
            if (wcsncmp(slot, L"lsw_", 4) != 0 && wcsncmp(slot, L"LSW_", 4) != 0)
                continue;
            const WCHAR *d = slot + 4;
            if (!d[0] || d[0] < L'0' || d[0] > L'9' || (d[1] && (d[1] < L'0' || d[1] > L'9' || d[2])))
                continue;
            const WCHAR *files[2] = {L"LSW.BIN", L"CODE.BIN"};
            for (int i = 0; i < 2; ++i) {
                WCHAR full[64];
                _snwprintf(full, 64, L"%ls\\%ls", slot, files[i]);
                char hex[65];
                if (!sha256_file_hex(full, hex))
                    continue;
                char key[32];
                snprintf(key, sizeof(key), "lsw_%ls/%ls", d, files[i]);
                if (used + 128 < 4096) {
                    used += (size_t)snprintf(json + used, 4096 - used, "%s\"%s\":\"%s\"",
                                             first ? "" : ",", key, hex);
                    first = FALSE;
                }
            }
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    if (first) {
        free(json);
        return;
    }
    used += (size_t)snprintf(json + used, 4096 - used, "}}");
    post(PODP_END_SAVES, (uint8_t *)json, (uint32_t)used);
}

static BOOL keep_state(const ReplayHistory *h, uint32_t reason) {
    unsigned frame = h->confirmed < h->cursor ? h->confirmed : h->cursor, i = frame % h->length;
    if (!snapshot_has(frame) && reason == STATE_LEAVING && frame)
        i = --frame % h->length; // This step wasn't saved.
    unsigned base = state_base();
    if (!base || frame <= base || !snapshot_has(frame) || (base == state_from && frame <= state_at))
        return FALSE;
    if (reason == STATE_PLAY) {
        if (repaired_at && frame >= repaired_at)
            reason = STATE_REPAIR;
        else if (base == state_from ? frame < state_at + STATE_EVERY : frame < base + STATE_FIRST)
            return FALSE;
    }
    double start = pacing_now_ms();
    uint8_t *data;
    uint32_t size;
    if (!state_build(frame, reason, h->states[i][WORD_LEVEL], h->hashes[i], &data, &size))
        return FALSE;
    state_from = base;
    state_at = frame;
    repaired_at = 0;
    post(PODP_STATE, data, size);
    double took = pacing_now_ms() - start;
    if (took > state_ms)
        state_ms = took;
    if (trace)
        fprintf(stderr, "Podrace PC: replay state frame=%u base=%u reason=%u bytes=%u ms=%.2f\n",
                frame, base, reason, size, took);
    return TRUE;
}

void replay_confirm(const ReplayHistory *h) {
    if (!active)
        return;
    unsigned limit = h->confirmed < h->cursor ? h->confirmed : h->cursor;
    while (last < limit) {
        unsigned i = ++last % h->length;
        push(last, h->used[i], h->hashes[i], h->states[i], h->times[i]);
    }
    if (limit)
        sample_splits(limit);
    keep_state(h, STATE_PLAY);
}

void replay_leave(const ReplayHistory *h) {
    if (active)
        keep_state(h, STATE_LEAVING);
}

// --- What happened -------------------------------------------------------------------------------

void replay_event(unsigned kind, unsigned seat, unsigned mismatch, unsigned at, unsigned through,
                  uint32_t cause) {
    if (!active)
        return;
    if (kind == REPLAY_REPAIRED)
        repaired_at = at;
    post_words(PODP_DESYNC, (uint32_t[]){kind, seat, mismatch, at, through, cause}, 6);
}

void replay_note(unsigned kind, unsigned frame) {
    if (active)
        post_words(PODP_EVENT, (uint32_t[]){kind, frame, elapsed(pacing_now_ms())}, EVENT_WORDS);
}

void replay_room(unsigned frame, BOOL reseeded) {
    if (!active)
        return;
    uint32_t words[ROOM_WORDS] = {frame, elapsed(pacing_now_ms()), reseeded ? ROOM_RESEEDED : 0};
    for (unsigned i = 0; i < ROOM_SEEDS; ++i)
        words[3 + i] = *(uint32_t *)replay_seeds[i];
    post_words(PODP_ROOM, words, ROOM_WORDS);
    replay_note(EVENT_ROOM_BUILT, frame);
}

// --- Playing alone -------------------------------------------------------------------------------

static PadWord alone_pads[ALONE][2];
static uint32_t alone_hashes[ALONE], alone_states[ALONE][STATE_WORDS];
static double alone_times[ALONE];
static unsigned cursor, quit_at; // Quitting is for pair.py.
static const int *step_flag;
static BOOL saving;

static ReplayHistory alone_history(void) {
    return (ReplayHistory){cursor, cursor, ALONE, alone_pads, alone_hashes, alone_states, alone_times};
}

static void end_saving(void) {
    if (!saving)
        return;
    ReplayHistory h = alone_history();
    keep_state(&h, STATE_LEAVING);
    snapshot_reset();
    saving = FALSE;
}

void replay_record_flag(const int *flag) { step_flag = flag; }
void replay_record_leave(void) {
    if (active && alone)
        end_saving();
}
BOOL replay_recording(void) { return active; }
BOOL replay_recording_alone(void) { return active && alone; }
unsigned replay_recorded(void) { return cursor; }

void replay_record_step(PadWord pads[2]) {
    if (!active || !alone)
        return;
    if (!snapshot_allowed(step_flag))
        end_saving(); // Before this step counts: its state isn't one to go back to.
    unsigned i = ++cursor % ALONE;
    alone_hashes[i] = game_state(alone_states[i]);
    alone_times[i] = pacing_now_ms();
    if (snapshot_allowed(step_flag))
        saving = snapshot_save(cursor, *step_flag);
    tour_step(cursor);
    tour_script(cursor, &pads[0]);
    memcpy(alone_pads[i], pads, sizeof(alone_pads[i]));
    ReplayHistory h = alone_history();
    replay_confirm(&h);
    if (trace && cursor % 60 == 0) {
        fprintf(stderr, "PC solo frame=%u hash=%08x\n", cursor, alone_hashes[i]);
        fflush(stderr);
    }
    if (cursor == quit_at)
        PostMessageA(*(HWND *)0x3014d4c, WM_CLOSE, 0, 0); // What the menu's Quit sends.
}

// --- Starting and stopping -----------------------------------------------------------------------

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

static BOOL open_file(const WCHAR *path) {
    file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER size, end = {0};
    if (file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &size))
        return FALSE;
    uint8_t head[PODP_HEADER_SIZE] = {'P', 'O', 'D', 'P', PODP_VERSION}, sum[PODP_CHUNK_TAIL];
    if (!size.QuadPart) {
        crc = podp_crc(0, head, sizeof(head));
        return write_all(head, sizeof(head));
    }
    // The launcher began it. Its last chunk's checksum is where ours carries on from.
    uint8_t found[PODP_HEADER_SIZE];
    DWORD got;
    if (!ReadFile(file, found, sizeof(found), &got, NULL) || got != sizeof(found) ||
        memcmp(found, head, sizeof(head)))
        return FALSE;
    crc = podp_crc(0, head, sizeof(head));
    if (size.QuadPart == PODP_HEADER_SIZE)
        return TRUE;
    end.QuadPart = -PODP_CHUNK_TAIL;
    if (!SetFilePointerEx(file, end, NULL, FILE_END) ||
        !ReadFile(file, sum, sizeof(sum), &got, NULL) || got != sizeof(sum))
        return FALSE;
    crc = get_u32(sum);
    return TRUE;
}

BOOL replay_record(const WCHAR *path, BOOL by_itself) {
    trace = GetEnvironmentVariableW(L"PODRACE_PC_TRACE", NULL, 0) != 0;
    alone = by_itself;
    char every[16] = {0};
    if (GetEnvironmentVariableA("PODRACE_PC_HASH_EVERY", every, sizeof(every))) {
        unsigned parsed = (unsigned)strtoul(every, NULL, 10);
        if (parsed >= 1 && parsed <= 600)
            hash_every = parsed;
    }
    if (GetEnvironmentVariableA("PODRACE_PC_TEST_QUIT", every, sizeof(every)))
        quit_at = (unsigned)strtoul(every, NULL, 10);
    began = pacing_now_ms();
    if (!open_file(path) || !(wake = CreateEventW(NULL, FALSE, FALSE, NULL)) ||
        !(thread = CreateThread(NULL, 64 * 1024, writer, NULL, 0, NULL))) {
        fprintf(stderr, "Podrace PC: could not record to the replay file (%lu)\n", GetLastError());
        fflush(stderr);
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        return FALSE;
    }
    SetThreadPriority(thread, THREAD_PRIORITY_BELOW_NORMAL);
    splits_init(&room_splits);
    hook_exit_process();
    active = TRUE;
    if (alone)
        tour_init();
    if (trace)
        fprintf(stderr, "Podrace PC: recording replay (hash every %u frames)\n", hash_every);
    fflush(stderr);
    return TRUE;
}

void replay_close(void) {
    if (!active)
        return;
    if (atomic_exchange(&closed, 1)) { // Another thread is ending the game too, and may be first.
        WaitForSingleObject(thread, 2000);
        return;
    }
    splits_finish(&room_splits, last);
    uint8_t *room_data = NULL;
    uint32_t room_size = splits_encode(&room_splits, &room_data);
    if (room_size && room_data)
        post(PODP_ROOMS, room_data, room_size);
    splits_free(&room_splits);
    post_end_saves();
    atomic_store(&stopping, 1);
    SetEvent(wake);
    WaitForSingleObject(thread, 2000);
    active = FALSE;
    if (trace && state_ms > 0)
        fprintf(stderr, "Podrace PC: replay states took up to %.2f ms\n", state_ms);
}
