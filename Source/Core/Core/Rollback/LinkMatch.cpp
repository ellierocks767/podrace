// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/LinkMatch.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <algorithm>
#include <array>
#include <map>
#include <span>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include <fmt/format.h>
#include <picojson.h>

#include "Common/Logging/Log.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Games/Lsw1/DropOut.h"
#include "Core/Orca/Games/Lsw1/GameMods.h"
#include "Core/Orca/Games/Lsw1/Nameplates.h"
#include "Core/Orca/Perf.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/DirectLink.h"
#include "Core/Orca/Session/Events.h"
#include "Core/Orca/Session/PadCodec.h"
#include "Core/Orca/Session/YouGameRoom.h"
#include "Core/Orca/UX/Overlay.h"
#include "Core/Rollback/PodraceReplay.h"
#include "Core/Rollback/RamWatch.h"
#include "Core/Rollback/Rollback.h"
#include "Core/Rollback/SessionPort.h"
#include "Core/Rollback/SoloRun.h"
#include "Core/System.h"
#include "VideoCommon/PerformanceMetrics.h"

namespace Rollback::LinkMatch
{
namespace
{
using Clock = std::chrono::steady_clock;
using Orca::Net::DirectLink;

constexpr std::string_view PREFIX = "lk ";
// Before the first input from the other player: both games are still booting and the link is
// still being found.
constexpr std::chrono::milliseconds FIRST_INPUT_WAIT{60'000};
// Once playing: how long a silent peer holds the game before the match ends. Long enough for a
// dropped network to come back and the link to be rebuilt (the launchers pass its signals through
// the room server, which holds a dropped player's seat for two minutes).
constexpr std::chrono::milliseconds PEER_SILENCE{60'000};
// A forward frame taking longer than two NTSC frame periods counts as a hitch (OnlineMatch.cpp).
constexpr std::chrono::milliseconds HITCH_TIME{35};
// How often direct-link RTT is sampled into the session's adaptive-delay rule.
constexpr std::chrono::milliseconds RTT_SAMPLE_PERIOD{1000};
// Reserve extra rollback depth beyond the steady-state 7-frame budget so high-ping latency spikes
// absorb jitter without stalling, while keeping steady-state input delay and rollbacks unchanged.
constexpr int LINK_MAX_ROLLBACK = 12;
constexpr int LINK_TARGET_ROLLBACK = 7;
// Consecutive dropped-out gameplay frames before advertising park readiness (~3 s so short
// drop-out/drop-in strats never park), and cooldown after a local wake (~1 s).
constexpr int PARK_STABLE_FRAMES = 180;
constexpr int PARK_WAKE_COOLDOWN_FRAMES = 60;
// Wake buttons on the high wire byte (Pad[0]): Start (0x10) drops back in; synced Reset (0x40).
constexpr u8 WAKE_BUTTONS_HI =
    Orca::Net::PAD_WIRE_START_HIGH | static_cast<u8>(Orca::Net::PAD_SYNCED_RESET >> 8);
// Spectator catch-up hysteresis when a parked peer builds a real backlog of buffered frames
// (e.g. after a local hitch). Ordinary high-ping jitter stays below START so watching never
// skips frames or cuts audio; STOP matches Session's PARK_WATCH_BUFFER.
constexpr int PARK_CATCHUP_START_BUFFERED = 12;
constexpr int PARK_CATCHUP_STOP_BUFFERED = 3;
// Suppress normal short spectator pacing waits from showing the link stall banner.
constexpr std::chrono::milliseconds PARK_WAIT_BANNER_DELAY{500};

// Spectator mode (ORCA_LINK_SPECTATE): the wire tags of the host's frames and the watcher's acks.
constexpr char SPECTATE_FRAMES = 'F';
constexpr char SPECTATE_ACK = 'A';
// As a link run records them (Record), so a replay checks the same frames; the watcher checks
// the host's checksums at these frames too.
constexpr int SPECTATE_CHECKSUM_EVERY = 60;
// The first frames' pads are neutral, as a solo run's are (SoloRun.cpp).
constexpr int SPECTATE_NEUTRAL_FRAMES = 8;
// Frames in one packet: 16 bytes each, well inside DirectLink::MAX_PAYLOAD with the checksums.
constexpr int SPECTATE_FRAMES_PER_PACKET = 64;
// Checksums in one packet: one per SPECTATE_CHECKSUM_EVERY frames, so two cover any packet.
constexpr int SPECTATE_CHECKSUMS_PER_PACKET = 4;
// The watcher starts, and resumes after running dry, only with this many frames in hand (100 ms),
// so a late packet costs nothing on screen.
constexpr int SPECTATE_BUFFER = 6;
// The watcher runs unseen at full speed to catch up when this far behind, down to the buffer.
constexpr int SPECTATE_CATCHUP_START = 45;
// The watcher's acks: at once when frames arrive, else this often, so the host knows it's there.
constexpr std::chrono::milliseconds SPECTATE_ACK_EVERY{50};
// A watcher that has run dry shows the stall banner only after this long.
constexpr std::chrono::milliseconds SPECTATE_BANNER_DELAY{250};

struct Settings
{
  int seat = -1;
  std::string me;
  std::string peer;
  std::string room;
  int delay = 2;
  // ORCA_LINK_SPECTATE=1: seat 0 plays both ports and seat 1 watches.
  bool spectate = false;
  Orca::Net::IceConfig ice;
};

bool ParseHostPort(const std::string& text, std::string* host, u16* port)
{
  const size_t colon = text.rfind(':');
  if (colon == std::string::npos || colon == 0)
    return false;
  const int value = std::atoi(text.c_str() + colon + 1);
  if (value <= 0 || value > 65535)
    return false;
  *host = text.substr(0, colon);
  *port = static_cast<u16>(value);
  return true;
}

std::optional<Settings> SettingsFromEnv()
{
  if (!Orca::SessionActive() || Orca::GetEnv("ORCA_LINK") != "1")
    return std::nullopt;
  Settings s;
  const std::string seat = Orca::GetEnv("ORCA_LINK_SEAT");
  if (seat == "0" || seat == "1")
    s.seat = seat[0] - '0';
  s.me = Orca::GetEnv("ORCA_LINK_ME");
  s.peer = Orca::GetEnv("ORCA_LINK_PEER");
  s.room = Orca::GetEnv("ORCA_LINK_ROOM");
  if (s.seat < 0 || s.me.empty() || s.peer.empty() || s.me == s.peer || s.room.empty())
  {
    ERROR_LOG_FMT(ROLLBACK, "Link: ORCA_LINK=1 needs ORCA_LINK_SEAT (0 or 1), two different ids "
                            "(ORCA_LINK_ME, ORCA_LINK_PEER) and ORCA_LINK_ROOM");
    return std::nullopt;
  }
  if (const std::string delay = Orca::GetEnv("ORCA_LINK_DELAY"); !delay.empty())
    s.delay = std::clamp(std::atoi(delay.c_str()), 0, 6);
  s.spectate = Orca::GetEnv("ORCA_LINK_SPECTATE") == "1";
  if (const std::string stun = Orca::GetEnv("ORCA_LINK_STUN"); !stun.empty())
  {
    if (!ParseHostPort(stun, &s.ice.stun_host, &s.ice.stun_port))
      WARN_LOG_FMT(ROLLBACK, "Link: ORCA_LINK_STUN is not host:port; using the default");
  }
  if (const std::string turn = Orca::GetEnv("ORCA_LINK_TURN"); !turn.empty())
  {
    if (ParseHostPort(turn, &s.ice.turn_host, &s.ice.turn_port))
    {
      s.ice.turn_user = Orca::GetEnv("ORCA_LINK_TURN_USER");
      s.ice.turn_pass = Orca::GetEnv("ORCA_LINK_TURN_PASS");
    }
    else
    {
      WARN_LOG_FMT(ROLLBACK, "Link: ORCA_LINK_TURN is not host:port; no relay");
    }
  }
  return s;
}

const std::optional<Settings>& TheSettings()
{
  static const std::optional<Settings> settings = SettingsFromEnv();
  return settings;
}

int PeerSeat()
{
  return 1 - TheSettings()->seat;
}

// ---- The launcher's stdio ----

std::mutex s_out_mutex;

void Out(const picojson::object& message)
{
  const std::string line = fmt::format("{}{}\n", PREFIX, picojson::value(message).serialize());
  std::lock_guard lock(s_out_mutex);
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fflush(stdout);
}

void Status(const std::string& word, const std::string& detail = {})
{
  picojson::object message;
  message["status"] = picojson::value(word);
  if (!detail.empty())
    message["detail"] = picojson::value(detail);
  Out(message);
}

// Signals read from stdin, for the pump thread to hand the link.
std::mutex s_in_mutex;
std::deque<picojson::object> s_in;

// The match should end: the launcher asked (lk {"stop":"<reason>"}) because its player pressed Stop
// or the other player's game already ended, or the players' mods differ. The first reason stays.
std::atomic<bool> s_stop_requested{false};
std::string s_stop_reason;

void RequestStop(std::string reason)
{
  std::lock_guard lock(s_in_mutex);
  if (s_stop_requested)
    return;
  s_stop_reason = std::move(reason);
  s_stop_requested = true;
}

// Reads fd 0 directly: a thread blocked in stdio's fgetc holds the stream lock, and the exit-time
// flush of every stream would wait on it forever.
int ReadIn(char* buffer, int size)
{
#ifdef _WIN32
  return _read(0, buffer, static_cast<unsigned>(size));
#else
  return static_cast<int>(::read(0, buffer, static_cast<size_t>(size)));
#endif
}

void OnLine(const std::string& line)
{
  if (!line.starts_with(PREFIX))
    return;
  picojson::value value;
  const std::string error = picojson::parse(value, line.substr(PREFIX.size()));
  if (!error.empty() || !value.is<picojson::object>())
    return;
  const auto& object = value.get<picojson::object>();
  if (const auto it = object.find("signal");
      it != object.end() && it->second.is<picojson::object>())
  {
    std::lock_guard lock(s_in_mutex);
    s_in.push_back(it->second.get<picojson::object>());
  }
  else if (const auto stop = object.find("stop"); stop != object.end())
  {
    RequestStop(stop->second.is<std::string>() ? stop->second.get<std::string>() : "stopped");
  }
}

void ReadStdin()
{
  std::string line;
  char buffer[4096];
  int n;
  while ((n = ReadIn(buffer, sizeof(buffer))) > 0)
  {
    for (int i = 0; i < n; ++i)
    {
      const char c = buffer[i];
      if (c != '\n')
      {
        if (line.size() < 64 * 1024)
          line.push_back(c);
        continue;
      }
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      OnLine(line);
      line.clear();
    }
  }
}

// ---- The link ----

class LinkTransport final : public Orca::Net::Transport
{
public:
  explicit LinkTransport(DirectLink& link) : m_link(link) {}

  void Send(const Orca::Net::Packet& packet) override
  {
    if (!m_gate.Allow(packet, PeerSeat(), Clock::now()))
      return;
    m_link.Send(Orca::Net::EncodeDirectPacket(packet), PeerSeat());
  }

  std::vector<Orca::Net::Packet> Receive() override
  {
    std::vector<Orca::Net::Packet> packets;
    for (const DirectLink::Received& received : m_link.Receive())
    {
      Orca::Net::Packet packet;
      // Only the other player's own inputs: a packet must carry the seat its link was made for.
      if (Orca::Net::DecodePacket(received.payload, &packet) && packet.seat == received.slot &&
          packet.seat == PeerSeat())
      {
        m_last_received = Clock::now();
        packets.push_back(std::move(packet));
      }
    }
    return packets;
  }

  std::optional<Clock::time_point> LastReceived() const { return m_last_received; }

  bool Connected() const override { return true; }

private:
  DirectLink& m_link;
  StallSendGate m_gate;
  std::optional<Clock::time_point> m_last_received;
};

struct Match
{
  DirectLink link;
  std::unique_ptr<LinkTransport> transport;
  std::unique_ptr<RingPort> port;
  std::unique_ptr<Orca::Net::Session> session;
  std::thread pump;
  std::atomic<bool> stop{false};
  bool started = false;
  bool brought_up = false;
  bool ended = false;
  bool heard_peer = false;
  int running = -1;
  // When this boundary may sample its pad and go on, while it holds the throttle's sleep
  // (HoldForSample).
  std::optional<Clock::time_point> hold_until;
  // The frame the drop-out policy last ran for: once a frame, whatever is re-run.
  int park_policy_frame = -1;
  // ORCA_LINK_RECORD=<file>: the run's final pads, for replaying it offline (Record).
  PodraceReplay::Writer record;
  int recorded = 0;
  int replay_base = 0;
  bool seen_new_game = false;
  std::map<int, u32> new_game_samples;
  // Each run frame's LSW1 progress, for the recording once the frame is final.
  std::map<int, PodraceReplay::Lsw1Progress> progress_samples;
  std::map<int, Rollback::MachineImage> pending_splits;
  std::optional<u32> spectate_prev_new_game;
  // ORCA_LINK_WATCH=<ranges> with ORCA_LINK_WATCH_OUT=<file>: RAM the launcher splits replays by.
  RamWatch watch;
  Clock::time_point linked_logged{};
  Orca::Net::LinkKind last_kind = Orca::Net::LinkKind::Relay;
  // Local hitch detection, direct-RTT sampling, and overlay telemetry.
  std::optional<Clock::time_point> last_return;
  Clock::time_point last_rtt_sample{};
  Clock::time_point stats_time{};
  int stats_rollbacks = 0;
  int stats_rbmax = 0;
  bool stats_init = false;
  // When the link's counters were last written to the log during the match.
  std::optional<Clock::time_point> counters_logged;
  // Drop-out solo parking state (LSW1).
  bool park_enabled = false;
  int last_dropped_seat = -1;
  int dropped_seat_streak = 0;
  int wake_cooldown_until = 0;
  std::optional<Orca::Net::Pad> latched_wake_pad;
  bool was_parked = false;
  bool was_local_parked = false;
  // Spectator mode (ORCA_LINK_SPECTATE).
  struct Spectate
  {
    using FramePads = std::array<Orca::Net::Pad, 2>;
    // The frame that runs next.
    int frame = 0;
    // Host: the frames the watcher hasn't acked, from `unacked_first` on, and their checksums.
    std::deque<FramePads> unacked;
    int unacked_first = 0;
    // Both: checksums by frame (the host's own until acked; the host's, on the watcher).
    std::map<int, u64> checksums;
    // Watcher: frames from the host not yet played.
    std::map<int, FramePads> received;
    bool buffering = true;
    int last_ack_sent = -2;
    Clock::time_point ack_time{};
    int checked = 0;
    std::optional<Clock::time_point> last_heard;
    // Host: the watcher stopped answering long enough that its game has ended too.
    bool watcher_gone = false;
  } spectate;

  ~Match()
  {
    stop = true;
    if (pump.joinable())
      pump.join();
  }
};

Match& TheMatch()
{
  static Match match;
  return match;
}

// Hands the link its signals both ways, on one thread as DirectLink asks, and reports the path.
void Pump(Match& match)
{
  Orca::PrioritizeThread(Orca::LatencyThread::Room);
  const Settings& s = *TheSettings();
  const std::string_view mods = Orca::Lsw1::GameMods::Key();
  while (!match.stop.load())
  {
    std::deque<picojson::object> in;
    {
      std::lock_guard lock(s_in_mutex);
      in.swap(s_in);
    }
    for (const picojson::object& signal : in)
    {
      if (ModsDiffer(signal, s.room, mods))
        RequestStop("your mods don't match the other player's");
      match.link.OnSignal(s.peer, signal);
    }
    for (auto& [to, message] : match.link.TakeSignals())
    {
      if (to != s.peer)
        continue;
      picojson::object line;
      line["signal"] = picojson::value(message);
      Out(line);
    }
    if (const auto stats = match.link.Stats(s.peer); stats && stats->kind != match.last_kind)
    {
      match.last_kind = stats->kind;
      if (stats->kind != Orca::Net::LinkKind::Relay)
      {
        const std::string detail =
            fmt::format("{} {}{}{}", stats->kind == Orca::Net::LinkKind::Turn ? "relay" : "direct",
                        stats->pair, stats->family.empty() ? "" : " " + stats->family,
                        stats->rtt_ms >= 0 ? fmt::format(" {} ms", stats->rtt_ms) : "");
        NOTICE_LOG_FMT(ROLLBACK, "Link: up, {}", detail);
        Status("linked", detail);
      }
      else
      {
        WARN_LOG_FMT(ROLLBACK, "Link: lost; rebuilding");
        Status("linking", "lost the link; rebuilding");
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

// ICE, STUN and the signalling pump. Safe before the game boots: nothing here touches the
// emulated machine. Prestart() runs it while the boot is still on the main thread, so the link is
// up by the first frame instead of the first frame waiting on it.
void BringUp(Match& match)
{
  if (match.brought_up)
    return;
  match.brought_up = true;
  const Settings& s = *TheSettings();
  std::thread(ReadStdin).detach();

  Orca::Net::DirectOptions options =
      Orca::Net::DirectOptionsFromEnv().value_or(Orca::Net::DirectOptions{});
  options.me = s.me;
  // Bind the direct link to the same verified guest code as the lobby.
  options.room = s.room;
  options.room += Orca::Lsw1::GameMods::Key();
  options.ice = s.ice;
  // Inputs go only over the link: no room relay behind it.
  options.relay = false;
  if (!match.link.Start(std::move(options)))
  {
    match.ended = true;
    Status("ended", "could not open the link");
    return;
  }
  match.link.AddPeer(s.peer, PeerSeat());
  // Different mods give different link keys, so the link would never open. Say why instead.
  Out({{"signal", picojson::value(ModsSignal(s.room, Orca::Lsw1::GameMods::Key()))}});
  match.pump = std::thread([&match] { Pump(match); });
  Status("linking");
}

void OpenRecordAndWatch(Match& match)
{
  if (const std::string record = Orca::GetEnv("ORCA_LINK_RECORD"); !record.empty())
  {
    if (match.record.Open(record))
      NOTICE_LOG_FMT(ROLLBACK, "Link: recording the run to {}", record);
    else
      ERROR_LOG_FMT(ROLLBACK, "Link: couldn't open {} to record the run", record);
  }
  if (const std::string out = Orca::GetEnv("ORCA_LINK_WATCH_OUT"); !out.empty())
    match.watch.Open(Orca::GetEnv("ORCA_LINK_WATCH"), out);
}

void Start(Core::System& system, Match& match)
{
  const Settings& s = *TheSettings();
  match.started = true;

  // The overlay's frame meter (ORCA_LINK_PERF=off|fps|detailed): the launcher's choice, off unless
  // asked for.
  const char* perf = std::getenv("ORCA_LINK_PERF");
  const std::string perf_mode = perf ? perf : "off";
  Orca::UX::SetPerf(perf_mode == "fps"      ? Orca::UX::Perf::Fps :
                    perf_mode == "detailed" ? Orca::UX::Perf::Detailed :
                                              Orca::UX::Perf::Off);
  // Orca::Perf (YouGame's speed report and its switch to the Performance preset) stays off: the
  // launcher reads no "orca perf" lines, and a runner's graphics are never changed mid-run.

  BringUp(match);
  if (match.ended)
    return;

  if (s.spectate)
  {
    // No session: the host's pads are final when read, and the watcher only plays them.
    match.port = std::make_unique<RingPort>(system, 0, false, SPECTATE_CHECKSUM_EVERY);
    OpenRecordAndWatch(match);
    NOTICE_LOG_FMT(ROLLBACK, "Link: spectated match {} {} {}", s.room,
                   s.seat == 0 ? "playing both ports, watched by" : "watching", s.peer);
    return;
  }

  Orca::Net::Config config;
  config.seats = 2;
  config.local_seat = s.seat;
  config.direct_rtt = true;
  config.max_rollback = LINK_MAX_ROLLBACK;
  config.target_rollback = LINK_TARGET_ROLLBACK;
  config.input_delay = s.delay > 0 ? s.delay : 2;
  if (s.delay > 0)
    config.fixed_delay = s.delay;
  const Orca::Profile* profile = Orca::ActiveProfile();
  const std::string park_env = Orca::GetEnv("ORCA_LINK_PARK");
  match.park_enabled = profile && profile->game_id == Orca::UX::Lsw1::GAME_ID &&
                       (park_env == "1" || park_env == "on" || park_env == "true");
  config.allow_park = match.park_enabled;
  config.skip_save_before_rollback = true;
  match.transport = std::make_unique<LinkTransport>(match.link);
  match.port = std::make_unique<RingPort>(system, config.max_rollback, false);
  match.session = std::make_unique<Orca::Net::Session>(config, *match.port, *match.transport);
  OpenRecordAndWatch(match);
  NOTICE_LOG_FMT(ROLLBACK, "Link: match {} as port {} with {}, input delay {}", s.room, s.seat + 1,
                 s.peer, s.delay > 0 ? fmt::to_string(s.delay) : "adaptive");
}

void ReportReplay(const std::string& path)
{
  picojson::object message;
  message["replay"] = picojson::value(path);
  const std::string line = fmt::format("{}{}\n", PREFIX, picojson::value(message).serialize());
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fflush(stdout);
}

// ORCA_LINK_RECORD: appends the frames that became final, both seats' pads and this machine's RAM
// checksums, into a single compressed .podrace replay file (PodraceReplay.h). Separates runs into
// fresh files when LSW1's New Game flag transitions 0 -> != 0 (matching the autosplitter).
void Record(Match& match, bool flush_all = false)
{
  if (!match.record.IsOpen() || !match.session)
    return;
  const Orca::Net::Session& session = *match.session;
  const auto& checksums = session.LocalChecksums();
  while (match.recorded < session.FinalFrame())
  {
    // Wait briefly for the async snapshot checksum on 60-frame boundaries so co-op replays
    // record real RAM checksums instead of 0.
    if (!flush_all && match.recorded > 0 && match.recorded % 60 == 0 &&
        checksums.find(match.recorded) == checksums.end() &&
        session.FinalFrame() - match.recorded < 30)
    {
      break;
    }
    if (auto split_it = match.pending_splits.find(match.recorded);
        split_it != match.pending_splits.end())
    {
      Rollback::MachineImage image = std::move(split_it->second);
      match.pending_splits.erase(split_it);
      if (!match.seen_new_game && match.recorded < PodraceReplay::kFirstRunGraceFrames)
      {
        match.seen_new_game = true;
        match.record.NoteNewGame();
      }
      else
      {
        match.seen_new_game = true;
        const std::string next =
            match.record.Split(PodraceReplay::NowUnix(), std::move(image));
        if (!next.empty())
        {
          match.replay_base = match.recorded;
          ReportReplay(next);
        }
      }
    }
    const Orca::Net::Pads* pads = session.LoggedPads(match.recorded);
    if (!pads)
      break;
    const auto checksum = checksums.find(match.recorded);
    if (const auto progress = match.progress_samples.find(match.recorded);
        progress != match.progress_samples.end())
    {
      match.record.NoteProgress(progress->second);
    }
    if (!match.record.WriteFrame(match.recorded - match.replay_base, *pads,
                                 checksum != checksums.end() ? checksum->second : 0))
    {
      ERROR_LOG_FMT(ROLLBACK, "Link: couldn't write the run's recording; it stops at frame {}",
                    match.recorded);
      match.record.Close();
      return;
    }
    ++match.recorded;
  }
  const int keep_from = session.FinalFrame() - 1;
  match.new_game_samples.erase(match.new_game_samples.begin(),
                               match.new_game_samples.lower_bound(keep_from));
  match.progress_samples.erase(match.progress_samples.begin(),
                               match.progress_samples.lower_bound(match.recorded));
}

// The link's counters, for the run's log: written every LINK_LOG_EVERY during a match and at its
// end, so a log sent after a bad run shows when the link went wrong and in which direction.
constexpr auto LINK_LOG_EVERY = std::chrono::seconds(30);
void LogLinkCounters(const Match& match, std::string_view when)
{
  const auto link = match.link.Stats(TheSettings()->peer);
  if (!link)
    return;
  const auto pct = [](int permille) {
    return permille < 0 ? std::string("?") : fmt::format("{:.1f}%", permille / 10.0);
  };
  NOTICE_LOG_FMT(
      ROLLBACK,
      "Link {}: {} links built (last: {}), {} {}{}{}; this link's packets: {} sent, the "
      "peer got {}; the peer sent {}, {} arrived; recent loss {} out, {} in; {} refused, {} over "
      "the rate",
      when, link->builds, link->reason.empty() ? "-" : link->reason,
      link->kind == Orca::Net::LinkKind::Relay ? "down" :
      link->kind == Orca::Net::LinkKind::Turn  ? "relay" :
                                                 "direct",
      link->pair.empty() ? "?" : link->pair, link->family.empty() ? "" : " " + link->family,
      link->v4_only ? ", IPv4 only" : "", link->packets_sent, link->peer_received, link->peer_sent,
      link->packets_received, pct(link->loss_out_permille), pct(link->loss_in_permille),
      link->auth_drops + link->replays, link->floods);
}

void End(Match& match, const std::string& reason, bool error)
{
  if (match.ended)
    return;
  match.ended = true;
  Record(match, true);
  if (match.session)
    match.watch.Write(match.session->FinalFrame());
  else if (TheSettings()->spectate)
    match.watch.Write(match.spectate.frame);
  match.watch.Close();
  if (match.record.IsOpen())
  {
    // Close flushes any frames buffered since the last periodic flush.
    if (match.record.Close())
      NOTICE_LOG_FMT(ROLLBACK, "Link: recorded {} frames", match.recorded);
    else
      ERROR_LOG_FMT(ROLLBACK, "Link: couldn't finish the run's recording at frame {}",
                    match.recorded);
  }
  if (match.session)
  {
    const Orca::Net::Stats& stats = match.session->GetStats();
    NOTICE_LOG_FMT(ROLLBACK,
                   "Link: match ended at frame {} ({}): {} saves, {} rollbacks, {} re-run frames, "
                   "{} stalls, {} checksums matched, {} parked frames ({} episodes)",
                   match.running, reason, stats.saves, stats.rollbacks, stats.resimulated_frames,
                   stats.stalls, stats.checksums_matched, stats.parked_frames,
                   stats.park_episodes);
  }
  else if (TheSettings()->spectate)
  {
    NOTICE_LOG_FMT(ROLLBACK, "Link: spectated match ended at frame {} ({}): {} checksums matched",
                   match.spectate.frame, reason, match.spectate.checked);
  }
  LogLinkCounters(match, "at the end");
  Status("ended", reason);
  match.session.reset();
  match.port.reset();
  if (error)
  {
    Core::DisplayMessage(fmt::format("Match ended: {}", reason), 10000);
    // The games can't stay in step without the session: stop rather than play on apart.
    Core::QueueHostJob([](Core::System& host_system) { Core::Stop(host_system); });
  }
}
}  // namespace

bool Enabled()
{
  return TheSettings().has_value();
}

void Prestart()
{
  if (Enabled())
    BringUp(TheMatch());
}

int LocalSeat()
{
  return Enabled() ? TheSettings()->seat : 0;
}

picojson::object ModsSignal(const std::string& room, std::string_view mods)
{
  return {{"k", picojson::value("mods")},
          {"room", picojson::value(room)},
          {"key", picojson::value(std::string(mods))}};
}

bool ModsDiffer(const picojson::object& signal, const std::string& room, std::string_view mods)
{
  const auto text = [&signal](const char* name) -> const std::string* {
    const auto it = signal.find(name);
    return it != signal.end() && it->second.is<std::string>() ? &it->second.get<std::string>() :
                                                                nullptr;
  };
  const std::string* kind = text("k");
  const std::string* from = text("room");
  const std::string* key = text("key");
  return kind && *kind == "mods" && from && *from == room && key && *key != mods;
}

bool StallSendGate::Allow(const Orca::Net::Packet& packet, int peer_seat,
                          std::chrono::steady_clock::time_point now)
{
  const int newest =
      packet.pads.empty() ? -1 : packet.first_frame + static_cast<int>(packet.pads.size()) - 1;
  const int first = packet.pads.empty() ? INT_MAX : packet.first_frame;
  const int ack = (peer_seat >= 0 && peer_seat < Orca::Net::MAX_SEATS) ? packet.ack[peer_seat] :
                                                                          -1;
  if (newest >= 0 && newest < last_newest - 600)
  {
    last_newest = -1;
    last_first = INT_MAX;
    last_ack = -1;
  }
  const bool fresh = !last_sent || newest > last_newest || first < last_first || ack > last_ack ||
                     packet.checksum_frame.has_value() || packet.leaving ||
                     packet.park != last_park || packet.park_want != last_park_want ||
                     packet.park_wake != last_park_wake ||
                     packet.park_wake_pad != last_park_wake_pad;
  if (!fresh && now - *last_sent < GAP)
    return false;
  last_sent = now;
  last_newest = std::max(last_newest, newest);
  last_first = first;
  last_ack = std::max(last_ack, ack);
  last_park = packet.park;
  last_park_want = packet.park_want;
  last_park_wake = packet.park_wake;
  last_park_wake_pad = packet.park_wake_pad;
  return true;
}

namespace
{
// Ends a match that was asked to stop, and closes the game.
void StopRequested(Match& match)
{
  std::string reason;
  {
    std::lock_guard lock(s_in_mutex);
    reason = s_stop_reason.empty() ? "stopped" : s_stop_reason;
  }
  End(match, reason, false);
  Core::QueueHostJob([](Core::System& host_system) { Core::Stop(host_system); });
}
void PublishLinkStats(Match& match, int stalled_ms = 0)
{
  if (!match.session)
    return;
  const Orca::Net::Stats stats = match.session->GetStats();
  const auto link_stats = match.link.Stats(TheSettings()->peer);
  Orca::Events::LinkStats out;
  out.online = match.heard_peer;
  out.delay = stats.delay;
  out.deepest_rollback = match.stats_rbmax;
  out.stalls = stats.stalls;
  out.hitches = stats.hitches;
  out.peer_hitches = stats.peer_hitches;
  out.confirmed_frame = stats.confirmed_frame;
  out.stalled_ms = stalled_ms;
  out.waiting_seat = stalled_ms > 0 ? PeerSeat() : -1;
  if (link_stats)
  {
    out.transport = static_cast<int>(link_stats->kind);
    out.link_rtt_ms = link_stats->rtt_ms;
    out.round_trip_ms = link_stats->rtt_ms;
    out.loss_in_permille = link_stats->loss_in_permille;
    out.loss_out_permille = link_stats->loss_out_permille;
  }
  const auto now = Clock::now();
  if (!match.counters_logged)
    match.counters_logged = now;
  else if (now - *match.counters_logged >= LINK_LOG_EVERY)
  {
    match.counters_logged = now;
    LogLinkCounters(match, fmt::format("at frame {}", stats.confirmed_frame));
  }
  if (!match.stats_init)
  {
    match.stats_init = true;
    match.stats_time = now;
    match.stats_rollbacks = stats.rollbacks;
  }
  const double seconds = std::chrono::duration<double>(now - match.stats_time).count();
  if (seconds > 0)
    out.rollbacks_per_second = (stats.rollbacks - match.stats_rollbacks) / seconds;
  if (seconds >= 1.0)
  {
    match.stats_time = now;
    match.stats_rollbacks = stats.rollbacks;
    match.stats_rbmax = 0;
  }
  Orca::Events::PublishLinkStats(out);
}

void PerfBoundary(const Match& match)
{
  Orca::Perf::Boundary boundary;
  boundary.first_run = !Rollback::IsResimulating();
  boundary.excluded = !match.started || match.ended || !match.heard_peer ||
                      Core::GetIsThrottlerTempDisabled();
  boundary.held = LastFrameHeldMs() > 0;
  boundary.held_frames = LastFrameHeldFrames();
  boundary.peers = match.heard_peer ? 1 : 0;
  if (match.session)
    boundary.rerun_total = static_cast<u64>(match.session->GetStats().resimulated_frames);
  Orca::Perf::OnBoundary(boundary);
}

// ---- Early corrections ----
//
// Each frame ends in the throttle's sleep, around the boundary that reads the pads. A packet
// that proves a guess wrong used to wait out that sleep, and the re-run then came on top of the
// next frame: 3 frames of a heavy level are 15 ms or more, so that frame was a frame late. The
// boundary now holds the sleep itself (CoreTimingManager::LeaveSleepToBoundary) and starts the
// rollback as soon as the packet is here, so the re-run runs in time the machine would have slept.
//
// The pad is still read when the sleep ends. If a re-run is still going then, it is read and sent
// at the re-run's next boundary, so the other player gets it as soon as before.
//
// Host timing only: a rollback gives the same frames whenever it runs.

// How long before the end of a hold to stop waiting on the network, whose waits can end late, and
// sleep precisely instead. A packet that comes in this time is handled right after. Windows rounds
// a wait up to a whole millisecond and can wake about another late.
#ifdef _WIN32
constexpr std::chrono::microseconds HOLD_PRECISE{2500};
#else
constexpr std::chrono::microseconds HOLD_PRECISE{1500};
#endif

bool EarlyCorrections()
{
  // ORCA_LINK_EARLY=0 turns them off, to compare.
  static const bool enabled = Orca::GetEnv("ORCA_LINK_EARLY") != "0";
  return enabled;
}

// Holds a boundary that is about to sample until its target host time. Returns the Rollback step
// if a correction started instead; the re-run then ends at this boundary again, to hold what is
// left.
std::optional<Orca::Net::Step>
HoldForSample(Core::System& system, Match& match,
              const std::function<Orca::Net::Pad(int local_seat)>& local_pad)
{
  auto& timing = system.GetCoreTiming();
  auto& session = *match.session;
  if (!session.Resimulating())
    match.hold_until = timing.TakeBoundarySleep();
  // A re-run that ends past the hold, or that began after it, has made this frame late already.
  const bool late = session.Resimulating() && session.AtNewestFrame(match.running) &&
                    (!match.hold_until || Clock::now() > *match.hold_until);
  if (!match.hold_until)
  {
    if (late && EarlyCorrections())
      session.ShowFrameFirst();
    return std::nullopt;
  }
  if (!session.AtNewestFrame(match.running))
  {
    if (session.SampleOwed() && Clock::now() >= *match.hold_until)
      session.SampleInRerun(local_pad(TheSettings()->seat));
    return std::nullopt;
  }
  if (session.AwaitsSample(match.running))
  {
    while (Clock::now() < *match.hold_until)
    {
      if (auto step = session.CorrectEarly(match.running))
        return step;
      const auto left = *match.hold_until - HOLD_PRECISE - Clock::now();
      if (left <= Clock::duration::zero() || s_stop_requested ||
          Core::GetState(system) == Core::State::Stopping)
      {
        break;
      }
      const auto wait_start = Clock::now();
      match.link.WaitForPacket(std::chrono::ceil<std::chrono::microseconds>(left));
      const auto waited = Clock::now() - wait_start;
      Orca::Perf::AddSleep(waited);
      system.GetPerfMetrics().CountThrottleSleep(waited);
    }
    timing.SleepUntil(*match.hold_until);
  }
  if (late)
    session.ShowFrameFirst();
  match.hold_until.reset();
  return std::nullopt;
}

// ---- Spectator mode (ORCA_LINK_SPECTATE=1) ----
//
// Seat 0 plays both of the game's ports as a solo run does (SoloRun.h): its own controller on
// port 1 and its GameCube adapter's port 2 on port 2, reaching its game on the frame they are read,
// with no input delay and no rollback. Once the watcher's game has started it never waits on it.
// Each frame's pads, with a RAM checksum every SPECTATE_CHECKSUM_EVERY frames, go to seat 1 until
// seat 1 acks them. Seat 1 sends only acks. It plays the host's final pads a few frames behind
// (SPECTATE_BUFFER), so its picture never rolls back, and stops on a checksum that doesn't match.
//
// Wire, little-endian: 'F', u32 first frame, u8 count, count x (port 1 pad, port 2 pad), u8 n,
// n x (u32 frame, u64 checksum); and 'A', i32 the newest frame the watcher holds with every frame
// before it.

using FramePads = Match::Spectate::FramePads;

void PutLE(std::string& out, u64 value, int bytes)
{
  for (int i = 0; i < bytes; ++i)
    out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
}

u64 GetLE(const std::string& in, size_t at, int bytes)
{
  u64 value = 0;
  for (int i = 0; i < bytes; ++i)
    value |= static_cast<u64>(static_cast<u8>(in[at + i])) << (8 * i);
  return value;
}

u64 SpectateRamChecksum(Core::System& system)
{
  auto& memory = system.GetMemory();
  const std::span<const u8> mem2 =
      memory.GetEXRAM() ? std::span<const u8>(memory.GetEXRAM(), memory.GetExRamSize()) :
                          std::span<const u8>{};
  return RamChecksum({memory.GetRAM(), memory.GetRamSize()}, mem2);
}

void PublishSpectateStats(Match& match, int stalled_ms)
{
  Orca::Events::LinkStats out;
  out.online = match.heard_peer;
  out.confirmed_frame = match.running;
  out.stalled_ms = stalled_ms;
  out.waiting_seat = stalled_ms > 0 ? PeerSeat() : -1;
  if (const auto link_stats = match.link.Stats(TheSettings()->peer))
  {
    out.transport = static_cast<int>(link_stats->kind);
    out.link_rtt_ms = link_stats->rtt_ms;
    out.round_trip_ms = link_stats->rtt_ms;
    out.loss_in_permille = link_stats->loss_in_permille;
    out.loss_out_permille = link_stats->loss_out_permille;
  }
  Orca::Events::PublishLinkStats(out);
}

// Frame `frame` runs with `pads`: the game's pads, the recording and the replay's RAM watch.
void SpectatePlay(Core::System& system, Match& match, int frame, const FramePads& pads,
                  u64 checksum)
{
  const Orca::Net::Pads all{pads[0], pads[1], Orca::Net::UNPLUGGED_PAD, Orca::Net::UNPLUGGED_PAD};
  match.port->SetPads(frame, all);
  match.watch.Sample(system, frame);
  match.watch.Write(frame + 1);
  if (match.record.IsOpen())
  {
    if (const auto ng = PodraceReplay::ReadLsw1NewGameFlag(system))
    {
      if (match.spectate_prev_new_game && *match.spectate_prev_new_game == 0 && *ng != 0)
      {
        if (!match.seen_new_game && frame < PodraceReplay::kFirstRunGraceFrames)
        {
          match.seen_new_game = true;
          match.record.NoteNewGame();
        }
        else
        {
          match.seen_new_game = true;
          Rollback::MachineImage image;
          if (PodraceReplay::CaptureState(system, &image))
          {
            const std::string next =
                match.record.Split(PodraceReplay::NowUnix(), std::move(image));
            if (!next.empty())
            {
              match.replay_base = frame;
              ReportReplay(next);
            }
          }
        }
      }
      match.spectate_prev_new_game = *ng;
    }
    if (const auto progress = PodraceReplay::ReadLsw1Progress(system))
      match.record.NoteProgress(*progress);
    if (!match.record.WriteFrame(frame - match.replay_base, all, checksum))
    {
      ERROR_LOG_FMT(ROLLBACK, "Link: couldn't write the run's recording; it stops at frame {}",
                    frame);
      match.record.Close();
    }
    else
    {
      match.recorded = frame + 1;
    }
  }
  match.running = frame;
  match.spectate.frame = frame + 1;
}

// Host: the frames the watcher hasn't acked, from the oldest, as many as fit one packet.
void SpectateSend(Match& match)
{
  const Match::Spectate& sp = match.spectate;
  const int count =
      std::min(static_cast<int>(sp.unacked.size()), SPECTATE_FRAMES_PER_PACKET);
  if (count == 0)
    return;
  std::string out;
  out.reserve(8 + count * 16 + SPECTATE_CHECKSUMS_PER_PACKET * 12);
  out.push_back(SPECTATE_FRAMES);
  PutLE(out, static_cast<u32>(sp.unacked_first), 4);
  out.push_back(static_cast<char>(count));
  for (int i = 0; i < count; ++i)
  {
    for (const Orca::Net::Pad& pad : sp.unacked[i])
      out.append(reinterpret_cast<const char*>(pad.data()), pad.size());
  }
  const auto first = sp.checksums.lower_bound(sp.unacked_first);
  const auto last = sp.checksums.lower_bound(sp.unacked_first + count);
  const int n = std::min(static_cast<int>(std::distance(first, last)),
                         SPECTATE_CHECKSUMS_PER_PACKET);
  out.push_back(static_cast<char>(n));
  auto it = first;
  for (int i = 0; i < n; ++i, ++it)
  {
    PutLE(out, static_cast<u32>(it->first), 4);
    PutLE(out, it->second, 8);
  }
  match.link.Send(out, PeerSeat());
}

std::optional<int> SpectateHost(Core::System& system, Match& match,
                                const std::function<Orca::Net::Pad(int local_seat)>& local_pad)
{
  Match::Spectate& sp = match.spectate;
  const auto drain = [&] {
    for (const DirectLink::Received& received : match.link.Receive())
    {
      const std::string& in = received.payload;
      if (received.slot != PeerSeat() || in.size() != 5 || in[0] != SPECTATE_ACK)
        continue;
      sp.last_heard = Clock::now();
      if (!match.heard_peer)
      {
        match.heard_peer = true;
        Status("playing");
      }
      const int ack = static_cast<s32>(static_cast<u32>(GetLE(in, 1, 4)));
      while (!sp.unacked.empty() && sp.unacked_first <= ack)
      {
        sp.unacked.pop_front();
        ++sp.unacked_first;
      }
      sp.checksums.erase(sp.checksums.begin(), sp.checksums.upper_bound(ack));
    }
  };
  drain();

  // The first frame waits for the watcher's game to start, as a link run's waits for its
  // partner's first input, so the watcher doesn't start out behind.
  if (!match.heard_peer)
  {
    const auto start = Clock::now();
    while (!match.heard_peer)
    {
      if (s_stop_requested)
      {
        StopRequested(match);
        return std::nullopt;
      }
      if (Core::GetState(system) == Core::State::Stopping)
      {
        End(match, "stopped", false);
        return std::nullopt;
      }
      if (Clock::now() - start > FIRST_INPUT_WAIT)
      {
        End(match, "the other player's game didn't start", true);
        return std::nullopt;
      }
      match.link.WaitForPacket(std::chrono::milliseconds(1));
      drain();
    }
    match.port->ResetPacing();
  }

  const int frame = sp.frame;
  FramePads pads{};
  if (frame >= SPECTATE_NEUTRAL_FRAMES)
  {
    pads[0] = local_pad(0);
    pads[1] = SoloRun::PortTwoPad();
  }
  u64 checksum = 0;
  if (frame % SPECTATE_CHECKSUM_EVERY == 0)
    checksum = SpectateRamChecksum(system);
  SpectatePlay(system, match, frame, pads, checksum);

  // A watcher quiet for longer than it waits for the host has ended its game (it left, or lost
  // the link): the host plays on alone and stops keeping frames for it.
  if (!sp.watcher_gone && sp.last_heard && Clock::now() - *sp.last_heard > 2 * PEER_SILENCE)
  {
    sp.watcher_gone = true;
    sp.unacked.clear();
    sp.checksums.clear();
    NOTICE_LOG_FMT(ROLLBACK, "Link: the watcher stopped answering at frame {}; playing on", frame);
  }
  if (sp.watcher_gone)
  {
    if (frame % 60 == 0)
      PublishSpectateStats(match, 0);
    return std::nullopt;
  }
  if (frame % SPECTATE_CHECKSUM_EVERY == 0)
    sp.checksums[frame] = checksum;
  if (sp.unacked.empty())
    sp.unacked_first = frame;
  sp.unacked.push_back(pads);
  SpectateSend(match);
  if (frame % 60 == 0)
    PublishSpectateStats(match, 0);
  return std::nullopt;
}

std::optional<int> SpectateWatcher(Core::System& system, Match& match)
{
  Match::Spectate& sp = match.spectate;
  const auto drain = [&] {
    for (const DirectLink::Received& received : match.link.Receive())
    {
      const std::string& in = received.payload;
      if (received.slot != PeerSeat() || in.size() < 7 || in[0] != SPECTATE_FRAMES)
        continue;
      const int first = static_cast<int>(GetLE(in, 1, 4));
      const int count = static_cast<u8>(in[5]);
      const size_t sums_at = 6 + static_cast<size_t>(count) * 16;
      if (first < 0 || in.size() < sums_at + 1)
        continue;
      const int sums = static_cast<u8>(in[sums_at]);
      if (in.size() != sums_at + 1 + static_cast<size_t>(sums) * 12)
        continue;
      sp.last_heard = Clock::now();
      if (!match.heard_peer)
      {
        match.heard_peer = true;
        Status("playing");
      }
      for (int i = 0; i < count; ++i)
      {
        if (first + i < sp.frame)
          continue;
        FramePads pads;
        for (int port = 0; port < 2; ++port)
          std::copy_n(in.data() + 6 + i * 16 + port * 8, 8, pads[port].data());
        sp.received.try_emplace(first + i, pads);
      }
      for (int i = 0; i < sums; ++i)
      {
        const size_t at = sums_at + 1 + static_cast<size_t>(i) * 12;
        const int sum_frame = static_cast<int>(GetLE(in, at, 4));
        if (sum_frame >= sp.frame)
          sp.checksums.try_emplace(sum_frame, GetLE(in, at + 4, 8));
      }
    }
  };
  // Frames in hand from the next one on, with none missing.
  const auto in_hand = [&] {
    int n = 0;
    for (auto it = sp.received.find(sp.frame); it != sp.received.end() && it->first == sp.frame + n;
         ++it)
    {
      ++n;
    }
    return n;
  };
  const auto ack = [&] {
    const int through = sp.frame + in_hand() - 1;
    const auto now = Clock::now();
    if (through == sp.last_ack_sent && now - sp.ack_time < SPECTATE_ACK_EVERY)
      return;
    std::string out;
    out.push_back(SPECTATE_ACK);
    PutLE(out, static_cast<u32>(through), 4);
    match.link.Send(out, PeerSeat());
    sp.last_ack_sent = through;
    sp.ack_time = now;
  };
  drain();
  ack();

  // Run dry, wait for a few frames in hand before going on, so one late packet doesn't make
  // every following frame wait too.
  int have = in_hand();
  if (have == 0)
    sp.buffering = true;
  const int need = sp.buffering ? SPECTATE_BUFFER : 1;
  if (have < need)
  {
    const auto start = Clock::now();
    auto published = start;
    bool shown = false;
    while ((have = in_hand()) < need)
    {
      if (s_stop_requested)
      {
        StopRequested(match);
        return std::nullopt;
      }
      if (Core::GetState(system) == Core::State::Stopping)
      {
        End(match, "stopped", false);
        return std::nullopt;
      }
      const auto now = Clock::now();
      if (now - sp.last_heard.value_or(start) > (match.heard_peer ? PEER_SILENCE : FIRST_INPUT_WAIT))
      {
        End(match,
            match.heard_peer ? "the other player stopped answering" :
                               "the other player's game didn't start",
            true);
        return std::nullopt;
      }
      if (match.heard_peer && now - start > SPECTATE_BANNER_DELAY &&
          now - published > std::chrono::milliseconds(10))
      {
        published = now;
        shown = true;
        const int stalled_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count());
        PublishSpectateStats(match, stalled_ms);
        Orca::Events::NotifyStall(stalled_ms);
      }
      match.link.WaitForPacket(std::chrono::milliseconds(1));
      drain();
      ack();
    }
    if (shown)
      PublishSpectateStats(match, 0);
    sp.buffering = false;
    match.port->ResetPacing();
  }

  // Far behind (after a hitch here, or the link coming back): run unseen at full speed until
  // only the buffer is left.
  if (!match.port->CatchingUp() && have > SPECTATE_CATCHUP_START)
    match.port->SetCatchingUp(true);
  else if (match.port->CatchingUp() && have <= SPECTATE_BUFFER)
    match.port->SetCatchingUp(false);

  const int frame = sp.frame;
  u64 checksum = 0;
  if (frame % SPECTATE_CHECKSUM_EVERY == 0)
  {
    checksum = SpectateRamChecksum(system);
    // Frame 0 is before either game has run a frame of the session; the replay player skips it too.
    if (const auto it = sp.checksums.find(frame); it != sp.checksums.end() && frame > 0)
    {
      if (it->second != checksum)
      {
        End(match,
            fmt::format("the games no longer match (desync at frame {}: {:016x} here, {:016x} "
                        "there)",
                        frame, checksum, it->second),
            true);
        return std::nullopt;
      }
      ++sp.checked;
    }
  }
  sp.checksums.erase(sp.checksums.begin(), sp.checksums.upper_bound(frame));
  const FramePads pads = sp.received.extract(frame).mapped();
  SpectatePlay(system, match, frame, pads, checksum);
  if (!match.port->CatchingUp() && frame % 60 == 0)
    PublishSpectateStats(match, 0);
  return std::nullopt;
}
}  // namespace

std::optional<int> OnBoundary(Core::System& system,
                              const std::function<Orca::Net::Pad(int local_seat)>& local_pad)
{
  Match& match = TheMatch();
  if (!match.started)
    Start(system, match);
  if (match.ended || !match.port)
    return std::nullopt;

  if (s_stop_requested)
  {
    StopRequested(match);
    return std::nullopt;
  }

  PerfBoundary(match);

  if (TheSettings()->spectate)
  {
    return TheSettings()->seat == 0 ? SpectateHost(system, match, local_pad) :
                                      SpectateWatcher(system, match);
  }

  const auto now = Clock::now();
  if (now - match.last_rtt_sample >= RTT_SAMPLE_PERIOD)
  {
    match.last_rtt_sample = now;
    if (const auto link_stats = match.link.Stats(TheSettings()->peer);
        link_stats && link_stats->kind != Orca::Net::LinkKind::Relay && link_stats->rtt_ms >= 0)
    {
      match.session->OnRoundTrip(link_stats->rtt_ms);
    }
  }
  if (match.last_return && now - *match.last_return > HITCH_TIME)
  {
    const auto held = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double, std::milli>(LastFrameHeldMs()));
    if (now - *match.last_return - held > HITCH_TIME)
      match.session->OnLocalHitch();
    else
      match.session->OnLoadHitch();
  }

  const std::optional<Orca::Net::Step> early = HoldForSample(system, match, local_pad);

  const int seat = TheSettings()->seat;
  if (match.park_enabled && match.heard_peer && match.session->PeerSeatParked())
  {
    if (const auto last_rx = match.transport->LastReceived();
        last_rx && now - *last_rx > PEER_SILENCE)
    {
      End(match, "the other player stopped answering", true);
      return std::nullopt;
    }
  }
  if (match.park_enabled && !early && match.session->AtNewestFrame(match.running) &&
      match.park_policy_frame != match.session->CurrentFrame())
  {
    match.park_policy_frame = match.session->CurrentFrame();
    const std::optional<int> dropped = Orca::Lsw1::DroppedOutSeat(system);
    if (dropped && *dropped == match.last_dropped_seat)
    {
      ++match.dropped_seat_streak;
    }
    else
    {
      match.last_dropped_seat = dropped.value_or(-1);
      match.dropped_seat_streak = dropped ? 1 : 0;
    }
    const Orca::Net::Pad raw_pad = local_pad(seat);
    const u8 wake_bits = raw_pad[0] & WAKE_BUTTONS_HI;
    if (match.session->LocalSeatParked() && wake_bits != 0)
    {
      Orca::Net::Pad merged = raw_pad;
      if (match.latched_wake_pad)
        merged[0] |= (*match.latched_wake_pad)[0] & WAKE_BUTTONS_HI;
      match.latched_wake_pad = merged;
    }
    if (!match.session->LocalSeatParked() || match.session->ParkUntilFrame() != Orca::Net::NEVER)
      match.latched_wake_pad.reset();
    const bool local_wants_wake =
        wake_bits != 0 || match.latched_wake_pad.has_value() || !dropped || *dropped != seat;
    if (local_wants_wake && match.session->LocalSeatParked())
    {
      match.wake_cooldown_until =
          std::max(match.wake_cooldown_until, match.session->CurrentFrame() + PARK_WAKE_COOLDOWN_FRAMES);
    }
    const bool local_can_park = dropped && *dropped == seat &&
                                match.dropped_seat_streak >= PARK_STABLE_FRAMES &&
                                match.session->CurrentFrame() >= match.wake_cooldown_until &&
                                !local_wants_wake;
    const bool peer_can_park = dropped && *dropped == PeerSeat();
    match.session->SetParkPolicy(local_can_park, peer_can_park, local_wants_wake,
                                 match.latched_wake_pad);
  }
  const int running_before = match.running;
  bool gave_up = false;
  bool stall_shown = false;
  const auto step_start = Clock::now();
  auto stall_published = step_start;
  std::chrono::nanoseconds waited{};
  std::optional<Orca::Perf::StepScope> perf_scope;
  perf_scope.emplace();
  const Orca::Net::Step step =
      early ?
          *early :
          StepSessionWithWait(
              *match.session, *match.port, match.running, [&] { return local_pad(seat); },
              [&] {
                const auto poll_time = Clock::now();
                if (match.park_enabled && match.session->LocalSeatParked())
                {
                  const Orca::Net::Pad poll_pad = local_pad(seat);
                  if ((poll_pad[0] & WAKE_BUTTONS_HI) != 0)
                  {
                    Orca::Net::Pad merged = poll_pad;
                    if (match.latched_wake_pad)
                      merged[0] |= (*match.latched_wake_pad)[0] & WAKE_BUTTONS_HI;
                    match.latched_wake_pad = merged;
                    match.wake_cooldown_until =
                        std::max(match.wake_cooldown_until,
                                 match.session->CurrentFrame() + PARK_WAKE_COOLDOWN_FRAMES);
                    match.session->SetParkPolicy(false, false, true, match.latched_wake_pad);
                  }
                }
                const bool suppress_park_banner =
                    match.session->ParkWaiting() && poll_time - step_start < PARK_WAIT_BANNER_DELAY;
                if (!suppress_park_banner &&
                    poll_time - stall_published > std::chrono::milliseconds(10))
                {
                  stall_published = poll_time;
                  stall_shown = true;
                  const int stalled_ms = static_cast<int>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(poll_time - step_start)
                          .count());
                  PublishLinkStats(match, stalled_ms);
                  Orca::Events::NotifyStall(stalled_ms);
                }
                return s_stop_requested || Core::GetState(system) == Core::State::Stopping;
              },
              std::chrono::microseconds{1000},
              [&](std::chrono::microseconds wait) { match.link.WaitForPacket(wait); },
              match.heard_peer ? PEER_SILENCE : FIRST_INPUT_WAIT, &gave_up, &waited);
  perf_scope.reset();
  Orca::Perf::AddWait(waited);
  match.last_return = Clock::now();
  if (stall_shown)
    PublishLinkStats(match, 0);

  if (step.kind == Orca::Net::StepKind::Ended && s_stop_requested)
  {
    StopRequested(match);
    return std::nullopt;
  }
  if (step.kind == Orca::Net::StepKind::Ended)
  {
    const std::string reason = gave_up ? "the other player stopped answering" :
                               !match.session->Error().empty() ? match.session->Error() :
                                                                 "stopped";
    End(match, reason, gave_up || !match.session->Error().empty());
    return std::nullopt;
  }
  if (step.kind == Orca::Net::StepKind::Run || step.kind == Orca::Net::StepKind::Rollback)
  {
    if (!match.heard_peer && match.session->GetStats().confirmed_frame >= 0)
    {
      match.heard_peer = true;
      Status("playing");
    }
    for (const std::string& note : match.session->TakeDelayNotes())
      NOTICE_LOG_FMT(ROLLBACK, "Link: {}", note);
    if (step.kind == Orca::Net::StepKind::Rollback)
    {
      const int depth = running_before - step.frame + 1;
      Orca::Perf::NoteRollback(depth);
      match.stats_rbmax = std::max(match.stats_rbmax, depth);
    }
    match.running = step.frame;
    if (match.park_enabled)
    {
      const bool parked_now = match.session->AnySeatParked();
      const bool local_parked = match.session->LocalSeatParked();
      if (parked_now != match.was_parked)
      {
        match.was_parked = parked_now;
        match.was_local_parked = local_parked;
        if (parked_now)
        {
          NOTICE_LOG_FMT(ROLLBACK, "Link: frame {}: player {} dropped out; pausing rollback ({})",
                         step.frame, (local_parked ? seat : PeerSeat()) + 1,
                         local_parked ? "watching live" : "solo active");
        }
        else
        {
          const Orca::Net::Stats& stats = match.session->GetStats();
          NOTICE_LOG_FMT(ROLLBACK,
                         "Link: frame {}: resuming rollback (epoch {}, {} parked frames total)",
                         step.frame, match.session->ParkEpoch(), stats.parked_frames);
        }
      }
      if (match.session->ParkUnparking())
      {
        const int buffered = match.session->ParkBufferedFrames();
        if (!match.port->CatchingUp() && buffered > 1)
          match.port->SetCatchingUp(true);
        else if (match.port->CatchingUp() && buffered <= 1)
          match.port->SetCatchingUp(false);
      }
      else if (local_parked)
      {
        const int buffered = match.session->ParkBufferedFrames();
        if (!match.port->CatchingUp() && buffered > PARK_CATCHUP_START_BUFFERED)
          match.port->SetCatchingUp(true);
        else if (match.port->CatchingUp() && buffered <= PARK_CATCHUP_STOP_BUFFERED)
          match.port->SetCatchingUp(false);
      }
      else if (match.port->CatchingUp())
      {
        match.port->SetCatchingUp(false);
      }
    }
    if (step.kind == Orca::Net::StepKind::Rollback)
    {
      match.new_game_samples.erase(match.new_game_samples.lower_bound(step.frame),
                                   match.new_game_samples.end());
      match.pending_splits.erase(match.pending_splits.lower_bound(step.frame),
                                 match.pending_splits.end());
      match.progress_samples.erase(match.progress_samples.lower_bound(step.frame),
                                   match.progress_samples.end());
    }
    if (step.kind == Orca::Net::StepKind::Run && !match.session->Resimulating())
      PublishLinkStats(match, 0);
    if (step.kind == Orca::Net::StepKind::Run)
    {
      match.watch.Sample(system, step.frame);
      if (match.record.IsOpen())
      {
        if (const auto progress = PodraceReplay::ReadLsw1Progress(system))
          match.progress_samples[step.frame] = *progress;
        if (const auto ng = PodraceReplay::ReadLsw1NewGameFlag(system))
        {
          const auto prev = match.new_game_samples.find(step.frame - 1);
          match.new_game_samples[step.frame] = *ng;
          if (prev != match.new_game_samples.end() && prev->second == 0 && *ng != 0)
          {
            Rollback::MachineImage image;
            if (PodraceReplay::CaptureState(system, &image))
              match.pending_splits[step.frame] = std::move(image);
          }
          else
          {
            match.pending_splits.erase(step.frame);
          }
        }
      }
    }
    Record(match);
    match.watch.Write(match.session->FinalFrame());
    if (step.kind == Orca::Net::StepKind::Run && step.frame > 0 && step.frame % 3600 == 0 &&
        !match.session->Resimulating())
    {
      const Orca::Net::Stats& stats = match.session->GetStats();
      NOTICE_LOG_FMT(ROLLBACK,
                     "Link: frame {}: {} rollbacks ({} early), {} re-run frames, deepest {}, "
                     "{} stalls, {} checksums matched, round trip median {} ms",
                     step.frame, stats.rollbacks, stats.early_rollbacks, stats.resimulated_frames,
                     stats.deepest_rollback, stats.stalls, stats.checksums_matched,
                     stats.rtt_median);
    }
  }
  if (step.kind == Orca::Net::StepKind::Rollback)
    return step.frame;
  // A new frame: its sleep waits at the boundary it ends at, where a packet can be acted on. Not
  // where nothing is guessed (a player parked, a catch-up) or before the other player is here.
  if (EarlyCorrections() && match.heard_peer && !match.session->Resimulating() &&
      !match.session->AnySeatParked() && !match.port->CatchingUp())
  {
    system.GetCoreTiming().LeaveSleepToBoundary();
  }
  return std::nullopt;
}

}  // namespace Rollback::LinkMatch
