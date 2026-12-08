// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/LinkReplay.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <fmt/format.h>
#include <imgui.h>
#include <picojson.h>

#include "Common/Logging/Log.h"
#include "Core/Core.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/Session.h"
#include "Core/Rollback/Loopback.h"
#include "Core/Rollback/PodraceReplay.h"
#include "Core/Rollback/RamWatch.h"
#include "Core/Rollback/SessionPort.h"
#include "Core/System.h"
#include "VideoCommon/AsyncRequests.h"
#include "VideoCommon/Fifo.h"
#include "VideoCommon/Present.h"

namespace Rollback::LinkReplay
{
namespace
{
constexpr int CHECKSUM_EVERY = 60;
// Retain the start and sparse checkpoints across the whole timeline. The spacing scales with
// the recording so even a long run keeps its earliest checkpoint.
constexpr int CHECKPOINT_INTERVALS = 12;

struct Settings
{
  std::string path;
  int start = 0;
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
  if (const std::string start = Orca::GetEnv("ORCA_LINK_REPLAY_START"); !start.empty())
    s.start = std::max(0, std::atoi(start.c_str()));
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

// The CPU thread publishes progress for rendering and window input.
std::atomic<int> s_frame{-1};
std::atomic<int> s_last{-1};
std::atomic<int> s_target{-1};
std::atomic<int> s_seek_percent{0};
std::atomic<int> s_requested_frame{-1};
std::atomic<bool> s_paused{false};
bool s_show_seek_preview = false;  // CPU thread only.

constexpr float BAR_TOP = 0.90f;
constexpr float BAR_LEFT = 0.02f;
constexpr float PLAY_END = 0.17f;
constexpr float TRACK_LEFT = 0.20f;
constexpr float TRACK_RIGHT = 0.80f;
constexpr float STOP_START = 0.83f;
constexpr float BAR_RIGHT = 0.98f;
constexpr float BAR_BOTTOM = 0.98f;

std::string Time(int frame)
{
  const int seconds = frame / 60;
  return fmt::format("{}:{:02}", seconds / 60, seconds % 60);
}

struct Player
{
  std::vector<Loopback::RecordedFrame> recording;
  std::unique_ptr<RingPort> port;
  SnapshotRing checkpoints{CHECKPOINT_INTERVALS + 2};
  int checkpoint_interval = 1;
  int last = -1;
  int target = 0;
  int seek_begin = 0;
  int checked = 0;
  std::chrono::steady_clock::time_point next_preview{};
  RamWatch watch;
  bool started = false;
  bool ended = false;
  bool seeking = false;
  bool loaded_initial_state = false;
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
  auto loaded = PodraceReplay::Load(s.path);
  player.recording = std::move(loaded.frames);
  if (player.recording.empty())
  {
    ERROR_LOG_FMT(ROLLBACK, "Replay: no usable recording in {}", s.path);
    player.ended = true;
    Status("ended", loaded.error.empty() ?
                        "the replay file is missing or damaged" :
                        fmt::format("couldn't play this replay: {}", loaded.error));
    Core::QueueHostJob([](Core::System& host_system) { Core::Stop(host_system); });
    return;
  }
  if (loaded.initial_state.has_value())
  {
    if (system.IsDualCoreMode())
      system.GetFifo().SyncGPU(Fifo::SyncGPUReason::Other, true);
    if (!player.checkpoints.LoadMachineImage(system, std::move(*loaded.initial_state), 0))
    {
      ERROR_LOG_FMT(ROLLBACK, "Replay: couldn't load starting state from {}", s.path);
      player.ended = true;
      Status("ended",
             "couldn't load this replay's starting state (it may be from another Podrace version)");
      Core::QueueHostJob([](Core::System& host_system) { Core::Stop(host_system); });
      return;
    }
    player.loaded_initial_state = true;
  }
  const int last = static_cast<int>(player.recording.size()) - 1;
  player.last = s.to >= 0 ? std::min(s.to, last) : last;
  player.target = std::clamp(s.from, 0, player.last);
  player.checkpoint_interval =
      std::max(1, (player.last + CHECKPOINT_INTERVALS - 1) / CHECKPOINT_INTERVALS);
  player.port = std::make_unique<RingPort>(system, 0, false, CHECKSUM_EVERY);
  if (const std::string out = Orca::GetEnv("ORCA_LINK_WATCH_OUT"); !out.empty())
    player.watch.Open(Orca::GetEnv("ORCA_LINK_WATCH"), out);
  s_last = player.last;
  NOTICE_LOG_FMT(ROLLBACK, "Replay: {} frames from {}, from frame {}{}", player.recording.size(),
                 s.path, s.from, s.to >= 0 ? fmt::format(" to {}", s.to) : "");
}

void End(Core::System& system, Player& player, const std::string& reason, bool error)
{
  player.ended = true;
  s_frame = -1;
  s_show_seek_preview = false;
  NOTICE_LOG_FMT(ROLLBACK, "Replay: ended at frame {} ({}): {} checksums matched", player.running,
                 reason, player.checked);
  player.watch.Close();
  player.checkpoints.Reset(system);
  player.port->SetCatchingUp(false);
  player.port.reset();
  Status("ended", reason);
  if (error)
    Core::DisplayMessage(fmt::format("Replay stopped: {}", reason), 10000);
  Core::QueueHostJob([](Core::System& host_system) { Core::Stop(host_system); });
}

void UpdateSeek(Player& player, int frame, bool new_target)
{
  const bool seeking = frame < player.target;
  if (seeking != player.seeking || !player.reported)
  {
    player.reported = true;
    player.seeking = seeking;
    player.port->SetCatchingUp(seeking);
    if (!seeking)
      Status("playing");
  }
  s_target = seeking ? player.target : -1;
  s_show_seek_preview = false;
  if (!seeking)
    return;

  if (new_target)
    player.seek_begin = frame;
  s_seek_percent = 100LL * (frame - player.seek_begin) / (player.target - player.seek_begin);
  if (new_target || frame == 0 || frame % 60 == 0)
    Status("seeking", fmt::format("{}/{}/{}", player.seek_begin, frame, player.target));
  const auto now = std::chrono::steady_clock::now();
  if (now >= player.next_preview)
  {
    s_show_seek_preview = true;
    player.next_preview = now + std::chrono::milliseconds(250);
  }
}
}  // namespace

bool Enabled()
{
  return TheSettings().has_value();
}

void DrawControls()
{
  if (!Enabled())
    return;
  const int frame = s_frame.load();
  const int last = s_last.load();
  const int start = TheSettings()->start;
  if (frame < 0 || last < start)
    return;

  const ImVec2 size = ImGui::GetIO().DisplaySize;
  if (size.x < 120 || size.y < 120)
    return;
  const auto point = [size](float x, float y) { return ImVec2{x * size.x, y * size.y}; };
  ImDrawList* draw = ImGui::GetForegroundDrawList();
  draw->AddRectFilled(point(BAR_LEFT, BAR_TOP), point(BAR_RIGHT, BAR_BOTTOM),
                      IM_COL32(18, 21, 28, 235), 6);
  const float font_size = std::clamp(size.y * 0.031f, 10.0f, 24.0f);
  auto label = [&](float center, float y, const std::string& text) {
    ImFont* font = ImGui::GetFont();
    const float width = font->CalcTextSizeA(font_size, size.x, 0.0f, text.c_str()).x;
    const ImVec2 pos{center * size.x - width / 2, y * size.y - font_size / 2};
    draw->AddText(font, font_size, pos, IM_COL32_WHITE, text.c_str());
  };
  const int target = s_target.load();
  label((BAR_LEFT + PLAY_END) / 2, 0.94f, s_paused ? "Play" : "Pause");
  label((STOP_START + BAR_RIGHT) / 2, 0.94f, "Stop");
  std::string position;
  if (target >= 0)
  {
    const std::string destination = target == start ? "clip start" : Time(target - start);
    position = fmt::format("Seeking to {}  ·  {}%", destination, s_seek_percent.load());
  }
  else
  {
    position = fmt::format("{} / {}", Time(frame - start), Time(last - start));
  }
  label(0.50f, 0.925f, position);

  const float fraction =
      std::clamp(static_cast<float>(frame - start) / std::max(1, last - start), 0.0f, 1.0f);
  const float progress = TRACK_LEFT + (TRACK_RIGHT - TRACK_LEFT) * fraction;
  draw->AddLine(point(TRACK_LEFT, 0.957f), point(TRACK_RIGHT, 0.957f), IM_COL32(111, 120, 134, 255),
                3);
  draw->AddLine(point(TRACK_LEFT, 0.957f), point(progress, 0.957f), IM_COL32(115, 201, 255, 255),
                3);
  draw->AddCircleFilled(point(progress, 0.957f), 4, IM_COL32(115, 201, 255, 255));
}

bool ClickControls(float x, float y)
{
  if (!Enabled() || y < BAR_TOP || y > BAR_BOTTOM || x < BAR_LEFT || x > BAR_RIGHT)
    return false;
  const int frame = s_frame.load();
  const int last = s_last.load();
  const Settings& settings = *TheSettings();
  if (frame < 0 || last < settings.start)
    return false;

  auto& system = Core::System::GetInstance();
  if (x >= STOP_START)
  {
    Core::Stop(system);
  }
  else if (x <= PLAY_END)
  {
    s_paused = !s_paused.load();
  }
  else if (x >= TRACK_LEFT && x <= TRACK_RIGHT && last > settings.start)
  {
    const float fraction = (x - TRACK_LEFT) / (TRACK_RIGHT - TRACK_LEFT);
    s_requested_frame =
        std::clamp(settings.start + static_cast<int>(fraction * (last - settings.start) + 0.5f),
                   settings.start, last);
  }
  return true;
}

bool ShowSeekPreview()
{
  return s_show_seek_preview;
}

std::optional<int> OnBoundary(Core::System& system)
{
  Player& player = ThePlayer();
  if (!player.started)
    Start(system, player);
  if (player.ended)
    return std::nullopt;

  int frame = player.running + 1;
  std::optional<int> rewound;
  if (player.loaded_initial_state)
  {
    rewound = 0;
    player.loaded_initial_state = false;
  }
  int requested = s_requested_frame.exchange(-1);
  if (s_paused && requested < 0 && !player.seeking && player.running >= player.target)
  {
    Status("paused");
    AsyncRequests::GetInstance()->PushEvent([] {
      if (g_presenter)
        g_presenter->RepresentLast();
    });
    do
    {
      if (Core::GetState(system) == Core::State::Stopping)
        return std::nullopt;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      requested = s_requested_frame.exchange(-1);
    } while (s_paused && requested < 0);
    player.reported = false;
    player.port->ResetPacing();
  }

  const Settings& s = *TheSettings();
  // A RAM trace is chronological and is used by the launcher to split older recordings.
  if (requested >= 0 && !player.watch.IsOpen())
  {
    player.target = requested;
    if (requested < frame)
    {
      int checkpoint = requested - requested % player.checkpoint_interval;
      if (s.from <= requested && player.checkpoints.Has(s.from))
        checkpoint = std::max(checkpoint, s.from);
      while (checkpoint > 0 && !player.checkpoints.Has(checkpoint))
        checkpoint -= player.checkpoint_interval;
      if (!player.checkpoints.Load(system, checkpoint))
      {
        End(system, player, "couldn't restore a replay checkpoint", true);
        return std::nullopt;
      }
      frame = checkpoint;
      rewound = frame;
    }
  }

  if (frame > player.last)
  {
    End(system, player,
        frame == static_cast<int>(player.recording.size()) ? "end of the replay" :
                                                             "end of the clip",
        false);
    return std::nullopt;
  }

  const auto& record = player.recording[frame];
  // Check every frame that carries a recorded RAM checksum (frame 0 is skipped because the old
  // session-based player starts comparing at frame 60, and runs split mid-session keep their
  // 60-frame checksum cadence relative to session time).
  if (frame != 0 && record.checksum != 0)
  {
    auto& memory = system.GetMemory();
    const std::span<const u8> mem2 =
        memory.GetEXRAM() ? std::span<const u8>(memory.GetEXRAM(), memory.GetExRamSize()) :
                            std::span<const u8>{};
    const u64 actual = RamChecksum({memory.GetRAM(), memory.GetRamSize()}, mem2);
    if (actual != record.checksum)
    {
      End(system, player,
          fmt::format(
              "it no longer matches the run (Desync at frame {}: {:016x} here, {:016x} there)",
              frame, actual, record.checksum),
          true);
      return std::nullopt;
    }
    ++player.checked;
  }
  if (!player.watch.IsOpen() && !player.checkpoints.Has(frame) &&
      (frame % player.checkpoint_interval == 0 || frame == s.from))
    player.checkpoints.Save(system, frame);

  player.watch.Sample(system, frame);
  player.watch.Write(frame + 1);
  player.port->SetPads(frame, record.pads);
  player.running = frame;
  s_frame = frame;
  UpdateSeek(player, frame, requested >= 0);
  return rewound;
}
}  // namespace Rollback::LinkReplay
