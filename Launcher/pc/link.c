// SPDX-License-Identifier: GPL-2.0-or-later
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#include <stdio.h>
#include "link.h"
#include "snapshot.h"
#include "effects.h"
#include "lockstep.h"
#include "pacing.h"
#include "stun.h"

enum { MAX_CANDIDATES = 32, TIMEOUT_MS = 30000 };
static SOCKET sock;
static HANDLE changed, transmit;
static CRITICAL_SECTION lock;
static Packet local = {.magic = 0x32435050}, peer;
static char run[17], me[17], other[17];
static unsigned seat, requested;
static uint32_t token[2];
static SOCKADDR_IN candidates[MAX_CANDIDATES], endpoint;
static unsigned count;
static BYTE binding[20] = {0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42};
static BOOL trace;
static double arrived;

static void finish(const char *error) {
    if (error)
        fprintf(stderr, "Podrace PC: %s\n", error);
    TerminateProcess(GetCurrentProcess(), error ? 2 : 0);
}

static void line(const char *text) {
    DWORD written;
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, strlen(text), &written, NULL) ||
        written != strlen(text))
        finish("Launcher pipe closed");
}

static void offer(uint32_t address, unsigned port) {
    char message[180];
    snprintf(message, sizeof(message),
             "lk {\"signal\":\"pc1 %s %s %s %08x%08x %08x %u\"}\n",
             run, me, other, token[0], token[1], (unsigned)ntohl(address), port);
    line(message);
}

static void candidate(const char *message) {
    char session[17], from[17], to[17], quote, brace, extra;
    unsigned key[2], address, port;
    if (sscanf(message, "lk { \"signal\" : \"pc1 %16[0-9a-f] %16[0-9a-f] %16[0-9a-f] "
                        "%8x%8x %8x %5u%c %c %c",
               session, from, to, &key[0], &key[1], &address, &port, &quote, &brace, &extra) != 9 ||
        quote != '"' || brace != '}' ||
        strcmp(session, run) || strcmp(from, other) || strcmp(to, me) ||
        !address || address >= 0xe0000000u || !port || port > 65535)
        return;
    SOCKADDR_IN addr = {.sin_family = AF_INET, .sin_port = htons(port)};
    addr.sin_addr.s_addr = htonl(address);
    EnterCriticalSection(&lock);
    if (!count)
        memcpy(local.token, key, sizeof(key));
    if (count < MAX_CANDIDATES && !memcmp(local.token, key, sizeof(key))) {
        candidates[count++] = addr;
        SetEvent(transmit);
    }
    LeaveCriticalSection(&lock);
}

static DWORD WINAPI commands(void *unused) {
    (void)unused;
    char buffer[512], chunk[512];
    DWORD size;
    unsigned used = 0;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), chunk, sizeof(chunk), &size, NULL) && size) {
        for (DWORD i = 0; i < size; ++i) {
            if (chunk[i] != '\n') {
                if (used < sizeof(buffer) - 1)
                    buffer[used++] = chunk[i];
                continue;
            }
            buffer[used] = 0;
            char quote;
            if (sscanf(buffer, "lk { \"stop\" : %c", &quote) == 1 && quote == '"')
                finish(NULL);
            candidate(buffer);
            used = 0;
        }
    }
    finish(NULL);
    return 0;
}

static BOOL start_thread(LPTHREAD_START_ROUTINE entry) {
    HANDLE thread = CreateThread(NULL, 0, entry, NULL, 0, NULL);
    if (!thread)
        return FALSE;
    CloseHandle(thread);
    return TRUE;
}

// DNS and STUN failure must not hold up a LAN game. Use the game socket so
// the observed port is the same one that sends the punches.
static DWORD WINAPI stun(void *unused) {
    (void)unused;
    ADDRINFOA hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *server;
    if (!getaddrinfo("stun.cloudflare.com", "3478", &hints, &server)) {
        for (unsigned n = 0; n < 3; ++n) {
            sendto(sock, (char *)binding, sizeof(binding), 0, server->ai_addr, server->ai_addrlen);
            Sleep(500 << n);
        }
        freeaddrinfo(server);
    }
    return 0;
}

static BOOL open_socket(void) {
    WSADATA data;
    SOCKADDR_IN addr = {.sin_family = AF_INET};
    int length = sizeof(addr);
    if (WSAStartup(MAKEWORD(2, 2), &data) ||
        BCryptGenRandom(NULL, (BYTE *)token, sizeof(token), BCRYPT_USE_SYSTEM_PREFERRED_RNG) ||
        BCryptGenRandom(NULL, binding + 8, 12, BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        return FALSE;
    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET || bind(sock, (SOCKADDR *)&addr, length) ||
        getsockname(sock, (SOCKADDR *)&addr, &length))
        return FALSE;
    ULONG size = 0;
    if (GetIpAddrTable(NULL, &size, FALSE) == ERROR_INSUFFICIENT_BUFFER) {
        MIB_IPADDRTABLE *table = malloc(size);
        if (table && !GetIpAddrTable(table, &size, FALSE))
            for (DWORD i = 0; i < table->dwNumEntries; ++i)
                if (table->table[i].dwAddr)
                    offer(table->table[i].dwAddr, ntohs(addr.sin_port));
        free(table);
    }
    return start_thread(commands) && start_thread(stun);
}

static void send_packet(const SOCKADDR_IN *address) {
    sendto(sock, (char *)&local, sizeof(local), 0, (const SOCKADDR *)address, sizeof(*address));
}

// Only the network worker touches the endpoint. Accept the observed source
// (NAT may have rewritten it) once it proves a return path with an echo.
static int receive(DWORD now) {
    union { Packet packet; BYTE bytes[1024]; } data;
    SOCKADDR_IN addr;
    int len = sizeof(addr);
    int n = recvfrom(sock, (char *)&data, sizeof(data), 0, (SOCKADDR *)&addr, &len);
    if (n <= 0)
        return 0;
    uint32_t ip;
    uint16_t port;
    static BOOL mapped;
    if (!mapped && mapped_address(binding, data.bytes, n, &ip, &port)) {
        offer(ip, port);
        if (trace)
            fprintf(stderr, "PC offered server-reflexive address\n");
        mapped = TRUE;
    }
    Packet *p = &data.packet;
    if (n != sizeof(*p) || !count || !accept_packet(p, &local, &peer, token))
        return 0;
    if (endpoint.sin_port && (addr.sin_port != endpoint.sin_port ||
                              addr.sin_addr.s_addr != endpoint.sin_addr.s_addr))
        return 0;
    local.echo = p->sent;
    local.sent = now;
    // Only the host nominates a path. Otherwise simultaneous replies from
    // LAN and public addresses can leave the peers locked to different pairs.
    if (!local.delay && (!seat || p->delay) && p->echo && now - p->echo < TIMEOUT_MS) {
        endpoint = addr;
        local.delay = !requested && local.rollback && p->rollback ? 1 :
                      choose_delay(requested, now - p->echo);
        char message[128];
        snprintf(message, sizeof(message),
                 "lk {\"status\":\"playing\",\"detail\":\"%u frame delay, %lu ms RTT\"}\n",
                 local.delay, now - p->echo);
        line(message);
    }
    if (!p->delay || !local.delay || !peer.delay)
        send_packet(&addr);
    if (!local.delay)
        local.echo = 0; // Don't echo this address's timestamp on other paths.
    if (p->last > peer.last)
        arrived = pacing_now_ms();
    peer = *p;
    SetEvent(changed);
    return 1;
}

static DWORD WINAPI network(void *unused) {
    (void)unused;
    if (!open_socket()) {
        finish("Could not open UDP socket");
        return 1;
    }
    HANDLE events[] = {transmit, WSACreateEvent()};
    if (!events[1] || WSAEventSelect(sock, events[1], FD_READ)) {
        finish("Could not start UDP link");
        return 1;
    }
    DWORD seen = GetTickCount(), sent = 0;
    for (;;) {
        DWORD event = WaitForMultipleObjects(2, events, FALSE, 40);
        DWORD now = GetTickCount();
        EnterCriticalSection(&lock);
        if (event == WAIT_OBJECT_0 + 1) {
            WSANETWORKEVENTS pending;
            WSAEnumNetworkEvents(sock, events[1], &pending);
            if (receive(now))
                seen = now;
        }
        // Resend even if the game is blocked on input or loading a level.
        if (event == WAIT_OBJECT_0 || now - sent >= 40) {
            sent = local.sent = now;
            if (endpoint.sin_port)
                send_packet(&endpoint);
            else
                for (unsigned i = 0; i < count; ++i)
                    send_packet(&candidates[i]);
        }
        LeaveCriticalSection(&lock);
        if (event == WAIT_FAILED || now - seen >= TIMEOUT_MS)
            finish("Peer timed out");
    }
}

static BOOL identifier(const char *name, char value[17]) {
    return GetEnvironmentVariableA(name, value, 17) == 16 &&
           strspn(value, "0123456789abcdef") == 16;
}

BOOL link_start(void) {
    char s[2], d[2];
    if (!identifier("PODRACE_PC_RUN", run) || !identifier("PODRACE_PC_ME", me) ||
        !identifier("PODRACE_PC_PEER", other) || !strcmp(me, other) ||
        GetEnvironmentVariableA("PODRACE_PC_SEAT", s, sizeof(s)) != 1 ||
        GetEnvironmentVariableA("PODRACE_PC_DELAY", d, sizeof(d)) != 1 ||
        s[0] < '0' || s[0] > '1' || d[0] < '0' || d[0] > '6')
        return FALSE;
    char option[3];
    local.rollback = !(GetEnvironmentVariableA("PODRACE_PC_ROLLBACK", option, sizeof(option)) == 1 &&
                       option[0] == '0');
    seat = s[0] - '0';
    requested = d[0] - '0';
    memcpy(local.run, run, sizeof(local.run));
    trace = GetEnvironmentVariableA("PODRACE_PC_TRACE", NULL, 0) != 0;
    InitializeCriticalSection(&lock);
    changed = CreateEventW(NULL, FALSE, FALSE, NULL);
    transmit = CreateEventW(NULL, FALSE, FALSE, NULL);
    return changed && transmit && start_thread(network);
}

// Hash only game values, never allocation addresses, device data or padding.
// JP Action_SnapToPosition writes the world vector at player + 0x68.
typedef struct {
    uint32_t level, cutscene, menu, paused, game_seed, nu_seed;
    struct {
        uint32_t flags, action, health;
        float position[3];
    } player[2];
} GameState;
static GameState states[HISTORY];

static uint32_t state_hash(unsigned frame) {
    BYTE *level = *(BYTE **)0x7731fc;
    int id = level ? *(int *)(level + 0x198) : -1;
    GameState state = {
        .level = id,
        .cutscene = *(DWORD *)0x32a02e8,
        .menu = *(DWORD *)0x77b248,
        .paused = *(DWORD *)0x78b348,
        .game_seed = *(DWORD *)0x76b024,
        .nu_seed = *(DWORD *)0x2c1b588,
    };
    _Static_assert(sizeof(state) == 18 * 4, "State hash must not include padding");
    for (unsigned i = 0; i < 2; ++i) {
        BYTE *player = ((BYTE **)0x78b2b4)[i];
        if (level && player) {
            state.player[i].flags = *(DWORD *)(player + 0x204);
            state.player[i].action = *(DWORD *)(player + 0xf14);
            state.player[i].health = 0x10000 | *(WORD *)(player + 0x1070);
            memcpy(state.player[i].position, player + 0x68, sizeof(state.player[i].position));
        }
    }
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < sizeof(state); ++i)
        hash = (hash ^ ((BYTE *)&state)[i]) * 16777619u;
    if (trace)
        states[frame % HISTORY] = state;
    return hash;
}

static void report_state(unsigned frame, uint32_t hash) {
    if (trace && frame % 30 == 1) {
        GameState state = states[frame % HISTORY];
        fprintf(stderr, "PC state %u %08x level=%d cut=%u menu=%u rng=%x,%x", frame, hash,
                (int)state.level, state.cutscene, state.menu, state.game_seed, state.nu_seed);
        for (unsigned i = 0; i < 2; ++i) {
            const float *pos = state.player[i].position;
            if (state.player[i].health)
                fprintf(stderr, " p%u=%.3f,%.3f,%.3f", i + 1, pos[0], pos[1], pos[2]);
        }
        fprintf(stderr, "\n");
    }
}

static WORD scripted(unsigned frame, WORD mask) {
    static FILE *file;
    static unsigned next, value, current;
    if (frame == 1 && getenv("PODRACE_PC_SCRIPT")) {
        file = fopen(getenv("PODRACE_PC_SCRIPT"), "r");
        if (!file)
            finish("Cannot open input script");
    }
    if (!file)
        return mask;
    while (next <= frame) {
        current = value;
        int fields = fscanf(file, "%u %x", &next, &value);
        if (fields == EOF) {
            next = UINT32_MAX;
            break;
        }
        if (fields != 2 || value >= 512)
            finish("Invalid input script");
    }
    return current;
}

// The retail loop is the advance callback. A rewind returns through exactly
// the same Update, draw, swap and next-frame prologue as the first pass.
// live counts pad submissions, cursor counts steps actually executed.
// confirmed counts actual pads consumed. Packet.confirmed is the last
// publishable start-of-step hash, so it can be one frame further ahead.
// first is zero outside a reversible stretch of gameplay.
static unsigned live, cursor, confirmed, first, depth, corrected, replayed, tested;
static BOOL verifying, desync, retry, tour, fallback;
static int *step_flag;
static WORD used[HISTORY][2];
static uint32_t hashes[HISTORY];
static LONGLONG replay_start, replay_ticks;
static Packet remote;
static double sampled_at[HISTORY];

// The picture being presented can be several frames behind the newest pad.
// Include both negotiated input delay and time awaiting confirmation.
double link_sample_ms(unsigned frame) {
    return frame > local.delay ? sampled_at[(frame - local.delay) % HISTORY] : 0;
}

BOOL link_predicting(void) { return local.rollback && !fallback && !desync; }
BOOL link_replaying(void) { return cursor < live; }
unsigned link_current(void) { return cursor; }
BOOL link_verifying(void) { return verifying; }
void link_fallback(void) {
    if (!fallback)
        fprintf(stderr, "PC rollback switching to lockstep\n");
    fallback = TRUE;
}

unsigned link_confirmed(void) {
    unsigned frame = confirmed;
    if (frame < cursor && !link_replaying()) {
        EnterCriticalSection(&lock);
        // Spend only spare time before the next pad read on a fresher
        // confirmed picture. Otherwise an arrival just after Present costs
        // an extra refresh. Never wait on an intermediate replay or a hitch.
        double start = sampled_at[cursor % HISTORY];
        while (!ready(&peer, cursor) && arrived < start - 2 && !pacing_catching_up()) {
            double remaining = start + 14 - pacing_now_ms();
            if (remaining < 1)
                break;
            LeaveCriticalSection(&lock);
            WaitForSingleObject(changed, (DWORD)remaining);
            EnterCriticalSection(&lock);
        }
        while (frame < cursor && ready(&peer, frame + 1) &&
               used[(frame + 1) % HISTORY][1 - seat] == delayed(&peer, frame + 1))
            ++frame;
        LeaveCriticalSection(&lock);
    }
    return frame;
}

static LONGLONG timestamp(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// A level request, a mode change, a cutscene chunk or a menu can replace
// the arena or issue an irreversible operation. Settle before leaving Update.
static BOOL playing(void) {
    return step_flag && *(DWORD *)0x78b2b4 && !*(DWORD *)0x32a02e8 && !*(DWORD *)0x77b248 &&
           !*(DWORD *)0x78b348 && *(int *)0x772438 == -1 && *(int *)0x76b028 == -1 &&
           *(int *)0x3295bd0 == -1 && *(int *)0x769704 == -1 && !*(DWORD *)0x2f53ccc &&
           !*(DWORD *)0x79cb8c && *(float *)0x7732d0 < 0;
}

static void wait_packet(void) {
    // Network waits do not create hitch catch-up debt.
    double wait_start = pacing_now_ms();
    LeaveCriticalSection(&lock);
    WaitForSingleObject(changed, INFINITE);
    EnterCriticalSection(&lock);
    pacing_shift_clock(pacing_now_ms() - wait_start);
}

static void rewind_to(unsigned frame) {
    replay_start = timestamp();
    snapshot_load(frame, step_flag);
    cursor = frame;
}

static void wait_inputs(void) {
    EnterCriticalSection(&lock);
    while (!ready(&peer, live))
        wait_packet();
    remote = peer;
    LeaveCriticalSection(&lock);
}

static unsigned publish(void) {
    unsigned mismatch = 0;
    EnterCriticalSection(&lock);
    while (local.confirmed < live && local.confirmed <= confirmed) {
        unsigned f = ++local.confirmed;
        local.hash[f % HISTORY] = hashes[f % HISTORY];
        report_state(f, local.hash[f % HISTORY]);
    }
    while (local.checked < local.confirmed && local.checked < peer.confirmed) {
        unsigned f = ++local.checked;
        uint32_t ours = local.hash[f % HISTORY], theirs = peer.hash[f % HISTORY];
        if (!desync && ours != theirs) {
            fprintf(stderr, "PC desync frame %u local=%08x peer=%08x\n", f, ours, theirs);
            desync = TRUE;
            mismatch = f;
        }
        if (trace && !(f % 60))
            fprintf(stderr, "PC checked %u desync=%d\n", f, desync);
    }
    SetEvent(transmit);
    LeaveCriticalSection(&lock);
    return mismatch;
}

static void end_history(void) {
    snapshot_reset();
    first = 0;
}

static void advance(WORD pads[2], BOOL save) {
    if (save && step_flag) {
        if (!first)
            first = cursor;
        if (!snapshot_save(cursor, *step_flag)) {
            // Even under memory pressure, finish any outstanding predictions
            // with actual inputs and keep playing this room in lockstep.
            link_fallback();
            verifying = FALSE;
            wait_inputs();
            if (confirmed + 1 < cursor)
                rewind_to(confirmed + 1);
            end_history();
        }
    }
    unsigned i = cursor % HISTORY;
    if (!verifying) {
        used[i][seat] = delayed(&local, cursor);
        used[i][1 - seat] = predict(&remote, cursor);
    }
    memcpy(pads, used[i], sizeof(used[i]));
    effects_begin(cursor, cursor > confirmed || link_replaying());
}

static void resolve(WORD pads[2], BOOL allow) {
    EnterCriticalSection(&lock);
    while (!ready(&peer, live) && (!allow || live > peer.last + peer.delay + WINDOW))
        wait_packet();
    remote = peer;
    LeaveCriticalSection(&lock);
    // Only a contiguous prefix of final inputs may commit. Rebuild the
    // abandoned future from the very first incorrect prediction.
    while (confirmed + 1 < live && ready(&remote, confirmed + 1)) {
        unsigned f = confirmed + 1;
        if (used[f % HISTORY][1 - seat] != delayed(&remote, f)) {
            if (trace)
                fprintf(stderr, "PC correction %u depth=%u\n", f, live - f);
            ++corrected;
            rewind_to(f);
            advance(pads, TRUE);
            return;
        }
        effects_commit(++confirmed);
    }
    if (ready(&remote, live))
        confirmed = live;
    unsigned mismatch = publish();
    if (mismatch) {
        // Rebuild from the last agreed start-of-step using only real pads.
        // Never restart a room or import process memory from the peer. If
        // the mismatch predates this room, keep the local progress intact.
        wait_inputs();
        if (first && step_flag && mismatch > first && snapshot_has(mismatch - 1))
            rewind_to(mismatch - 1);
        allow = FALSE;
    }
    if (!allow)
        end_history();
    advance(pads, allow);
}

void link_frame(WORD pads[2]) {
    if (link_replaying()) {
        ++replayed;
        ++cursor;
        uint32_t hash = state_hash(cursor);
        if (verifying) {
            if (hash != hashes[cursor % HISTORY]) {
                fprintf(stderr, "PC desync sync frame %u old=%08x replay=%08x\n", cursor,
                        hashes[cursor % HISTORY], hash);
                finish("Sync test failed");
            }
            ++tested;
        } else {
            hashes[cursor % HISTORY] = hash;
        }
        if (cursor < live) {
            advance(pads, first != 0);
            return;
        }
        replay_ticks += timestamp() - replay_start;
        if (verifying && trace && !(live % 30))
            fprintf(stderr, "PC sync level=%d k=%u through=%u\n", *(int *)0x772434, depth, live);
        verifying = FALSE;
    } else {
        cursor = ++live;
        if (live == 1) {
            const char *k = getenv("PODRACE_PC_SYNCTEST");
            depth = k ? atoi(k) : 0;
            tour = getenv("PODRACE_PC_SCRIPT") && getenv("PODRACE_PC_TOUR") &&
                   !strcmp(getenv("PODRACE_PC_TOUR"), "1");
            if (depth > WINDOW)
                finish("Invalid sync test depth");
        }
        sampled_at[live % HISTORY] = pacing_now_ms();
        WORD mask = scripted(live, pads[seat]);
        hashes[live % HISTORY] = state_hash(live);
        EnterCriticalSection(&lock);
        while (!local.delay || !peer.delay || live - peer.checked >= HISTORY)
            wait_packet();
        local.last = live;
        local.observed = peer.last;
        // Avoid making one seat absorb the entire RTT after a load. Nudge
        // the faster clock toward the slower one with a one-frame deadband.
        if (link_predicting() && peer.rollback && playing() && lead(&local, &peer) > 1)
            pacing_shift_clock(1.0);
        local.input[live % HISTORY] = mask;
        SetEvent(transmit);
        remote = peer;
        LeaveCriticalSection(&lock);
        if (trace && !(live % 60)) {
            fprintf(stderr, "PC rollback frame=%u corrected=%u tested=%u\n", live, corrected,
                    tested);
            snapshot_report(replayed, replay_ticks);
        }
        if (depth && first && live - first >= depth && playing()) {
            verifying = TRUE;
            rewind_to(live - depth);
            advance(pads, TRUE);
            return;
        }
    }
    resolve(pads, link_predicting() && remote.rollback && playing());
}

BOOL link_retry(void) {
    if (verifying)
        return TRUE;
    if (cursor > confirmed && !ready(&remote, cursor)) {
        // Update can retry from its start before it returns to the renderer.
        if (step_flag)
            retry = TRUE;
        return TRUE;
    }
    if (first) {
        // An irreversible operation ends the current snapshot history.
        end_history();
    }
    return retry;
}

void link_step(int *flag) {
    step_flag = flag;
    retry = FALSE;
}

BOOL link_settle(WORD pads[2]) {
    // Test-only doors. Ask the same outer loop as a story door to load
    // the room, with no save-file edits, intro movie or unlock requirement.
    if (tour && !verifying && (cursor == 1650 || cursor == 3750)) {
        *(int *)0x772438 = cursor == 1650 ? 2 : 8;
        *(float *)0x7732d0 = 1;
    }
    if (!first || verifying || (playing() && !retry) || (ready(&remote, cursor) && !retry))
        return FALSE;
    EnterCriticalSection(&lock);
    while (!ready(&peer, cursor))
        wait_packet();
    remote = peer;
    LeaveCriticalSection(&lock);
    unsigned f = confirmed + 1;
    while (f < cursor && used[f % HISTORY][1 - seat] == delayed(&remote, f)) {
        effects_commit(f);
        confirmed = f++;
    }
    rewind_to(f);
    retry = FALSE;
    if (cursor == live)
        confirmed = live;
    advance(pads, TRUE);
    return TRUE;
}
