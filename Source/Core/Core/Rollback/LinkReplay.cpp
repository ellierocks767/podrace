// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/LinkReplay.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <picojson.h>

#include "Common/Logging/Log.h"
#include "Core/Core.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/Session.h"
#include "Core/Rollback/Loopback.h"
#include "Core/Rollback/RamWatch.h"
#include "Core/Rollback/SessionPort.h"
#include "Core/System.h"

namespace Rollback::LinkReplay
{
namespace
{
// The recording's pads reach the session this many frames ahead, as a link run's own input does.
constexpr int DELAY = 2;
// LinkMatch's sessions checksum every 60 frames (Config::checksum_every), so the recording has one
// every 60 frames.
constexpr int CHECKSUM_EVERY = 60;

struct Settings
{
  std::string path;
  int from = 0;
  int to = -1;
};

std::optional<Settings> SettingsFromEnv()
{
  if (!Orca::SessionActive() || Orca::GetEnv("ORCA_LINK") == "1")
    return std::nullopt;
  Settings s;
  s.path = Orca::GetEnv("ORCA_LINK_REPLAY");
  if (s.path.empty())
    return std::nullopt;
  if (const std::string from = Orca::GetEnv("ORCA_LINK_REPLAY_FROM"); !from.empty())
    s.from = std::max(0, std::atoi(from.c_str()));
  if (const std::string to = Orca::GetEnv("ORCA_LINK_REPLAY_TO"); !to.empty())
    s.to = std::atoi(to.c_str());
  return s;
}

const std::optional<Settings>& TheSettings()
{
  static const std::optional<Settings> settings = SettingsFromEnv();
  return settings;
}

void Status(const std::string& word, const std::string& detail = {})
{
  picojson::object message;
  message["status"] = picojson::value(word);
  if (!detail.empty())
    message["detail"] = picojson::value(detail);
  const std::string line = fmt::format("lk {}\n", picojson::value(message).serialize());
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fflush(stdout);
}

struct Player
{
  std::vector<Loopback::RecordedFrame> recording;
  std::unique_ptr<Loopback::VirtualRemote> remote;
  std::unique_ptr<RingPort> port;
  std::unique_ptr<Orca::Net::Session> session;
  RamWatch watch;
  bool started = false;
  bool ended = false;
  bool seeking = false;
  // The first Seek reports "playing" even when the replay starts at frame 0 and never seeks.
  bool reported = false;
  int running = -1;
};

Player& ThePlayer()
{
  static Player player;
  return player;
}

void Start(Core::System& system, Player& player)
{
  const Settings& s = *TheSettings();
  player.started = true;
  player.recording = Loopback::LoadRecording(s.path);
  if (player.recording.empty())
  {
    ERROR_LOG_FMT(ROLLBACK, "Replay: no usable recording in {}", s.path);
    player.ended = true;
    Status("ended", "the replay file is missing or damaged");
    Core::QueueHostJob([](Core::System& host_system) { Core::Stop(host_system); });
    return;
  }
  Orca::Net::Config config;
  config.seats = 2;
  config.local_seat = 0;
  config.input_delay = DELAY;
  config.max_delay = DELAY;
  config.checksum_every = CHECKSUM_EVERY;
  player.remote = std::make_unique<Loopback::VirtualRemote>(player.recording, std::vector<int>{1},
                                                            0, 0, 0, DELAY, CHECKSUM_EVERY);
  player.port = std::make_unique<RingPort>(system, config.max_rollback, false);
  player.session = std::make_unique<Orca::Net::Session>(config, *player.port, *player.remote);
  if (const std::string out = Orca::GetEnv("ORCA_LINK_WATCH_OUT"); !out.empty())
    player.watch.Open(Orca::GetEnv("ORCA_LINK_WATCH"), out);
  NOTICE_LOG_FMT(ROLLBACK, "Replay: {} frames from {}, from frame {}{}", player.recording.size(),
                 s.path, s.from, s.to >= 0 ? fmt::format(" to {}", s.to) : "");
}

void End(Player& player, const std::string& reason, bool error)
{
  if (player.ended)
    return;
  player.ended = true;
  if (player.session)
  {
    const Orca::Net::Stats& stats = player.session->GetStats();
    NOTICE_LOG_FMT(ROLLBACK, "Replay: ended at frame {} ({}): {} checksums matched{}",
                   player.running, reason, stats.checksums_matched,
                   error ? " (error)" : "");
    // A drifted replay's RAM isn't the run's: keep only what was checked.
    if (!error)
      player.watch.Write(player.session->FinalFrame());
  }
  player.watch.Close();
  Status("ended", reason);
  player.session.reset();
  player.port.reset();
  player.remote.reset();
  if (error)
    Core::DisplayMessage(fmt::format("Replay stopped: {}", reason), 10000);
  Core::QueueHostJob([](Core::System& host_system) { Core::Stop(host_system); });
}

void Seek(Player& player, bool seeking)
{
  if (seeking == player.seeking && player.reported)
    return;
  player.reported = true;
  player.seeking = seeking;
  // Catching up: unthrottled, unseen and silent (RingPort::SetCatchingUp), as a joiner does.
  player.port->SetCatchingUp(seeking);
  if (!seeking)
    Status("playing");
}
}  // namespace

bool Enabled()
{
  return TheSettings().has_value();
}

std::optional<int> OnBoundary(Core::System& system)
{
  Player& player = ThePlayer();
  if (!player.started)
    Start(system, player);
  if (player.ended || !player.session)
    return std::nullopt;

  const Settings& s = *TheSettings();
  // The stand-in player's clock moves on first runs only, as YG_LOOPBACK's does.
  if (!player.port->Resimulating())
    player.remote->Tick();
  const std::size_t target = static_cast<std::size_t>(player.running + 1 + DELAY);
  const Orca::Net::Pad local =
      target < player.recording.size() ? player.recording[target].pads[0] : Orca::Net::Pad{};
  bool past_end = false;
  bool gave_up = false;
  const Orca::Net::Step step = StepSession(
      *player.session, *player.port, player.running, [&local] { return local; },
      [&] {
        past_end = player.remote->Exhausted();
        player.remote->TickWhileWaiting();
        return past_end || Core::GetState(system) == Core::State::Stopping;
      },
      std::chrono::microseconds{0}, std::chrono::milliseconds{5000}, &gave_up);

  if (step.kind == Orca::Net::StepKind::Ended)
  {
    if (past_end)
      End(player, "end of the replay", false);
    else if (!player.session->Error().empty())
      End(player, fmt::format("it no longer matches the run ({})", player.session->Error()), true);
    else
      End(player, "stopped", false);
    return std::nullopt;
  }
  if (step.kind == Orca::Net::StepKind::Run || step.kind == Orca::Net::StepKind::Rollback)
    player.running = step.frame;
  if (step.kind == Orca::Net::StepKind::Run)
    player.watch.Sample(system, step.frame);
  player.watch.Write(player.session->FinalFrame());
  if (step.kind == Orca::Net::StepKind::Rollback)
    return step.frame;

  if (s.to >= 0 && player.running > s.to)
  {
    End(player, "end of the clip", false);
    return std::nullopt;
  }
  Seek(player, player.running < s.from);
  if (player.seeking && player.running % 60 == 0)
    Status("seeking", fmt::format("{}/{}", player.running, s.from));
  return std::nullopt;
}
}  // namespace Rollback::LinkReplay
