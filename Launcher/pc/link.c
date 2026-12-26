// SPDX-License-Identifier: GPL-2.0-or-later
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#include <stdio.h>
#include "link.h"
#include "audit.h"
#include "connect.h"
#include "cost.h"
#include "snapshot.h"
#include "effects.h"
#include "lockstep.h"
#include "mods.h"
#include "pacing.h"
#include "repair.h"
#include "replay.h"
#include "smooth.h"
#include "stats.h"
#include "stun.h"
#include "tour.h"

enum {
    MAX_CANDIDATES = 32,
    MAX_MAPPED = 8,
    DEFAULT_TIMEOUT_MS = 30000,
    MIN_TIMEOUT_MS = 3000,
    MAX_TIMEOUT_MS = 120000,
    RECONNECT_AFTER_MS = 1500,
    STUN_RETRY_MS = 5000,
    AGREE_MS = 5000,
};
static SOCKET sock;
static HANDLE changed, transmit;
static CRITICAL_SECTION lock;
static Packet local = {.magic = PACKET_MAGIC}, peer;
static char run[17], me[17], other[17];
static unsigned seat, requested;
static uint32_t token[2], next_path_id;
static SOCKADDR_IN candidates[MAX_CANDIDATES], endpoint;
static unsigned count;
static BOOL has_peer_token, reconnecting, stun_running, stun_mapped;
// Before the first link, for saying why there isn't one.
static BOOL heard_peer, peer_answered;
static Address mapped[MAX_MAPPED];
static unsigned mapped_count, stun_round;
// The other launcher may still be creating its Wine prefix, or waiting for
// the first Windows Firewall prompt. Use the normal drop limit once linked.
static DWORD startup_timeout_ms = MAX_TIMEOUT_MS;
static DWORD timeout_ms = DEFAULT_TIMEOUT_MS, probe_start, last_reprobe;
static BYTE binding[20] = {0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42};
static BOOL trace;
static unsigned test_desync; // Testing only: PODRACE_PC_TEST_DESYNC=frame sends a wrong hash.
static unsigned test_drift;  // Testing only: PODRACE_PC_TEST_DRIFT=frame changes every audited part from there.
// Round trip to the partner, the lowest sample in each half second so the
// time a packet waits for the other side's next send drops out. -1 until known.
static volatile LONG ping_ms = -1;
static DWORD ping_window_start, ping_window_min;

// The network thread's clock in whole milliseconds. QueryPerformanceCounter, not
// GetTickCount, whose 15.6 ms steps would swamp a LAN round trip. Never 0, which
// means "no echo yet" in a packet. Only this side reads its own stamps back.
static DWORD clock_ms(void) {
    return (DWORD)pacing_now_ms() + 1;
}

static void record_ping(DWORD now, DWORD sample) {
    if (!ping_window_start || sample < ping_window_min)
        ping_window_min = sample;
    if (!ping_window_start)
        ping_window_start = now;
    if (now - ping_window_start >= 500) {
        InterlockedExchange(&ping_ms, (LONG)ping_window_min);
        stats_record_rtt((double)ping_window_min);
        ping_window_start = now;
        ping_window_min = sample;
    }
}

int link_ping_ms(void) {
    return (int)InterlockedCompareExchange(&ping_ms, 0, 0);
}

static void finish(const char *error) {
    replay_close();
    stats_finish(error ? error : "stop");
    if (error) {
        fprintf(stderr, "Podrace PC: %s\n", error);
        fflush(stderr);
    }
    TerminateProcess(GetCurrentProcess(), error ? 2 : 0);
}

static void status_line(const char *status, const char *detail) {
    char message[512];
    snprintf(message, sizeof(message), "lk {\"status\":\"%s\",\"detail\":\"%s\"}\n", status, detail);
    DWORD written;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), message, (DWORD)strlen(message), &written, NULL);
}

static void timeout_end(const char *detail) {
    replay_close();
    stats_finish(detail);
    status_line("ended", detail);
    fprintf(stderr, "Podrace PC: %s\n", detail);
    fflush(stderr);
    // Exit code 3 tells runner.c that the DLL already emitted its ended status.
    TerminateProcess(GetCurrentProcess(), 3);
}

void link_reset(void) { timeout_end("reset"); }

static void line(const char *text) {
    DWORD written;
    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, (DWORD)strlen(text), &written, NULL) ||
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

static void add_candidate(SOCKADDR_IN addr) {
    if (!addr.sin_port || !addr.sin_addr.s_addr)
        return;
    uint32_t host = ntohl(addr.sin_addr.s_addr);
    if (!host || host >= 0xe0000000u)
        return;
    for (unsigned i = 0; i < count; ++i) {
        if (candidates[i].sin_addr.s_addr == addr.sin_addr.s_addr &&
            candidates[i].sin_port == addr.sin_port)
            return;
    }
    if (count < MAX_CANDIDATES) {
        candidates[count++] = addr;
    } else {
        // Keep the newest candidates across repeated reconnects / address changes.
        memmove(candidates, candidates + 1, (MAX_CANDIDATES - 1) * sizeof(candidates[0]));
        candidates[MAX_CANDIDATES - 1] = addr;
    }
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
    SOCKADDR_IN addr = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    addr.sin_addr.s_addr = htonl(address);
    EnterCriticalSection(&lock);
    if (!has_peer_token) {
        memcpy(local.token, key, sizeof(key));
        has_peer_token = TRUE;
    }
    if (!memcmp(local.token, key, sizeof(key))) {
        add_candidate(addr);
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
            if (chunk[i] == '\r')
                continue;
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

static void probe_stun_server(const char *host, const char *port, const BYTE request[20]) {
    ADDRINFOA hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *server = NULL;
    if (getaddrinfo(host, port, &hints, &server) || !server)
        return;
    for (unsigned n = 0; n < 2; ++n) {
        EnterCriticalSection(&lock);
        BOOL done = stun_mapped;
        LeaveCriticalSection(&lock);
        if (done)
            break;
        sendto(sock, (const char *)request, 20, 0, server->ai_addr, (int)server->ai_addrlen);
        Sleep(300u << n);
    }
    freeaddrinfo(server);
}

// DNS and STUN failure must not hold up a LAN game. Use the game socket so
// the observed port is the same one that sends the punches. Fall back from
// Cloudflare's STUN server to Google's (as Cantina's nat.rs does). While there is
// no link the next try asks Google's first: a router that gives each server a
// different port can't be reached on the one either saw.
static DWORD WINAPI stun(void *unused) {
    (void)unused;
    static const char *const servers[2][2] = {{"stun.cloudflare.com", "3478"}, {"stun.l.google.com", "19302"}};
    BYTE request[20];
    EnterCriticalSection(&lock);
    memcpy(request, binding, sizeof(request));
    unsigned first = stun_round++ % 2;
    LeaveCriticalSection(&lock);
    probe_stun_server(servers[first][0], servers[first][1], request);
    EnterCriticalSection(&lock);
    BOOL done = stun_mapped;
    LeaveCriticalSection(&lock);
    if (!done)
        probe_stun_server(servers[!first][0], servers[!first][1], request);
    EnterCriticalSection(&lock);
    stun_running = FALSE;
    LeaveCriticalSection(&lock);
    return 0;
}

// Caller holds `lock`.
static void start_stun(void) {
    if (stun_running)
        return;
    if (BCryptGenRandom(NULL, binding + 8, 12, BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        return;
    stun_mapped = FALSE;
    stun_running = TRUE;
    if (!start_thread(stun))
        stun_running = FALSE;
}

static void offer_local_addresses(void) {
    SOCKADDR_IN bound = {0};
    int length = sizeof(bound);
    if (getsockname(sock, (SOCKADDR *)&bound, &length) || !bound.sin_port)
        return;
    ULONG size = 0;
    if (GetIpAddrTable(NULL, &size, FALSE) == ERROR_INSUFFICIENT_BUFFER) {
        MIB_IPADDRTABLE *table = malloc(size);
        if (table && !GetIpAddrTable(table, &size, FALSE))
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                if (table->table[i].wType & (MIB_IPADDR_DELETED | MIB_IPADDR_DISCONNECTED))
                    continue;
                uint32_t host = ntohl(table->table[i].dwAddr);
                if (host && host < 0xe0000000u)
                    offer(table->table[i].dwAddr, ntohs(bound.sin_port));
            }
        free(table);
    }
}

static BOOL open_socket(void) {
    WSADATA data;
    SOCKADDR_IN addr = {.sin_family = AF_INET};
    int length = sizeof(addr);
    if (WSAStartup(MAKEWORD(2, 2), &data) ||
        BCryptGenRandom(NULL, (BYTE *)token, sizeof(token), BCRYPT_USE_SYSTEM_PREFERRED_RNG))
        return FALSE;
    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET)
        return FALSE;
    // On native Windows, ICMP Port Unreachable from probing an unreachable candidate
    // otherwise turns the next recvfrom() into WSAECONNRESET.
    BOOL connreset = FALSE;
    DWORD ignored = 0;
    WSAIoctl(sock, SIO_UDP_CONNRESET, &connreset, sizeof(connreset), NULL, 0, &ignored, NULL, NULL);
    if (bind(sock, (SOCKADDR *)&addr, length) || getsockname(sock, (SOCKADDR *)&addr, &length))
        return FALSE;
    offer_local_addresses();
    if (!start_thread(commands))
        return FALSE;
    EnterCriticalSection(&lock);
    start_stun();
    LeaveCriticalSection(&lock);
    return TRUE;
}

static void send_packet(const SOCKADDR_IN *address) {
    sendto(sock, (char *)&local, sizeof(local), 0, (const SOCKADDR *)address, sizeof(*address));
}

// Caller holds `lock`. Drops the dead path, alerts the launcher, and re-offers
// local and STUN addresses so a peer address change can be punched again.
static void begin_reconnect(DWORD now) {
    if (endpoint.sin_port)
        add_candidate(endpoint);
    endpoint.sin_port = 0;
    endpoint.sin_addr.s_addr = 0;
    probe_start = now;
    last_reprobe = now;
    reconnecting = TRUE;
    local.flags |= PKT_FLAG_RECONNECT;
    InterlockedExchange(&ping_ms, -1);
    ping_window_start = 0;
    if (local.delay) {
        stats_record_reconnect();
        line("lk {\"status\":\"connecting\",\"detail\":\"Reconnecting to peer\"}\n");
        if (trace) {
            fprintf(stderr, "PC link lost; reconnecting\n");
            fflush(stderr);
        }
    }
    offer_local_addresses();
    start_stun();
    SetEvent(transmit);
}

static void set_delay(const Packet *p, DWORD rtt) {
    BOOL rollback = local.rollback && p->rollback;
    local.delay = !requested && rollback ? 1 : choose_delay(requested, rtt);
    local.hold = rollback ? choose_hold(local.delay, rtt) : local.delay;
}

static void add_mapped(uint32_t ip, uint16_t port) {
    for (unsigned i = 0; i < mapped_count; ++i)
        if (mapped[i].ip == ip && mapped[i].port == port)
            return;
    if (mapped_count < MAX_MAPPED)
        mapped[mapped_count++] = (Address){ip, port};
}

// Caller holds `lock`. The log gets counts, never addresses: players post their logs.
static const char *connect_state(void) {
    Address theirs[MAX_CANDIDATES];
    for (unsigned i = 0; i < count; ++i)
        theirs[i] = (Address){ntohl(candidates[i].sin_addr.s_addr), ntohs(candidates[i].sin_port)};
    Attempt attempt = {has_peer_token, heard_peer, peer_answered, mapped, theirs, mapped_count, count};
    fprintf(stderr, "Podrace PC: no link yet: partner's addresses=%u heard=%d answered=%d public addresses=%u "
                    "port varies=%d partner's port varies=%d same network=%d\n",
            count, heard_peer, peer_answered, mapped_count, port_varies(mapped, mapped_count), port_varies(theirs, count),
            same_network(&attempt));
    fflush(stderr);
    return connect_problem(&attempt);
}

// Only the network worker touches the endpoint. Accept the observed source
// (NAT may have rewritten it) once it proves a return path with a fresh echo.
static int receive(DWORD now) {
    union { Packet packet; BYTE bytes[1024]; } data;
    SOCKADDR_IN addr;
    int len = sizeof(addr);
    int n = recvfrom(sock, (char *)&data, sizeof(data), 0, (SOCKADDR *)&addr, &len);
    if (n <= 0) {
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAECONNRESET || err == WSAEMSGSIZE)
                return 0;
        }
        return -1;
    }
    uint32_t ip;
    uint16_t port;
    if (!stun_mapped && mapped_address(binding, data.bytes, n, &ip, &port)) {
        add_mapped(ntohl(ip), port);
        offer(ip, port);
        if (trace) {
            fprintf(stderr, "PC offered server-reflexive address\n");
            fflush(stderr);
        }
        stun_mapped = TRUE;
    }
    if (has_peer_token && endpoint.sin_port && addr.sin_port == endpoint.sin_port &&
        addr.sin_addr.s_addr == endpoint.sin_addr.s_addr && repair_receive(data.bytes, n, token)) {
        SetEvent(changed); // The game may be waiting for it before a load.
        return 0;
    }
    Packet *p = &data.packet;
    if (n != sizeof(*p) || !has_peer_token || !accept_packet(p, &local, &peer, token))
        return 0;
    heard_peer = TRUE;
    peer_answered |= p->echo != 0;
    add_candidate(addr);
    if (endpoint.sin_port && (addr.sin_port != endpoint.sin_port ||
                              addr.sin_addr.s_addr != endpoint.sin_addr.s_addr)) {
        // Ignore packets from other addresses while our path is healthy, unless
        // the guest explicitly signals it lost our current path_id.
        if (!seat && (p->flags & PKT_FLAG_RECONNECT) && p->path_id == local.path_id)
            begin_reconnect(now);
        else
            return 0;
    }
    if (!seat && endpoint.sin_port && (p->flags & PKT_FLAG_RECONNECT) &&
        p->path_id == local.path_id) {
        begin_reconnect(now);
    }
    local.echo = p->sent;
    local.sent = now;
    BOOL was_playing = local.delay != 0;
    // Only the host nominates a path. Otherwise simultaneous replies from
    // LAN and public addresses can leave the peers locked to different pairs.
    if (!endpoint.sin_port) {
        if (!seat) {
            if (fresh_echo(p->echo, probe_start, now, timeout_ms)) {
                endpoint = addr;
                DWORD rtt = now - p->echo;
                if (!local.delay)
                    set_delay(p, rtt);
                local.path_id = ++next_path_id;
                local.flags &= ~PKT_FLAG_RECONNECT;
                reconnecting = FALSE;
                char message[128];
                if (was_playing)
                    snprintf(message, sizeof(message),
                             "lk {\"status\":\"playing\",\"detail\":\"Reconnected (%lu ms RTT)\"}\n",
                             (unsigned long)rtt);
                else
                    snprintf(message, sizeof(message),
                             "lk {\"status\":\"playing\",\"detail\":\"%u frame delay, %lu ms RTT\"}\n",
                             local.delay, (unsigned long)rtt);
                line(message);
                if (trace) {
                    fprintf(stderr, "PC link %s path=%u delay=%u hold=%u rtt=%lu\n",
                            was_playing ? "reconnected" : "connected", local.path_id, local.delay,
                            local.hold, (unsigned long)rtt);
                    fflush(stderr);
                }
            }
        } else if (p->delay && p->path_id > local.path_id) {
            endpoint = addr;
            DWORD rtt = (p->echo && now - p->echo < timeout_ms) ? now - p->echo : 0;
            if (!local.delay) {
                set_delay(p, rtt);
                // The host timed a fresh echo. This one may be a resend that still
                // carries it, so its age would inflate the delay for the whole run.
                if (!requested)
                    local.delay = p->delay;
                if (p->hold >= local.delay)
                    local.hold = p->hold;
            }
            local.path_id = p->path_id;
            local.flags &= ~PKT_FLAG_RECONNECT;
            reconnecting = FALSE;
            char message[128];
            if (was_playing)
                snprintf(message, sizeof(message),
                         "lk {\"status\":\"playing\",\"detail\":\"Reconnected (%lu ms RTT)\"}\n",
                         (unsigned long)rtt);
            else
                snprintf(message, sizeof(message),
                         "lk {\"status\":\"playing\",\"detail\":\"%u frame delay, %lu ms RTT\"}\n",
                         local.delay, (unsigned long)rtt);
            line(message);
            if (trace) {
                fprintf(stderr, "PC link %s path=%u delay=%u hold=%u rtt=%lu\n",
                        was_playing ? "reconnected" : "connected", local.path_id, local.delay,
                        local.hold, (unsigned long)rtt);
                fflush(stderr);
            }
        }
    } else if (seat && p->delay && p->path_id > local.path_id) {
        local.path_id = p->path_id;
    }
    if (!endpoint.sin_port || !p->delay || !local.delay || !peer.delay ||
        p->path_id != local.path_id || (p->flags & PKT_FLAG_RECONNECT))
        send_packet(&addr);
    if (!endpoint.sin_port)
        local.echo = 0; // Don't echo this address's timestamp on other paths.
    else if (p->path_id == local.path_id && p->echo && now - p->echo < timeout_ms)
        record_ping(now, now - p->echo);
    if (local.delay)
        stats_record_delay(local.delay, local.hold, local.rollback && p->rollback);
    stats_record_packet(peer.last, p->last, peer.path_id, p->path_id);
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
    // It only copies and sends; a late pad costs the other player a frame.
    BOOL raised = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    fprintf(stderr, "Podrace PC: scheduling: link priority HIGHEST %s(%lu)\n",
            raised ? "active" : "refused", raised ? 0ul : GetLastError());
    DWORD seen = clock_ms(), sent = 0, explained = seen;
    const char *problem = NULL;
    EnterCriticalSection(&lock);
    probe_start = seen;
    last_reprobe = seen;
    LeaveCriticalSection(&lock);
    for (;;) {
        DWORD event = WaitForMultipleObjects(2, events, FALSE, repair_busy() ? 2 : 40);
        DWORD now = clock_ms();
        EnterCriticalSection(&lock);
        BOOL was_heard = heard_peer;
        if (event == WAIT_OBJECT_0 + 1) {
            WSANETWORKEVENTS pending;
            WSAEnumNetworkEvents(sock, events[1], &pending);
            for (;;) {
                int got = receive(now);
                if (got < 0)
                    break;
                // Until there's a link, packets that only arrive one way don't count as progress.
                if (got > 0 && (local.delay || !was_heard))
                    seen = now;
            }
        }
        BOOL had_link = local.delay != 0;
        if (event == WAIT_FAILED || now - seen >= (had_link ? timeout_ms : startup_timeout_ms)) {
            // The launcher looks for both of these beginnings.
            char detail[400] = "the other player stopped answering";
            if (!had_link)
                snprintf(detail, sizeof(detail), "couldn't connect. %s", connect_state());
            LeaveCriticalSection(&lock);
            timeout_end(detail);
        }
        // Tell the players what looks wrong while they can still fix it.
        if (!had_link && now - explained >= startup_timeout_ms / 6) {
            explained = now;
            const char *reason = connect_state();
            if (reason != problem) {
                char detail[400];
                snprintf(detail, sizeof(detail), "No link yet. %s", problem = reason);
                status_line("connecting", detail);
            }
        }
        if (endpoint.sin_port && !reconnecting && now - seen >= RECONNECT_AFTER_MS) {
            begin_reconnect(now);
        } else if (!endpoint.sin_port && now - last_reprobe >= STUN_RETRY_MS) {
            last_reprobe = now;
            offer_local_addresses();
            start_stun();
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
        // After the pads, and at a rate that leaves room for them.
        uint32_t extra[256];
        for (unsigned size; endpoint.sin_port && (size = repair_poll(extra, pacing_now_ms(), link_ping_ms()));)
            sendto(sock, (char *)extra, size, 0, (SOCKADDR *)&endpoint, sizeof(endpoint));
        LeaveCriticalSection(&lock);
    }
}

static BOOL identifier(const char *name, char value[17]) {
    return GetEnvironmentVariableA(name, value, 17) == 16 &&
           strspn(value, "0123456789abcdef") == 16;
}

static void start_repair(void);

BOOL link_start(void) {
    char s[2], d[2], t[16];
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
    DWORD tlen = GetEnvironmentVariableA("PODRACE_PC_TIMEOUT_MS", t, sizeof(t));
    if (tlen && tlen < sizeof(t)) {
        char *end = NULL;
        unsigned long parsed = strtoul(t, &end, 10);
        if (end && *end == '\0' && parsed >= MIN_TIMEOUT_MS && parsed <= MAX_TIMEOUT_MS)
            startup_timeout_ms = timeout_ms = (DWORD)parsed;
    }
    memcpy(local.run, run, sizeof(local.run));
    trace = GetEnvironmentVariableA("PODRACE_PC_TRACE", NULL, 0) != 0;
    if (GetEnvironmentVariableA("PODRACE_PC_TEST_DESYNC", t, sizeof(t)))
        test_desync = strtoul(t, NULL, 10);
    if (GetEnvironmentVariableA("PODRACE_PC_TEST_DRIFT", t, sizeof(t)))
        test_drift = strtoul(t, NULL, 10);
    InitializeCriticalSection(&lock);
    start_repair();
    changed = CreateEventW(NULL, FALSE, FALSE, NULL);
    transmit = CreateEventW(NULL, FALSE, FALSE, NULL);
    return changed && transmit && start_thread(network);
}

static uint32_t states[HISTORY][STATE_WORDS]; // What each hash covers.

static uint32_t state_hash(unsigned frame) { return game_state(states[frame % HISTORY]); }

static void report_state(unsigned frame, uint32_t hash, BOOL always) {
    if (always || (trace && frame % 30 == 1)) {
        const uint32_t *state = states[frame % HISTORY];
        fprintf(stderr, "PC state %u %08x level=%d cut=%u menu=%u rng=%x,%x", frame, hash,
                (int)state[WORD_LEVEL], state[WORD_CUTSCENE], state[WORD_MENU], state[WORD_FIRST_SEED],
                state[WORD_NU_SEED]);
        for (unsigned i = 0; i < 2; ++i) {
            const uint32_t *player = state + WORD_PLAYERS + i * PLAYER_WORDS;
            float pos[3];
            memcpy(pos, player + PLAYER_POSITION, sizeof(pos));
            if (player[PLAYER_HEALTH])
                fprintf(stderr, " p%u=%.3f,%.3f,%.3f", i + 1, pos[0], pos[1], pos[2]);
        }
        fprintf(stderr, " paused=%u health=%u,%u\n", state[WORD_PAUSED],
                state[WORD_PLAYERS + PLAYER_HEALTH] & 0xffff,
                state[WORD_PLAYERS + PLAYER_WORDS + PLAYER_HEALTH] & 0xffff);
    }
}

// The retail loop is the advance callback. A rewind returns through exactly
// the same Update, draw, swap and next-frame prologue as the first pass.
// live counts pad submissions, cursor counts steps actually executed.
// confirmed counts actual pads consumed. Packet.confirmed is the last
// publishable start-of-step hash, so it can be one frame further ahead.
// first is zero outside a reversible stretch of gameplay.
static unsigned live, cursor, confirmed, first, depth, corrected, replayed, tested, replay_origin;
static unsigned agreed, heard; // The last step held for a load, and the last whose sounds played.
static BOOL verifying, desync, retry, fallback, repaired;
static int *step_flag;
static PadWord used[HISTORY][2];
static uint32_t hashes[HISTORY];
static uint16_t audits[HISTORY];
static double replay_ms;
static Packet remote;
static double sampled_at[HISTORY];
// Which pad each seat consumes on a frame, worked out again on every replay.
static uint32_t indices[HISTORY][2];

// Include the negotiated input delay.
double link_sample_ms(unsigned frame) {
    uint32_t index = indices[frame % HISTORY][seat];
    return index ? sampled_at[index % HISTORY] : 0;
}

BOOL link_desynced(void) { return desync; }

BOOL link_predicting(void) { return local.rollback && !fallback && !desync; }
BOOL link_replaying(void) { return cursor < live || replay_skip_render(); }
int link_seat(void) { return seat; }
unsigned link_current(void) { return cursor; }
void link_fallback(void) {
    if (!fallback)
        fprintf(stderr, "PC rollback switching to lockstep\n");
    fallback = TRUE;
    stats_record_fallback();
}

// Plain gameplay: no menu, cutscene, save, load or room change.
static BOOL gameplay(void) {
    return *(DWORD *)0x78b2b4 && !*(DWORD *)0x32a02e8 && !*(DWORD *)0x77b248 &&
           !*(DWORD *)0x78b348 && *(int *)0x772438 == -1 && *(int *)0x76b028 == -1 &&
           *(int *)0x3295bd0 == -1 && *(int *)0x769704 == -1 && !*(DWORD *)0x2f53ccc &&
           !*(DWORD *)0x79cb8c && *(float *)0x7732d0 < 0;
}

static BOOL playing(void) { return step_flag && gameplay(); }

// Whether the next step can run on predicted inputs and be undone.
static BOOL predictable(void) { return snapshot_undoable(step_flag); }

// Only while playing: loading and cutscenes stream into the same memory. A sync test
// compares one game with itself, so it covers everything that can be predicted.
static uint16_t audit(unsigned frame) {
    if (depth ? !predictable() : !playing())
        return 0;
    if (test_drift && frame - test_drift < AUDIT_GROUPS)
        audit_test_drift(frame);
    return audit_hash(frame);
}

static uint32_t partner_index(unsigned frame) { return indices[frame % HISTORY][1 - seat]; }

// Both seats start a confirmed frame from the same state, so they agree on
// its delay. A wrong prediction can't: its replay works the delay out again.
static void choose_pads(unsigned frame) {
    BOOL held = !predictable();
    const uint32_t *previous = indices[(frame - 1) % HISTORY];
    uint32_t *index = indices[frame % HISTORY];
    index[seat] = pad_index(&local, previous[seat], frame, held);
    index[1 - seat] = pad_index(&remote, previous[1 - seat], frame, held);
}

// What the partner's pad did on a frame, once its index is ready.
static PadWord partner_pad(unsigned frame) {
    return pad_at(&remote, partner_index(frame - 1), partner_index(frame));
}

// At the end of the pacing wait the next step has not sampled its pads yet.
// Look only at predictions already simulated, leaving confirmation to resolve().
BOOL link_correction_pending(void) {
    if (!first || !link_predicting() || !remote.rollback || confirmed >= live || !gameplay())
        return FALSE;
    BOOL pending = FALSE;
    EnterCriticalSection(&lock);
    for (unsigned f = confirmed + 1; f <= live && ready(&peer, partner_index(f)); ++f) {
        if (used[f % HISTORY][1 - seat] != pad_at(&peer, partner_index(f - 1), partner_index(f))) {
            pending = TRUE;
            break;
        }
    }
    LeaveCriticalSection(&lock);
    return pending;
}

static BOOL waited; // For the replay: a wait has begun and no step has followed it yet.

// For the partner's next packet, or a tenth of a second.
static void wait_packet(void) {
    // Network waits do not create hitch catch-up debt.
    double wait_start = pacing_now_ms();
    BOOL playing_wait = local.delay && peer.delay;
    if (playing_wait)
        stats_wait_begin(wait_start);
    if (playing_wait && !waited) {
        waited = TRUE; // Waits in a row are one.
        replay_note(EVENT_WAIT, cursor);
    }
    LeaveCriticalSection(&lock);
    // A partner still loading or reconnecting can take seconds. Its network thread
    // keeps sending meanwhile, so count time here instead of waiting for a silence.
    static double pumped;
    WaitForSingleObject(changed, 100);
    double wait_end = pacing_now_ms();
    if (wait_end - pumped >= 100) {
        pumped = wait_end;
        link_waiting();
    }
    if (playing_wait)
        stats_wait_end(wait_end);
    EnterCriticalSection(&lock);
    pacing_shift_clock(wait_end - wait_start);
}

static void rewind_to(unsigned frame) {
    replay_origin = frame;
    cost_begin();
    snapshot_load(frame, step_flag);
    cost_mark(COST_LOAD);
    cursor = frame;
}

static void wait_inputs(void) {
    EnterCriticalSection(&lock);
    while (!can_advance(&local, &peer, partner_index(live), FALSE))
        wait_packet();
    remote = peer;
    LeaveCriticalSection(&lock);
}

static unsigned publish(void) {
    unsigned mismatch = 0;
    BOOL news = FALSE;
    EnterCriticalSection(&lock);
    while (local.confirmed < live && local.confirmed <= confirmed) {
        unsigned f = ++local.confirmed;
        news = TRUE;
        local.hash[f % HISTORY] = hashes[f % HISTORY];
        if (f == test_desync)
            local.hash[f % HISTORY] ^= 1;
        local.audit[f % HISTORY] = audits[f % HISTORY];
        report_state(f, local.hash[f % HISTORY], FALSE);
    }
    // After a repair, the steps past confirmed are still to be replayed.
    while (local.checked < local.confirmed && local.checked < peer.confirmed &&
           local.checked <= confirmed) {
        unsigned f = ++local.checked;
        news = TRUE;
        uint32_t ours = local.hash[f % HISTORY], theirs = peer.hash[f % HISTORY];
        int repair = !desync && (ours != theirs || repair_owed(f)) ? repair_mismatch(f) : REPAIR_KNOWN;
        if (repair != REPAIR_KNOWN) {
            fprintf(stderr, "PC desync frame %u local=%08x peer=%08x\n", f, ours, theirs);
            // Both seats log the same frame, so the two logs show which value differs.
            report_state(f, ours, TRUE);
            fflush(stderr);
            stats_record_desync(f);
        }
        if (repair == REPAIR_IMPOSSIBLE) {
            status_line("desync", "The games no longer match");
            desync = TRUE;
            mismatch = f;
        }
        unsigned mine = local.audit[f % HISTORY], its = peer.audit[f % HISTORY];
        if (mine != its)
            repair_drift(f);
        if (mine != its && stats_record_drift(f))
            fprintf(stderr, "PC audit frame %u %s local=%04x peer=%04x level=%d\n", f, audit_name(f),
                    mine, its, (int)states[f % HISTORY][WORD_LEVEL]);
        if (trace && !(f % 60))
            fprintf(stderr, "PC checked %u desync=%d\n", f, desync);
    }
    // Both games can be waiting here for each other, so don't answer a packet with nothing new.
    if (news)
        SetEvent(transmit);
    LeaveCriticalSection(&lock);
    return mismatch;
}

static void end_history(void) {
    if (!verifying)
        replay_leave(&(ReplayHistory){confirmed, cursor, HISTORY, used, hashes, states, sampled_at});
    snapshot_reset();
    first = 0;
}

static void advance(PadWord pads[2], BOOL save) {
    if (waited)
        replay_note(EVENT_WAITED, cursor);
    waited = FALSE;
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
    tour_step(cursor); // Here, so that a replay does it again.
    unsigned i = cursor % HISTORY;
    if (!verifying) {
        const uint32_t *previous = indices[(cursor - 1) % HISTORY];
        used[i][seat] = pad_at(&local, previous[seat], indices[i][seat]);
        used[i][1 - seat] = predict(&remote, previous[1 - seat], indices[i][1 - seat]);
    }
    memcpy(pads, used[i], sizeof(used[i]));
    effects_begin(cursor, cursor > confirmed || cursor <= heard || link_replaying());
    if (!verifying)
        replay_confirm(&(ReplayHistory){confirmed, cursor, HISTORY, used, hashes, states, sampled_at});
    cost_mark(COST_OTHER);
}

// Takes in the partner's newest pads. Whether the game may run this step.
static BOOL refresh(unsigned frame, BOOL allow) {
    EnterCriticalSection(&lock);
    BOOL can = can_advance(&local, &peer, partner_index(frame), allow);
    remote = peer;
    LeaveCriticalSection(&lock);
    return can;
}

// Only a contiguous prefix of final inputs may commit. The first incorrect prediction before
// `end`, or 0.
static unsigned commit(unsigned end) {
    while (confirmed + 1 < end && ready(&remote, partner_index(confirmed + 1))) {
        unsigned f = confirmed + 1;
        if (used[f % HISTORY][1 - seat] != partner_pad(f))
            return f;
        // A repair replays steps whose sounds the player has heard.
        if (++confirmed > heard)
            effects_commit(confirmed);
    }
    return 0;
}

static void check_gave_up(void) {
    if (repair_gave_up()) {
        status_line("desync", "The games no longer match");
        desync = TRUE;
    }
}

// The partner may be holding a load until the games have compared their steps, so keep comparing
// and repairing while waiting for its pads.
static void resolve(PadWord pads[2], BOOL allow) {
    for (;;) {
        BOOL can = refresh(live, allow);
        unsigned wrong = commit(live);
        if (wrong) {
            if (trace)
                fprintf(stderr, "PC correction %u depth=%u\n", wrong, live - wrong);
            ++corrected;
            smooth_before();
            rewind_to(wrong);
            advance(pads, TRUE);
            return;
        }
        if (can && ready(&remote, partner_index(live)))
            confirmed = live;
        unsigned mismatch = publish();
        repair_test_dump(confirmed);
        if (mismatch) {
            // Rebuild from the last agreed start-of-step using only real pads.
            // If the mismatch predates this room, keep the local progress intact.
            wait_inputs();
            if (first && step_flag && mismatch > first && snapshot_has(mismatch - 1))
                rewind_to(mismatch - 1);
            can = TRUE;
            allow = FALSE;
        }
        if (repair_step()) {
            advance(pads, TRUE);
            return;
        }
        check_gave_up();
        if (can)
            break;
        EnterCriticalSection(&lock);
        if (!can_advance(&local, &peer, partner_index(live), allow))
            wait_packet();
        LeaveCriticalSection(&lock);
    }
    if (!allow)
        end_history();
    advance(pads, allow);
}

// While this step can't go on: compare what is confirmed and move a repair along. TRUE when this
// game has to go back for one.
static BOOL tend(void) {
    publish();
    if (!repair_pending())
        repair_step();
    check_gave_up();
    return repair_pending();
}

// A load or a file operation ends the history, and a repair needs it. So before one, both games
// compare every step up to here, which costs at most the time a packet takes. Then a difference is
// always repaired in the room it happened in. The partner may not come to the same load when the
// games have come apart, or may have left, so this doesn't wait for ever.
static BOOL agree(double since) {
    if (desync || agreed == cursor || !first || !link_predicting() || !remote.rollback || !repair_enabled())
        return TRUE;
    if (repair_active())
        return FALSE;
    if (local.checked < cursor && pacing_now_ms() - since < AGREE_MS)
        return FALSE;
    if (trace)
        fprintf(stderr, "PC agreed %u before a load, waited_us=%.0f\n", cursor,
                (pacing_now_ms() - since) * 1000);
    agreed = cursor;
    return TRUE;
}

static void wait_locked(void) {
    EnterCriticalSection(&lock);
    wait_packet();
    LeaveCriticalSection(&lock);
}

void link_frame(PadWord pads[2]) {
    if (link_replaying()) {
        cost_mark(COST_DRAW);
        ++replayed;
        ++cursor;
        repair_diverge(cursor);
        uint32_t hash = state_hash(cursor);
        uint16_t parts = audit(cursor);
        cost_mark(COST_CHECK);
        choose_pads(cursor);
        if (verifying) {
            if (hash != hashes[cursor % HISTORY]) {
                fprintf(stderr, "PC desync sync frame %u old=%08x replay=%08x\n", cursor,
                        hashes[cursor % HISTORY], hash);
                finish("Sync test failed");
            }
            if (parts != audits[cursor % HISTORY])
                fprintf(stderr, "PC audit sync frame %u %s old=%04x replay=%04x\n", cursor,
                        audit_name(cursor), audits[cursor % HISTORY], parts);
            ++tested;
        } else {
            hashes[cursor % HISTORY] = hash;
            audits[cursor % HISTORY] = parts;
            if (cursor <= local.confirmed && !desync) {
                // Only after a repair: what went out was the old game's.
                EnterCriticalSection(&lock);
                local.hash[cursor % HISTORY] = hash;
                local.audit[cursor % HISTORY] = parts;
                LeaveCriticalSection(&lock);
            }
        }
        if (cursor < live) {
            // An irreversible operation or a desync ended the history partway through
            // this replay. Without snapshots a wrong prediction can't be undone.
            if (!first && !verifying && !ready(&remote, partner_index(cursor))) {
                EnterCriticalSection(&lock);
                while (!can_advance(&local, &peer, partner_index(cursor), FALSE))
                    wait_packet();
                remote = peer;
                LeaveCriticalSection(&lock);
            }
            advance(pads, first != 0);
            return;
        }
        double elapsed = cost_end(live, live - replay_origin, !verifying);
        replay_ms += elapsed;
        if (!verifying && live > replay_origin) {
            stats_record_rollback(live - replay_origin, elapsed);
            Smoothed by = smooth_after();
            if (trace && (by.moved > 0 || by.turned > 0 || by.camera > 0))
                fprintf(stderr, "PC smoothed %u steps=%u moved=%.4f turned=%.3f camera=%.4f\n", live,
                        live - replay_origin, by.moved, by.turned, by.camera);
        }
        if (verifying && trace && playing()) {
            char costs[160];
            cost_last(costs, sizeof(costs));
            fprintf(stderr, "PC verify level=%d depth=%u replay_us=%.1f %s\n", *(int *)0x772434,
                    depth, elapsed * 1000, costs);
        }
        if (verifying && trace && !(live % 30))
            fprintf(stderr, "PC sync level=%d k=%u through=%u in=%s\n", *(int *)0x772434, depth, live,
                    *(DWORD *)0x2f53ccc     ? "save"
                    : *(DWORD *)0x78b348    ? "pause"
                    : *(DWORD *)0x77b248    ? "menu"
                    : *(DWORD *)0x32a02e8   ? "cutscene"
                    : *(float *)0x7732d0 >= 0 ? "fade"
                                            : "play");
        verifying = FALSE;
    } else {
        cost_stop(); // One that rewound to the current step and replayed nothing.
        cursor = ++live;
        if (live == 1) {
            const char *k = getenv("PODRACE_PC_SYNCTEST");
            depth = k ? atoi(k) : 0;
            if (getenv("PODRACE_PC_SCRIPT"))
                tour_init();
            if (depth > WINDOW)
                finish("Invalid sync test depth");
        }
        smooth_step(depth != 0);
        sampled_at[live % HISTORY] = pacing_now_ms();
        PadWord mask = pads[seat];
        if (!tour_script(live, &mask))
            finish("Cannot read the input script");
        repair_diverge(live);
        hashes[live % HISTORY] = state_hash(live);
        audits[live % HISTORY] = audit(live);
        EnterCriticalSection(&lock);
        while (!local.delay || !peer.delay || live - peer.checked >= HISTORY)
            wait_packet();
        local.last = live;
        local.observed = peer.last;
        // Avoid making one seat absorb the entire RTT after a load. Nudge
        // the faster clock toward the slower one with a one-frame deadband.
        if (link_predicting() && peer.rollback && lead(&local, &peer) > 1)
            pacing_shift_clock(1.0);
        local.input[live % HISTORY] = mask;
        SetEvent(transmit);
        remote = peer;
        choose_pads(live);
        LeaveCriticalSection(&lock);
        if (trace && !(live % 60)) {
            fprintf(stderr, "PC rollback frame=%u corrected=%u tested=%u\n", live, corrected,
                    tested);
            snapshot_report(replayed, replay_ms);
        }
        if (depth && first && live - first >= depth && predictable()) {
            verifying = TRUE;
            rewind_to(live - depth);
            advance(pads, TRUE);
            return;
        }
    }
    resolve(pads, link_predicting() && remote.rollback && predictable());
}

// repair.c's view of the game thread's state. It holds the lock around both of these.
static BOOL repair_pads(uint32_t index) {
    remote = peer;
    return ready(&remote, index);
}

static void repair_replaying(unsigned frame) {
    heard = confirmed > heard ? confirmed : heard;
    repaired = TRUE;
    smooth_before();
    replay_origin = frame;
    mods_load(frame);
    cost_begin();
}

static const uint32_t *state_words(unsigned frame) { return states[frame % HISTORY]; }

static void start_repair(void) {
    repair_init(&(RepairLink){
        .lock = &lock, .local = &local, .peer = &peer, .seat = seat,
        .live = &live, .cursor = &cursor, .confirmed = &confirmed, .first = &first,
        .indices = indices, .hashes = hashes, .audits = audits, .step_flag = &step_flag,
        .state_hash = state_hash, .state = state_words, .audit = audit,
        .pads_ready = repair_pads, .replaying = repair_replaying,
    });
}

BOOL link_retry(void) {
    if (verifying)
        return TRUE;
    if (cursor > confirmed && !ready(&remote, partner_index(cursor))) {
        // Update can retry from its start before it returns to the renderer.
        if (step_flag)
            retry = TRUE;
        return TRUE;
    }
    if (first && step_flag && !retry) {
        for (double since = pacing_now_ms();; wait_locked()) {
            // Every pad up to here is known, so every prediction before it was right.
            commit(cursor);
            if (tend()) {
                retry = TRUE;
                return TRUE;
            }
            if (agree(since))
                break;
        }
    }
    if (first) {
        // An irreversible operation ends the current snapshot history.
        end_history();
    }
    return retry;
}

// A room is about to be built, inside a step or between two rooms' loops, where step_flag is NULL.
// Any history has ended, so this compares what agree() didn't have to. TRUE
// if it set the random numbers.
BOOL link_room(void) {
    if (!cursor || first || desync || !link_predicting() || !remote.rollback || !repair_enabled())
        return FALSE;
    for (double since = pacing_now_ms();; wait_locked()) {
        publish();
        if (desync || local.checked >= cursor || pacing_now_ms() - since >= AGREE_MS)
            break;
    }
    return !desync && local.checked >= cursor && repair_reseed(cursor);
}

void link_step(int *flag) {
    if (!flag)
        cost_mark(COST_STEP);
    step_flag = flag;
    retry = FALSE;
}

// Goes back to the start of this step and stays there until the host's image has been applied or
// the repair is given up.
static void repair_here(void) {
    rewind_to(cursor);
    while (repair_pending() && !repair_step())
        wait_locked();
    check_gave_up();
}

BOOL link_settle(PadWord pads[2]) {
    // PODRACE_PC_TEST_DOOR=SEAT opens the first test door for that player only, as when the games
    // have come apart. The host's game is the right one, so the partner's does the same once it is
    // repaired.
    const char *only = getenv("PODRACE_PC_TEST_DOOR");
    int late = 0;
    if (only && seat && !repaired)
        late = atoi(only) ? 0 : -1000000; // Never.
    else if (only && atoi(only))
        late = 50;
    if (!verifying)
        tour_door(cursor, late);
    if (!first || verifying || (predictable() && !retry))
        return FALSE;
    BOOL known = ready(&remote, partner_index(cursor));
    for (double since = pacing_now_ms();; wait_locked()) {
        BOOL can = refresh(cursor, FALSE);
        unsigned wrong = commit(cursor);
        if (wrong) {
            rewind_to(wrong);
            retry = FALSE;
            advance(pads, TRUE);
            return TRUE;
        }
        if (tend()) {
            repair_here();
            retry = FALSE;
            advance(pads, TRUE);
            return TRUE;
        }
        // Otherwise the step runs again, and comes back here with every pad known.
        if (can && (!known || retry || agree(since)))
            break;
    }
    if (known && !retry) {
        // This step may be the room's last. Don't carry its snapshots into the next room,
        // whose first step can be predictable already.
        end_history();
        return FALSE;
    }
    rewind_to(cursor);
    retry = FALSE;
    if (cursor == live)
        confirmed = live;
    advance(pads, TRUE);
    return TRUE;
}
