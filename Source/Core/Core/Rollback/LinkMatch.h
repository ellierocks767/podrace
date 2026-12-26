// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <climits>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <picojson.h>

#include "Core/Orca/Session/Session.h"

namespace Core
{
class System;
}

// A two-player match over a direct link, set up by the Podrace launcher (Launcher/) rather than a
// YouGame room. Both players boot the game together and the session runs from frame 0, so no
// keyframe ever travels: the games start identical and stay that way on the synced inputs.
//
// The launcher starts Orca with:
//   ORCA_SESSION=1 ORCA_LINK=1
//   ORCA_LINK_SEAT=<0|1>     this player's seat (seat 0 is port 1)
//   ORCA_LINK_ME=<id>        this player's link id; ORCA_LINK_PEER=<id> the other player's
//   ORCA_LINK_ROOM=<code>    bound into the link keys with both ids
//   ORCA_LINK_DELAY=<n>      input delay in frames (default 2; 0 adapts from 2)
//   ORCA_LINK_STUN=<host:port>  STUN server (default stun.cloudflare.com:3478)
//   ORCA_LINK_TURN=<host:port>, ORCA_LINK_TURN_USER, ORCA_LINK_TURN_PASS  optional relay
//   ORCA_LINK_PERF=<off|fps|detailed>  the overlay's frame meter (default off)
//   ORCA_LINK_PARK=<1|on|true>         opt-in: pause rollback while one LSW1 player is dropped out
//   ORCA_LINK_SPECTATE=1     spectator mode: seat 0 plays ports 1 and 2 as a solo run does, with
//                            no input delay or rollback, and seat 1 watches its final pads a few
//                            frames behind (LinkMatch.cpp, "Spectator mode")
//   ORCA_LINK_RECORD=<file>  the run's final pads and checksums, for a replay (LinkReplay.h)
//   ORCA_LINK_WATCH=<hex address>:<size>,...  with ORCA_LINK_WATCH_OUT=<file>: RAM logged as each
//                            frame becomes final, a line whenever it changes ("<frame> <hex>"),
//                            for the launcher to split the replay into attempts and levels
//
// The link's ICE signalling travels through the launcher on stdio, one JSON object per line
// prefixed "lk ":
//   Orca -> launcher (stdout): lk {"signal":{...}}      for the peer's Orca
//                              lk {"status":"<word>","detail":"..."}
//   launcher -> Orca (stdin):  lk {"signal":{...}}      from the peer's Orca
//                              lk {"stop":"<reason>"}   end the match and close the game
// Status words: "linking", "linked" (with the path and round trip), "playing", "ended" (with the
// reason). Anything else on stdin is ignored.
namespace Rollback::LinkMatch
{
// ORCA_LINK=1 with a session and a valid seat and ids.
bool Enabled();

// Open the direct link now, before the game boots, so ICE and STUN overlap the boot. The session
// still starts at the first frame boundary. No effect unless Enabled().
void Prestart();

// At each frame boundary, on the CPU thread, like OnlineMatch::OnBoundary. Returns the frame a
// rollback landed on.
std::optional<int> OnBoundary(Core::System& system,
                              const std::function<Orca::Net::Pad(int local_seat)>& local_pad);

// This player's seat (valid when Enabled()).
int LocalSeat();

// The signal that tells the peer's Orca which mods this one runs (GameMods::Key(), empty for none),
// sent once as the link starts, and whether one from the peer names other mods. A signal from
// another room (an earlier run) never differs.
picojson::object ModsSignal(const std::string& room, std::string_view mods);
bool ModsDiffer(const picojson::object& signal, const std::string& room, std::string_view mods);

// Throttles duplicate direct-link sends while a session is stalled (polling every ms), so a stall
// stays well under DirectLink's flood limiter (FLOOD_RATE / FLOOD_BURST) even when packets burst
// after a network spike. New inputs, older unacked retransmits, fresh peer acks, checksums and
// leave notices still go out immediately.
struct StallSendGate
{
  static constexpr std::chrono::milliseconds GAP{8};

  bool Allow(const Orca::Net::Packet& packet, int peer_seat,
             std::chrono::steady_clock::time_point now);

  std::optional<std::chrono::steady_clock::time_point> last_sent;
  int last_newest = -1;
  int last_first = INT_MAX;
  int last_ack = -1;
  std::optional<Orca::Net::ParkPlan> last_park;
  int last_park_want = 0;
  int last_park_wake = 0;
  std::optional<Orca::Net::Pad> last_park_wake_pad;
};
}  // namespace Rollback::LinkMatch
