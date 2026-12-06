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
#include <thread>
#include <algorithm>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include <fmt/format.h>
#include <picojson.h>

#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Core/Core.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/DirectLink.h"
#include "Core/Orca/Session/YouGameRoom.h"
#include "Core/Orca/UX/Overlay.h"
#include "Core/Rollback/Loopback.h"
#include "Core/Rollback/RamWatch.h"
#include "Core/Rollback/SessionPort.h"
#include "Core/System.h"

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
// Once playing: how long a silent peer holds the game before the match ends.
constexpr std::chrono::milliseconds PEER_SILENCE{15'000};

struct Settings
{
  int seat = -1;
  std::string me;
  std::string peer;
  std::string room;
  int delay = 2;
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

// The launcher asked the game to end the match (lk {"stop":"<reason>"}): its player pressed Stop,
// or the other player's game already ended.
std::atomic<bool> s_stop_requested{false};
std::string s_stop_reason;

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
    {
      std::lock_guard lock(s_in_mutex);
      s_stop_reason = stop->second.is<std::string>() ? stop->second.get<std::string>() : "stopped";
    }
    s_stop_requested = true;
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
        packets.push_back(std::move(packet));
      }
    }
    return packets;
  }

  bool Connected() const override { return true; }

private:
  DirectLink& m_link;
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
  bool ended = false;
  bool heard_peer = false;
  int running = -1;
  // ORCA_LINK_RECORD=<file>: the run's final pads, for re-rendering it offline (Record).
  File::IOFile record;
  int recorded = 0;
  // ORCA_LINK_WATCH=<ranges> with ORCA_LINK_WATCH_OUT=<file>: RAM the launcher splits replays by.
  RamWatch watch;
  Clock::time_point linked_logged{};
  Orca::Net::LinkKind last_kind = Orca::Net::LinkKind::Relay;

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
  const Settings& s = *TheSettings();
  while (!match.stop.load())
  {
    std::deque<picojson::object> in;
    {
      std::lock_guard lock(s_in_mutex);
      in.swap(s_in);
    }
    for (const picojson::object& signal : in)
      match.link.OnSignal(s.peer, signal);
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

void Start(Core::System& system, Match& match)
{
  const Settings& s = *TheSettings();
  match.started = true;
  std::thread(ReadStdin).detach();

  // The overlay's frame meter (ORCA_LINK_PERF=off|fps|detailed): the launcher's choice, off unless
  // asked for.
  const char* perf = std::getenv("ORCA_LINK_PERF");
  const std::string perf_mode = perf ? perf : "off";
  Orca::UX::SetPerf(perf_mode == "fps"      ? Orca::UX::Perf::Fps :
                    perf_mode == "detailed" ? Orca::UX::Perf::Detailed :
                                              Orca::UX::Perf::Off);

  Orca::Net::DirectOptions options = Orca::Net::DirectOptionsFromEnv().value_or(Orca::Net::DirectOptions{});
  options.me = s.me;
  options.room = s.room;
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
  match.pump = std::thread([&match] { Pump(match); });

  Orca::Net::Config config;
  config.seats = 2;
  config.local_seat = s.seat;
  config.input_delay = s.delay > 0 ? s.delay : 2;
  if (s.delay > 0)
    config.fixed_delay = s.delay;
  match.transport = std::make_unique<LinkTransport>(match.link);
  match.port = std::make_unique<RingPort>(system, config.max_rollback, false);
  match.session = std::make_unique<Orca::Net::Session>(config, *match.port, *match.transport);
  if (const std::string record = Orca::GetEnv("ORCA_LINK_RECORD"); !record.empty())
  {
    if (match.record.Open(record, "wb"))
      NOTICE_LOG_FMT(ROLLBACK, "Link: recording the run to {}", record);
    else
      ERROR_LOG_FMT(ROLLBACK, "Link: couldn't open {} to record the run", record);
  }
  if (const std::string out = Orca::GetEnv("ORCA_LINK_WATCH_OUT"); !out.empty())
    match.watch.Open(Orca::GetEnv("ORCA_LINK_WATCH"), out);
  NOTICE_LOG_FMT(ROLLBACK, "Link: match {} as port {} with {}, input delay {}", s.room, s.seat + 1,
                 s.peer, s.delay > 0 ? fmt::to_string(s.delay) : "adaptive");
  Status("linking");
}

// ORCA_LINK_RECORD: appends the frames that became final, both seats' pads and this machine's RAM
// checksums, as a YG_PADREC recording. YG_LOOPBACK plays it back through a session against a
// virtual remote, checking the checksums, so a run can be rendered again at any quality
// (ORCA.md, "Recording a run").
void Record(Match& match)
{
  if (!match.record.IsOpen() || !match.session)
    return;
  const Orca::Net::Session& session = *match.session;
  const auto& checksums = session.LocalChecksums();
  bool wrote = false;
  while (match.recorded < session.FinalFrame())
  {
    const Orca::Net::Pads* pads = session.LoggedPads(match.recorded);
    if (!pads)
      break;
    const auto checksum = checksums.find(match.recorded);
    const std::string line = Loopback::FormatRecordedFrame(
        match.recorded, *pads, checksum != checksums.end() ? checksum->second : 0);
    if (!match.record.WriteString(line))
    {
      ERROR_LOG_FMT(ROLLBACK, "Link: couldn't write the run's recording; it stops at frame {}",
                    match.recorded);
      match.record.Close();
      return;
    }
    ++match.recorded;
    wrote = true;
  }
  if (wrote)
    match.record.Flush();
}

void End(Match& match, const std::string& reason, bool error)
{
  if (match.ended)
    return;
  match.ended = true;
  Record(match);
  if (match.session)
    match.watch.Write(match.session->FinalFrame());
  match.watch.Close();
  if (match.record.IsOpen())
  {
    match.record.Close();
    NOTICE_LOG_FMT(ROLLBACK, "Link: recorded {} frames", match.recorded);
  }
  if (match.session)
  {
    const Orca::Net::Stats& stats = match.session->GetStats();
    NOTICE_LOG_FMT(ROLLBACK,
                   "Link: match ended at frame {} ({}): {} rollbacks, {} re-run frames, {} stalls, "
                   "{} checksums matched",
                   match.running, reason, stats.rollbacks, stats.resimulated_frames, stats.stalls,
                   stats.checksums_matched);
  }
  if (const auto link = match.link.Stats(TheSettings()->peer))
  {
    NOTICE_LOG_FMT(
        ROLLBACK,
        "Link: {} links built (last: {}), {} {}{}{}; this link's packets: {} sent, the "
        "peer got {}; the peer sent {}, {} arrived; {} refused, {} over the rate",
        link->builds, link->reason.empty() ? "-" : link->reason,
        link->kind == Orca::Net::LinkKind::Relay ? "down" :
        link->kind == Orca::Net::LinkKind::Turn  ? "relay" :
                                                   "direct",
        link->pair.empty() ? "?" : link->pair, link->family.empty() ? "" : " " + link->family,
        link->v4_only ? ", IPv4 only" : "", link->packets_sent, link->peer_received,
        link->peer_sent, link->packets_received, link->auth_drops + link->replays, link->floods);
  }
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

int LocalSeat()
{
  return Enabled() ? TheSettings()->seat : 0;
}

namespace
{
// Ends the match the launcher asked to stop, and closes the game.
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
}  // namespace

std::optional<int> OnBoundary(Core::System& system,
                              const std::function<Orca::Net::Pad(int local_seat)>& local_pad)
{
  Match& match = TheMatch();
  if (!match.started)
    Start(system, match);
  if (match.ended || !match.session)
    return std::nullopt;

  if (s_stop_requested)
  {
    StopRequested(match);
    return std::nullopt;
  }

  const int seat = TheSettings()->seat;
  bool gave_up = false;
  const Orca::Net::Step step = StepSession(
      *match.session, *match.port, match.running, [&] { return local_pad(seat); },
      [&] { return s_stop_requested || Core::GetState(system) == Core::State::Stopping; },
      std::chrono::microseconds{1000}, match.heard_peer ? PEER_SILENCE : FIRST_INPUT_WAIT,
      &gave_up);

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
    match.running = step.frame;
    if (step.kind == Orca::Net::StepKind::Run)
      match.watch.Sample(system, step.frame);
    Record(match);
    match.watch.Write(match.session->FinalFrame());
    if (step.kind == Orca::Net::StepKind::Run && step.frame > 0 && step.frame % 3600 == 0 &&
        !match.session->Resimulating())
    {
      const Orca::Net::Stats& stats = match.session->GetStats();
      NOTICE_LOG_FMT(ROLLBACK,
                     "Link: frame {}: {} rollbacks, {} re-run frames, deepest {}, {} stalls, {} "
                     "checksums matched, round trip median {} ms",
                     step.frame, stats.rollbacks, stats.resimulated_frames, stats.deepest_rollback,
                     stats.stalls, stats.checksums_matched, stats.rtt_median);
    }
  }
  if (step.kind == Orca::Net::StepKind::Rollback)
    return step.frame;
  return std::nullopt;
}

}  // namespace Rollback::LinkMatch
