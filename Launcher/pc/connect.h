// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>

// Why two games haven't linked, from what this side can see. The players read it, so it says
// what to try. Addresses are in host byte order.
typedef struct Address {
    uint32_t ip;
    uint16_t port;
} Address;

typedef struct Attempt {
    int offered;  // The partner's game sent its addresses through the room.
    int heard;    // One of its packets arrived.
    int answered; // It had heard one of ours.
    const Address *ours, *theirs; // Ours as STUN servers saw them, and everything it offered.
    unsigned our_count, their_count;
} Attempt;

// Home routers' and VPNs' own ranges, which don't say which network a PC is on.
static int public_ip(uint32_t ip) {
    return ip >> 24 != 0 && ip >> 24 != 10 && ip >> 24 != 127 && ip >> 22 != 0x64400000u >> 22 &&
           ip >> 16 != 0xa9fe && ip >> 20 != 0xac1 && ip >> 16 != 0xc0a8 && ip < 0xe0000000u;
}

// The same socket on two public ports: the router picks a port for each destination, so the one
// a STUN server saw isn't the one the partner has to reach.
static int port_varies(const Address *list, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        for (unsigned j = 0; public_ip(list[i].ip) && j < i; ++j)
            if (list[i].ip == list[j].ip && list[i].port != list[j].port)
                return 1;
    return 0;
}

static int same_network(const Attempt *a) {
    for (unsigned i = 0; i < a->our_count; ++i)
        for (unsigned j = 0; j < a->their_count; ++j)
            if (public_ip(a->ours[i].ip) && a->ours[i].ip == a->theirs[j].ip)
                return 1;
    return 0;
}

// Goes into the launcher's JSON as it is: no quotes or backslashes.
static const char *connect_problem(const Attempt *a) {
    if (!a->offered)
        return "Your partner's game hasn't started. It may still be setting up, or have shown an "
               "error on their side";
    if (a->heard && !a->answered)
        return "Your partner's game reaches yours, but yours can't reach theirs. Ask them to allow "
               "LegoStarwars.exe through their firewall and turn off any VPN";
    if (a->heard)
        return "The two games reach each other, but the connection is too poor to start. Try a "
               "cable instead of Wi-Fi, or start again";
    if (!a->our_count)
        return "Your firewall, VPN or network seems to block the game. Allow LegoStarwars.exe "
               "through the firewall, turn off any VPN, or try another network";
    if (same_network(a))
        return "You and your partner are on the same network, but it keeps the two PCs apart. Allow "
               "LegoStarwars.exe through the firewall on both, and don't use guest Wi-Fi";
    int ours = port_varies(a->ours, a->our_count), theirs = port_varies(a->theirs, a->their_count);
    if (ours && theirs)
        return "Neither of your networks allows direct connections. Use Tailscale on both PCs, or "
               "have one of you try another network";
    if (ours)
        return "Your network makes direct connections hard. Turn off any VPN, try another network, "
               "or use Tailscale on both PCs";
    if (theirs)
        return "Your partner's network makes direct connections hard. They can turn off any VPN or "
               "try another network, or you can both use Tailscale";
    return "Nothing from your partner's game gets through. Allow LegoStarwars.exe through the "
           "firewall on both PCs and turn off any VPN. If that doesn't help, use Tailscale on both";
}
