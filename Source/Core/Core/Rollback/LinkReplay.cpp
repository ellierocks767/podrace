// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/LinkReplay.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <fmt/format.h>
#include <imgui.h>
#include <picojson.h>
#include <xxh3.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"
#include "Common/Version.h"
#include "Core/Config/MainSettings.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Games/Lsw1/GameMods.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/Session.h"
#include "Core/Rollback/Loopback.h"
#include "Core/Rollback/PodraceReplay.h"
#include "Core/Rollback/RamWatch.h"
#include "Core/Rollback/ReplayCache.h"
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
constexpr int KEYFRAME_INTERVAL = 60 * 60;    // 60 s
constexpr int CHECKPOINT_INTERVAL = 60 * 10;  // 10 s
constexpr int LEVEL_CHECKPOINT_MIN_GAP = 180; // 3 s
constexpr int STEP_SKIP_FRAMES = 60 * 5;      // 5 s (Left/Right)
constexpr int BIG_SKIP_FRAMES = 60 * 10;      // 10 s (J/L)
constexpr int STEP_BACK_PRECAPTURE = 16;      // Frames before pause/step-back kept in StepRing
constexpr s64 AUTO_HIDE_MS = 2500;
constexpr s64 DRAG_SEEK_INTERVAL_MS = 100;

constexpr std::array<double, 6> kSpeeds = {0.25, 0.5, 1.0, 2.0, 4.0, 8.0};
constexpr int kDefaultSpeedIndex = 2;  // 1.0x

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

s64 NowMs()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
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

std::string Time(int frame)
{
  const int seconds = std::max(0, frame) / 60;
  const int h = seconds / 3600;
  const int m = (seconds / 60) % 60;
  const int s = seconds % 60;
  if (h > 0)
    return fmt::format("{}:{:02}:{:02}", h, m, s);
  return fmt::format("{}:{:02}", m, s);
}

std::string SpeedText(int idx)
{
  const double s = kSpeeds[std::clamp(idx, 0, static_cast<int>(kSpeeds.size()) - 1)];
  if (s == 0.25)
    return "0.25x";
  if (s == 0.5)
    return "0.5x";
  return fmt::format("{}x", static_cast<int>(s));
}

// Normalized [0, 1] hit-test rectangle.
struct NormRect
{
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Contains(float x, float y) const
  {
    return x1 > x0 && y1 > y0 && x >= x0 && x <= x1 && y >= y0 && y <= y1;
  }
};

struct BarLayout
{
  bool valid = false;
  NormRect bar{};
  NormRect track_hit{};
  float track_x0 = 0.05f;
  float track_x1 = 0.95f;
  NormRect btn_prev_level{};
  NormRect btn_back{};
  NormRect btn_step_back{};
  NormRect btn_play{};
  NormRect btn_step_fwd{};
  NormRect btn_fwd{};
  NormRect btn_next_level{};
  NormRect btn_speed_down{};
  NormRect btn_speed{};
  NormRect btn_speed_up{};
  NormRect btn_stop{};
};

// Shared state between CPU thread, video thread, and platform input thread.
std::atomic<int> s_frame{-1};
std::atomic<int> s_last{-1};
std::atomic<int> s_target{-1};
std::atomic<int> s_seek_percent{0};
std::atomic<int> s_max_cached{-1};
std::atomic<int> s_requested_frame{-1};
std::atomic<int> s_step_forward{0};
std::atomic<bool> s_paused{false};
std::atomic<int> s_speed_index{kDefaultSpeedIndex};
std::atomic<bool> s_seeked{false};
std::atomic<bool> s_mute_audio{false};
std::atomic<bool> s_ui_dirty{false};
std::atomic<s64> s_last_activity_ms{0};

// Pointer & drag state (guarded by s_ui_mutex).
std::mutex s_ui_mutex;
float s_pointer_x = -1.0f;
float s_pointer_y = -1.0f;
bool s_pointer_inside = false;
bool s_dragging = false;
int s_drag_frame = -1;
s64 s_last_drag_seek_ms = 0;
BarLayout s_layout;
std::vector<PodraceReplay::Marker> s_markers;
std::vector<PodraceReplay::RoomSplit> s_rooms;

std::string SplitDuration(int frames)
{
  const int f = std::max(0, frames);
  const int cs = (f % 60) * 100 / 60;
  const int secs = f / 60;
  const int mins = secs / 60;
  const int hrs = mins / 60;
  if (hrs > 0)
    return fmt::format("{}:{:02}:{:02}.{:02}", hrs, mins % 60, secs % 60, cs);
  return fmt::format("{}:{:02}.{:02}", mins, secs % 60, cs);
}

// CPU thread only.
bool s_show_seek_preview = false;
bool s_skip_render_frame = false;

void TouchActivity()
{
  s_last_activity_ms.store(NowMs(), std::memory_order_relaxed);
  s_ui_dirty.store(true, std::memory_order_relaxed);
}

void RequestSeek(int frame)
{
  const int last = s_last.load();
  const int start = TheSettings()->start;
  if (last < start)
    return;
  const int clamped = std::clamp(frame, start, last);
  s_step_forward.store(0, std::memory_order_relaxed);
  s_requested_frame.store(clamped, std::memory_order_release);
  TouchActivity();
}

void RequestRelativeSeek(int delta_frames)
{
  const int cur = s_requested_frame.load(std::memory_order_relaxed);
  const int base = cur >= 0 ? cur : (s_target.load() >= 0 ? s_target.load() : s_frame.load());
  if (base < 0)
    return;
  RequestSeek(base + delta_frames);
}

void StepFrame(int delta)
{
  if (delta > 0)
  {
    s_paused.store(true, std::memory_order_relaxed);
    s_step_forward.fetch_add(1, std::memory_order_relaxed);
    TouchActivity();
  }
  else if (delta < 0)
  {
    const int cur = s_frame.load();
    if (cur < 0)
      return;
    s_paused.store(true, std::memory_order_relaxed);
    RequestSeek(cur - 1);
  }
}

void AdjustSpeed(int delta)
{
  int idx = s_speed_index.load(std::memory_order_relaxed);
  idx = std::clamp(idx + delta, 0, static_cast<int>(kSpeeds.size()) - 1);
  s_speed_index.store(idx, std::memory_order_relaxed);
  TouchActivity();
}

void CycleSpeed()
{
  int idx = s_speed_index.load(std::memory_order_relaxed);
  idx = (idx + 1) % static_cast<int>(kSpeeds.size());
  s_speed_index.store(idx, std::memory_order_relaxed);
  TouchActivity();
}

void ResetSpeed()
{
  s_speed_index.store(kDefaultSpeedIndex, std::memory_order_relaxed);
  TouchActivity();
}

void JumpLevel(int direction)
{
  const int cur = s_frame.load();
  const int start = TheSettings()->start;
  const int last = s_last.load();
  if (cur < 0 || last < start)
    return;

  int target = -1;
  {
    std::lock_guard lock(s_ui_mutex);
    if (direction < 0)
    {
      // Jump to the previous level marker at least 1.5 s before current frame so repeated presses
      // keep stepping back through levels instead of sticking on the current one.
      const int cutoff = std::max(start, cur - 90);
      for (const auto& m : s_markers)
      {
        if (m.kind == PodraceReplay::kMarkerLevel && static_cast<int>(m.frame) < cutoff &&
            static_cast<int>(m.frame) >= start)
        {
          target = std::max(target, static_cast<int>(m.frame));
        }
      }
      if (target < 0)
        target = start;
    }
    else
    {
      for (const auto& m : s_markers)
      {
        if (m.kind == PodraceReplay::kMarkerLevel && static_cast<int>(m.frame) > cur + 10 &&
            static_cast<int>(m.frame) <= last)
        {
          if (target < 0 || static_cast<int>(m.frame) < target)
            target = static_cast<int>(m.frame);
        }
      }
    }
  }
  if (target >= 0)
    RequestSeek(target);
}

void AddMarkerSorted(const PodraceReplay::Marker& m)
{
  std::lock_guard lock(s_ui_mutex);
  for (const auto& existing : s_markers)
  {
    if (existing.frame == m.frame && existing.kind == m.kind && existing.flags == m.flags &&
        existing.value == m.value)
    {
      return;
    }
  }
  s_markers.push_back(m);
  std::sort(s_markers.begin(), s_markers.end(),
            [](const PodraceReplay::Marker& a, const PodraceReplay::Marker& b) {
              return a.frame != b.frame ? a.frame < b.frame : a.kind < b.kind;
            });
}

std::string LevelAtFrame(int frame)
{
  std::lock_guard lock(s_ui_mutex);
  s32 level = -1;
  for (const auto& m : s_markers)
  {
    if (m.kind == PodraceReplay::kMarkerLevel && static_cast<int>(m.frame) <= frame)
      level = m.value;
    else if (static_cast<int>(m.frame) > frame)
      break;
  }
  if (level < 0)
    return {};
  if (const char* name = PodraceReplay::Lsw1LevelName(level))
    return name;
  return fmt::format("Level {}", level);
}

int FrameForTrackX(float x, const BarLayout& layout)
{
  const int start = TheSettings()->start;
  const int last = s_last.load();
  if (last <= start || layout.track_x1 <= layout.track_x0)
    return start;
  const float frac = std::clamp((x - layout.track_x0) / (layout.track_x1 - layout.track_x0), 0.0f, 1.0f);
  return std::clamp(start + static_cast<int>(std::lround(frac * (last - start))), start, last);
}

struct Player
{
  std::vector<Loopback::RecordedFrame> recording;
  std::unique_ptr<RingPort> port;
  SnapshotRing restore_ring{1};
  ReplayCache cache;
  // Kept between step frames so each capture reuses its buffers.
  Rollback::MachineImage step_image;
  int last = -1;
  int target = 0;
  int seek_begin = 0;
  int checked = 0;
  std::chrono::steady_clock::time_point next_preview{};
  std::chrono::steady_clock::time_point next_pad_poll{};
  u16 prev_pad_buttons = 0;
  RamWatch watch;
  bool started = false;
  bool ended = false;
  bool seeking = false;
  bool loaded_initial_state = false;
  bool seeked = false;
  bool reported = false;
  int running = -1;
  double applied_speed = 1.0;

  // Live marker discovery while playing/seeking (populates timeline for older .podrace files).
  s32 last_level = -1;
  bool last_loading = false;
  bool last_paused = false;
};

Player& ThePlayer()
{
  static Player player;
  return player;
}

u64 CacheCompatHash(Core::System& system, bool has_initial_state)
{
  const std::string key =
      fmt::format("v1|{}|dc={}|fl={}|init={}{}", Common::GetScmRevGitStr(),
                  system.IsDualCoreMode() ? 1 : 0,
                  Config::Get(Config::MAIN_FAST_DISC_SPEED) ? 1 : 0, has_initial_state ? 1 : 0,
                  Orca::Lsw1::GameMods::Key());
  return XXH3_64bits(key.data(), key.size());
}

void PollControllerShortcuts(Player& player, const std::function<GCPadStatus()>& read_local_pad)
{
  if (!read_local_pad)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now < player.next_pad_poll)
    return;
  player.next_pad_poll = now + std::chrono::milliseconds(16);

  const GCPadStatus pad = read_local_pad();
  if (!pad.isConnected)
    return;
  const u16 buttons = pad.button;
  const u16 pressed = buttons & ~player.prev_pad_buttons;
  player.prev_pad_buttons = buttons;
  if (pressed == 0)
    return;

  if (pressed & (PAD_BUTTON_A | PAD_BUTTON_START))
  {
    s_paused = !s_paused.load();
    TouchActivity();
  }
  else if (pressed & PAD_BUTTON_LEFT)
  {
    RequestRelativeSeek(-STEP_SKIP_FRAMES);
  }
  else if (pressed & PAD_BUTTON_RIGHT)
  {
    RequestRelativeSeek(STEP_SKIP_FRAMES);
  }
  else if (pressed & PAD_TRIGGER_L)
  {
    JumpLevel(-1);
  }
  else if (pressed & PAD_TRIGGER_R)
  {
    JumpLevel(1);
  }
  else if (pressed & PAD_BUTTON_X)
  {
    StepFrame(-1);
  }
  else if (pressed & PAD_BUTTON_Y)
  {
    StepFrame(1);
  }
  else if (pressed & PAD_TRIGGER_Z)
  {
    CycleSpeed();
  }
  else if (pressed & PAD_BUTTON_B)
  {
    TouchActivity();
  }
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
    if (!player.restore_ring.LoadMachineImage(system, std::move(*loaded.initial_state), 0))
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
  player.seeked = s.from > 0 || s.start > 0;
  s_seeked.store(player.seeked, std::memory_order_relaxed);
  player.port = std::make_unique<RingPort>(system, 0, false, CHECKSUM_EVERY);

  {
    std::lock_guard lock(s_ui_mutex);
    s_markers = loaded.markers;
    s_rooms = loaded.rooms;
  }
  if (const std::string out = Orca::GetEnv("ORCA_LINK_WATCH_OUT"); !out.empty())
  {
    player.watch.Open(Orca::GetEnv("ORCA_LINK_WATCH"), out);
  }
  else
  {
    const std::string cache_dir = File::GetUserPath(D_CACHE_IDX) + "ReplaySeek";
    const u64 compat = CacheCompatHash(system, player.loaded_initial_state);
    player.cache.Init(s.path, cache_dir, compat);
    for (const auto& m : player.cache.Markers())
      AddMarkerSorted(m);
    s_max_cached.store(player.cache.MaxCachedFrame(), std::memory_order_relaxed);
  }

  s_last.store(player.last, std::memory_order_relaxed);
  TouchActivity();
  NOTICE_LOG_FMT(ROLLBACK, "Replay: {} frames from {}, from frame {}{}, {} cached checkpoints",
                 player.recording.size(), s.path, s.from,
                 s.to >= 0 ? fmt::format(" to {}", s.to) : "", player.cache.CheckpointCount());
}

void End(Core::System& system, Player& player, const std::string& reason, bool error)
{
  player.ended = true;
  s_frame.store(-1, std::memory_order_relaxed);
  s_target.store(-1, std::memory_order_relaxed);
  s_mute_audio.store(false, std::memory_order_relaxed);
  s_show_seek_preview = false;
  s_skip_render_frame = false;
  system.GetCoreTiming().SetReplaySpeed(0.0);
  NOTICE_LOG_FMT(ROLLBACK, "Replay: ended at frame {} ({}): {} checksums matched, seeked={}",
                 player.running, reason, player.checked, player.seeked);
  player.watch.Close();
  player.cache.Close();
  player.step_image = {};
  player.restore_ring.Reset(system);
  if (player.port)
  {
    player.port->SetCatchingUp(false);
    player.port.reset();
  }
  Status("ended", reason);
  if (error)
    Core::DisplayMessage(fmt::format("Replay stopped: {}", reason), 10000);
  Core::QueueHostJob([](Core::System& host_system) { Core::Stop(host_system); });
}

void SampleLiveMarkers(Core::System& system, Player& player, int frame, bool* level_changed)
{
  *level_changed = false;
  const auto prog = PodraceReplay::ReadLsw1Progress(system);
  if (!prog)
    return;
  if (prog->level >= 0 && prog->level != player.last_level)
  {
    player.last_level = prog->level;
    *level_changed = true;
    const PodraceReplay::Marker m{static_cast<u32>(frame), PodraceReplay::kMarkerLevel, 0,
                                  prog->level};
    AddMarkerSorted(m);
    if (!player.watch.IsOpen())
      player.cache.StoreMarker(m);
  }
  const bool loading = prog->pending >= 0;
  if (loading != player.last_loading)
  {
    player.last_loading = loading;
    if (loading)
    {
      const PodraceReplay::Marker m{static_cast<u32>(frame), PodraceReplay::kMarkerLoad, 1,
                                    prog->pending};
      AddMarkerSorted(m);
      if (!player.watch.IsOpen())
        player.cache.StoreMarker(m);
    }
  }
  if (prog->paused != player.last_paused)
  {
    player.last_paused = prog->paused;
    if (prog->paused)
    {
      const PodraceReplay::Marker m{static_cast<u32>(frame), PodraceReplay::kMarkerPause, 1, 0};
      AddMarkerSorted(m);
      if (!player.watch.IsOpen())
        player.cache.StoreMarker(m);
    }
  }
}

void UpdateSeek(Core::System& system, Player& player, int frame, bool new_target)
{
  const bool seeking = frame < player.target;
  if (seeking != player.seeking || !player.reported)
  {
    player.reported = true;
    player.seeking = seeking;
    player.port->SetCatchingUp(seeking);
    if (!seeking)
      Status(s_paused.load() ? "paused" : "playing");
  }
  s_target.store(seeking ? player.target : -1, std::memory_order_relaxed);
  s_show_seek_preview = false;

  const double speed = kSpeeds[std::clamp(s_speed_index.load(std::memory_order_relaxed), 0,
                                          static_cast<int>(kSpeeds.size()) - 1)];
  if (!seeking && speed != player.applied_speed)
  {
    player.applied_speed = speed;
    system.GetCoreTiming().SetReplaySpeed(speed);
  }
  s_mute_audio.store(seeking || s_paused.load() || speed != 1.0, std::memory_order_relaxed);

  if (!seeking)
  {
    if (speed > 1.0 && !s_paused.load())
    {
      const int stride = std::max(1, static_cast<int>(std::lround(speed)));
      s_skip_render_frame = (frame % stride) != 0;
    }
    else
    {
      s_skip_render_frame = false;
    }
    return;
  }

  s_skip_render_frame = false;
  if (new_target || player.seek_begin > frame)
    player.seek_begin = frame;
  const int denom = std::max(1, player.target - player.seek_begin);
  s_seek_percent.store(std::clamp<int>(100LL * (frame - player.seek_begin) / denom, 0, 100),
                       std::memory_order_relaxed);
  if (new_target || frame == 0 || frame % 60 == 0)
    Status("seeking", fmt::format("{}/{}/{}", player.seek_begin, frame, player.target));

  const auto now = std::chrono::steady_clock::now();
  if (now >= player.next_preview || s_ui_dirty.exchange(false, std::memory_order_relaxed))
  {
    s_show_seek_preview = true;
    player.next_preview = now + std::chrono::milliseconds(100);
  }
}

bool RestoreImage(Core::System& system, Player& player, Rollback::MachineImage image, int frame)
{
  if (system.IsDualCoreMode())
    system.GetFifo().SyncGPU(Fifo::SyncGPUReason::Other, true);
  return player.restore_ring.LoadMachineImage(system, std::move(image), frame);
}
}  // namespace

bool Enabled()
{
  return TheSettings().has_value();
}

bool ShowSeekPreview()
{
  return s_show_seek_preview;
}

bool SkipRenderFrame()
{
  return s_skip_render_frame;
}

bool MuteAudio()
{
  return s_mute_audio.load(std::memory_order_relaxed);
}

void DrawControls()
{
  if (!Enabled())
    return;
  const int frame = s_frame.load(std::memory_order_relaxed);
  const int last = s_last.load(std::memory_order_relaxed);
  const int start = TheSettings()->start;
  if (frame < 0 || last < start)
    return;

  const ImVec2 size = ImGui::GetIO().DisplaySize;
  if (size.x < 160 || size.y < 140)
    return;

  const int target = s_target.load(std::memory_order_relaxed);
  const bool paused = s_paused.load(std::memory_order_relaxed);
  const bool seeking = target >= 0;
  const int speed_idx = s_speed_index.load(std::memory_order_relaxed);
  const bool seeked = s_seeked.load(std::memory_order_relaxed);
  const int max_cached = s_max_cached.load(std::memory_order_relaxed);

  float ptr_x = -1.0f;
  float ptr_y = -1.0f;
  bool ptr_in = false;
  bool dragging = false;
  int drag_frame = -1;
  std::vector<PodraceReplay::Marker> markers;
  std::vector<PodraceReplay::RoomSplit> rooms;
  BarLayout prev_layout;
  {
    std::lock_guard lock(s_ui_mutex);
    ptr_x = s_pointer_x;
    ptr_y = s_pointer_y;
    ptr_in = s_pointer_inside;
    dragging = s_dragging;
    drag_frame = s_drag_frame;
    markers = s_markers;
    rooms = s_rooms;
    prev_layout = s_layout;
  }

  const bool hovering_bar = ptr_in && prev_layout.valid && prev_layout.bar.Contains(ptr_x, ptr_y);
  const s64 idle_ms = NowMs() - s_last_activity_ms.load(std::memory_order_relaxed);
  const bool want_visible = paused || seeking || dragging || hovering_bar || idle_ms < AUTO_HIDE_MS;

  // Smooth fade-in / fade-out alpha using steady wall clock.
  static float s_alpha = 1.0f;
  static s64 s_last_draw_ms = -1;
  const s64 now_ms = NowMs();
  const float dt = (s_last_draw_ms < 0 || now_ms < s_last_draw_ms) ?
                       0.016f :
                       std::min(0.1f, static_cast<float>(now_ms - s_last_draw_ms) / 1000.0f);
  s_last_draw_ms = now_ms;
  if (paused || seeking)
    s_alpha = 1.0f;
  else if (want_visible)
    s_alpha = std::min(1.0f, s_alpha + dt / 0.12f);
  else
    s_alpha = std::max(0.0f, s_alpha - dt / 0.25f);

  if (s_alpha <= 0.01f)
    return;

  const auto col = [&](int r, int g, int b, int a) {
    return IM_COL32(r, g, b, static_cast<int>(std::lround(a * s_alpha)));
  };

  // Compute pixel layout and store normalized hit rects.
  const float margin_x = std::clamp(size.x * 0.025f, 12.0f, 36.0f);
  const float margin_bottom = std::clamp(size.y * 0.025f, 10.0f, 24.0f);
  const float bar_h = std::clamp(size.y * 0.115f, 64.0f, 88.0f);
  const float bar_x0 = margin_x;
  const float bar_x1 = size.x - margin_x;
  const float bar_y1 = size.y - margin_bottom;
  const float bar_y0 = bar_y1 - bar_h;
  const float pad_x = 14.0f;

  const float track_x0 = bar_x0 + pad_x;
  const float track_x1 = bar_x1 - pad_x;
  const float track_y = bar_y0 + bar_h * 0.28f;
  const float row_y0 = bar_y0 + bar_h * 0.48f;
  const float row_y1 = bar_y1 - 8.0f;
  const float row_cy = (row_y0 + row_y1) * 0.5f;

  const auto to_norm = [&](float x0, float y0, float x1, float y1) -> NormRect {
    return {x0 / size.x, y0 / size.y, x1 / size.x, y1 / size.y};
  };

  const float track_w = std::max(40.0f, track_x1 - track_x0);
  const bool show_pm = track_w >= 540.0f;
  const float gap = track_w >= 460.0f ? 5.0f : 3.0f;
  float btn_w_sm = std::clamp(bar_h * 0.44f, 26.0f, 40.0f);
  float btn_w_skip = btn_w_sm + 4.0f;
  float btn_w_play = std::clamp(bar_h * 0.85f, 48.0f, 76.0f);
  float btn_w_stop = std::clamp(bar_h * 0.72f, 42.0f, 66.0f);
  float btn_w_speed = std::clamp(bar_h * 0.72f, 40.0f, 64.0f);
  float btn_w_pm = show_pm ? std::clamp(bar_h * 0.36f, 22.0f, 32.0f) : 0.0f;

  // Guarantee zero overlap even on very narrow windows by scaling button widths proportionally.
  const float left_raw = btn_w_sm * 4 + btn_w_skip * 2 + btn_w_play + gap * 6;
  const float right_raw =
      btn_w_stop + btn_w_speed + (show_pm ? (btn_w_pm * 2 + gap * 3) : gap);
  const float min_mid = 8.0f;
  float scale = 1.0f;
  if (left_raw + right_raw + min_mid > track_w)
  {
    const float gaps_total = gap * (show_pm ? 9.0f : 7.0f) + min_mid;
    const float widths_raw = (left_raw + right_raw) - gap * (show_pm ? 9.0f : 7.0f);
    scale = std::clamp((track_w - gaps_total) / std::max(1.0f, widths_raw), 0.45f, 1.0f);
    btn_w_sm *= scale;
    btn_w_skip *= scale;
    btn_w_play *= scale;
    btn_w_stop *= scale;
    btn_w_speed *= scale;
    btn_w_pm *= scale;
  }

  const float font_size = std::clamp(bar_h * 0.22f * std::min(1.0f, scale + 0.12f), 10.0f, 18.0f);
  const float small_font = std::clamp(bar_h * 0.19f * std::min(1.0f, scale + 0.12f), 9.5f, 15.0f);
  ImFont* font = ImGui::GetFont();

  auto measure = [&](const std::string& text, float sz) {
    return font->CalcTextSizeA(sz, size.x, 0.0f, text.c_str()).x;
  };

  BarLayout layout;
  layout.valid = true;
  layout.bar = to_norm(bar_x0, bar_y0, bar_x1, bar_y1);
  layout.track_x0 = track_x0 / size.x;
  layout.track_x1 = track_x1 / size.x;
  layout.track_hit = to_norm(track_x0 - 6.0f, bar_y0 + 2.0f, track_x1 + 6.0f, row_y0 - 2.0f);

  float cx = track_x0;
  auto place_left = [&](float w) -> NormRect {
    NormRect r = to_norm(cx, row_y0, cx + w, row_y1);
    cx += w + gap;
    return r;
  };
  layout.btn_prev_level = place_left(btn_w_sm);
  layout.btn_back = place_left(btn_w_skip);
  layout.btn_step_back = place_left(btn_w_sm);
  layout.btn_play = place_left(btn_w_play);
  layout.btn_step_fwd = place_left(btn_w_sm);
  layout.btn_fwd = place_left(btn_w_skip);
  layout.btn_next_level = place_left(btn_w_sm);
  const float left_end_px = cx;

  float rx = track_x1;
  auto place_right = [&](float w) -> NormRect {
    rx -= w;
    NormRect r = to_norm(rx, row_y0, rx + w, row_y1);
    rx -= gap;
    return r;
  };
  layout.btn_stop = place_right(btn_w_stop);
  if (show_pm)
    layout.btn_speed_up = place_right(btn_w_pm);
  layout.btn_speed = place_right(btn_w_speed);
  if (show_pm)
    layout.btn_speed_down = place_right(btn_w_pm);
  const float right_start_px = rx;

  {
    std::lock_guard lock(s_ui_mutex);
    s_layout = layout;
  }

  ImDrawList* draw = ImGui::GetForegroundDrawList();
  // Floating panel with subtle border.
  draw->AddRectFilled(ImVec2(bar_x0, bar_y0), ImVec2(bar_x1, bar_y1), col(16, 19, 26, 228), 9.0f);
  draw->AddRect(ImVec2(bar_x0, bar_y0), ImVec2(bar_x1, bar_y1), col(255, 255, 255, 32), 9.0f, 0,
                1.0f);

  // Timeline track.
  const int span = std::max(1, last - start);
  auto x_for_frame = [&](int f) {
    const float frac = std::clamp(static_cast<float>(f - start) / span, 0.0f, 1.0f);
    return track_x0 + (track_x1 - track_x0) * frac;
  };
  const float track_h = 5.0f;
  draw->AddRectFilled(ImVec2(track_x0, track_y - track_h * 0.5f),
                      ImVec2(track_x1, track_y + track_h * 0.5f), col(75, 84, 98, 220), 2.5f);

  // Cached/explored range highlight.
  if (max_cached > start)
  {
    const float cx1 = x_for_frame(std::min(max_cached, last));
    draw->AddRectFilled(ImVec2(track_x0, track_y - track_h * 0.5f),
                        ImVec2(cx1, track_y + track_h * 0.5f), col(115, 201, 255, 65), 2.5f);
  }

  // Progress fill.
  const int shown_frame = dragging && drag_frame >= start ? drag_frame : frame;
  const float cur_x = x_for_frame(shown_frame);
  draw->AddRectFilled(ImVec2(track_x0, track_y - track_h * 0.5f),
                      ImVec2(cur_x, track_y + track_h * 0.5f), col(115, 201, 255, 255), 2.5f);

  // Markers along the track.
  for (const auto& m : markers)
  {
    const int mf = static_cast<int>(m.frame);
    if (mf < start || mf > last)
      continue;
    const float mx = x_for_frame(mf);
    ImU32 mc = col(115, 201, 255, 220);
    float half_h = 5.5f;
    float thick = 2.0f;
    if (m.kind == PodraceReplay::kMarkerLevel)
    {
      mc = col(125, 211, 252, 235);
      half_h = 7.0f;
      thick = 2.0f;
    }
    else if (m.kind == PodraceReplay::kMarkerLoad)
    {
      mc = col(242, 184, 75, 210);
      half_h = 5.0f;
      thick = 1.5f;
    }
    else if (m.kind == PodraceReplay::kMarkerPause)
    {
      mc = col(183, 148, 244, 210);
      half_h = 4.5f;
      thick = 1.5f;
    }
    else if (m.kind == PodraceReplay::kMarkerDesync)
    {
      mc = col(245, 101, 101, 255);
      half_h = 8.0f;
      thick = 2.5f;
    }
    draw->AddLine(ImVec2(mx, track_y - half_h), ImVec2(mx, track_y + half_h), mc, thick);
  }

  // Little room-split markers along the track (subtle mint/ice ticks, green New Game, gold Run End).
  for (const auto& r : rooms)
  {
    const int rf = static_cast<int>(r.start_frame);
    if (rf < start || rf > last)
      continue;
    const float room_x = x_for_frame(rf);
    if (r.kind == PodraceReplay::kRoomNewGame)
    {
      draw->AddLine(ImVec2(room_x, track_y - 8.0f), ImVec2(room_x, track_y + 8.0f),
                    col(74, 222, 128, 255), 2.0f);
    }
    else if (r.kind == PodraceReplay::kRoomRunEnd)
    {
      draw->AddLine(ImVec2(room_x, track_y - 8.5f), ImVec2(room_x, track_y + 8.5f),
                    col(250, 204, 21, 255), 2.5f);
    }
    else if (r.kind == PodraceReplay::kRoomSplit || r.kind == PodraceReplay::kRoomChapterEnd)
    {
      draw->AddLine(ImVec2(room_x, track_y - 4.5f), ImVec2(room_x, track_y + 4.5f),
                    col(186, 230, 253, 200), 1.5f);
    }
  }

  // Seek destination marker when seeking.
  if (seeking && target >= start && target <= last)
  {
    const float tx = x_for_frame(target);
    draw->AddCircle(ImVec2(tx, track_y), 6.0f, col(242, 184, 75, 255), 0, 2.0f);
  }

  // Playhead thumb.
  const bool hover_track = ptr_in && layout.track_hit.Contains(ptr_x, ptr_y);
  const float thumb_r = (dragging || hover_track) ? 7.5f : 5.5f;
  draw->AddCircleFilled(ImVec2(cur_x, track_y), thumb_r, col(235, 245, 255, 255));
  draw->AddCircle(ImVec2(cur_x, track_y), thumb_r, col(115, 201, 255, 255), 0, 1.5f);

  // Hover / drag tooltip above the track.
  if (dragging || hover_track)
  {
    const int tip_frame = dragging && drag_frame >= start ? drag_frame : FrameForTrackX(ptr_x, layout);
    const float tip_x = x_for_frame(tip_frame);
    std::string tip = Time(tip_frame - start);
    const PodraceReplay::RoomSplit* active_room = nullptr;
    for (const auto& r : rooms)
    {
      if ((r.kind == PodraceReplay::kRoomSplit || r.kind == PodraceReplay::kRoomChapterEnd) &&
          static_cast<int>(r.start_frame) <= tip_frame &&
          (r.end_frame == 0 || tip_frame <= static_cast<int>(r.end_frame)))
      {
        active_room = &r;
      }
    }
    if (active_room)
    {
      tip += "  ·  " + active_room->name;
      if (active_room->end_frame > active_room->start_frame)
      {
        tip += " (" +
               SplitDuration(static_cast<int>(active_room->end_frame - active_room->start_frame)) +
               ")";
      }
    }
    else if (const std::string lvl = LevelAtFrame(tip_frame); !lvl.empty())
    {
      tip += "  ·  " + lvl;
    }
    // Check if pointer is close to a Load / Pause / Desync marker.
    const int near_frames = std::max(30, span / 80);
    for (const auto& m : markers)
    {
      if (m.kind == PodraceReplay::kMarkerLevel)
        continue;
      if (std::abs(static_cast<int>(m.frame) - tip_frame) <= near_frames)
      {
        if (m.kind == PodraceReplay::kMarkerDesync)
          tip += "  ·  Desync";
        else if (m.kind == PodraceReplay::kMarkerLoad)
          tip += "  ·  Load";
        else if (m.kind == PodraceReplay::kMarkerPause)
          tip += "  ·  Paused";
        break;
      }
    }
    const float tw = measure(tip, small_font) + 16.0f;
    const float th = small_font + 10.0f;
    const float tx0 = std::clamp(tip_x - tw * 0.5f, bar_x0, bar_x1 - tw);
    const float ty1 = bar_y0 - 6.0f;
    const float ty0 = ty1 - th;
    draw->AddRectFilled(ImVec2(tx0, ty0), ImVec2(tx0 + tw, ty1), col(14, 17, 24, 242), 5.0f);
    draw->AddRect(ImVec2(tx0, ty0), ImVec2(tx0 + tw, ty1), col(115, 201, 255, 110), 5.0f, 0, 1.0f);
    draw->AddText(font, small_font, ImVec2(tx0 + 8.0f, ty0 + 5.0f), col(240, 245, 252, 255),
                  tip.c_str());
  }

  // Helper to draw a button pill.
  auto draw_btn = [&](const NormRect& nr, const std::string& text, bool accent = false) {
    const float x0 = nr.x0 * size.x;
    const float y0 = nr.y0 * size.y;
    const float x1 = nr.x1 * size.x;
    const float y1 = nr.y1 * size.y;
    const bool hovered = ptr_in && nr.Contains(ptr_x, ptr_y);
    const ImU32 bg = accent ? (hovered ? col(115, 201, 255, 240) : col(80, 165, 230, 215)) :
                              (hovered ? col(255, 255, 255, 42) : col(255, 255, 255, 18));
    const ImU32 fg = accent ? col(12, 16, 22, 255) : col(236, 241, 248, 255);
    draw->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), bg, 5.0f);
    const float tw = measure(text, small_font);
    draw->AddText(font, small_font,
                  ImVec2((x0 + x1 - tw) * 0.5f, (y0 + y1 - small_font) * 0.5f), fg, text.c_str());
  };

  draw_btn(layout.btn_prev_level, "|<");
  draw_btn(layout.btn_back, "-5s");
  draw_btn(layout.btn_step_back, "<|");
  draw_btn(layout.btn_play, paused ? "Play" : "Pause", true);
  draw_btn(layout.btn_step_fwd, "|>");
  draw_btn(layout.btn_fwd, "+5s");
  draw_btn(layout.btn_next_level, ">|");

  if (show_pm)
    draw_btn(layout.btn_speed_down, "-");
  draw_btn(layout.btn_speed, SpeedText(speed_idx));
  if (show_pm)
    draw_btn(layout.btn_speed_up, "+");
  draw_btn(layout.btn_stop, "Stop");

  // Center readout (time + level or seek progress + unverified tag).
  std::string center;
  if (seeking)
  {
    const std::string dest = target == start ? "start" : Time(target - start);
    center = fmt::format("Seeking {}  ·  {}%", dest, s_seek_percent.load(std::memory_order_relaxed));
  }
  else
  {
    center = fmt::format("{} / {}", Time(shown_frame - start), Time(last - start));
    if (const std::string lvl = LevelAtFrame(shown_frame); !lvl.empty())
      center += "  ·  " + lvl;
    if (seeked)
      center += "  ·  Unverified";
  }
  const float avail_center = right_start_px - left_end_px - 12.0f;
  if (avail_center > 60.0f)
  {
    float cw = measure(center, font_size);
    float used_font = font_size;
    if (cw > avail_center)
    {
      // Fall back to compact time-only readout on narrow windows.
      center = seeking ? fmt::format("Seeking {}%", s_seek_percent.load(std::memory_order_relaxed)) :
                         fmt::format("{} / {}", Time(shown_frame - start), Time(last - start));
      used_font = small_font;
      cw = measure(center, used_font);
    }
    const float cx_mid = (left_end_px + right_start_px) * 0.5f;
    draw->AddText(font, used_font, ImVec2(cx_mid - cw * 0.5f, row_cy - used_font * 0.5f),
                  col(232, 238, 246, 255), center.c_str());
  }
}

bool PointerMove(float x, float y)
{
  if (!Enabled())
    return false;
  bool consumed = false;
  bool moved = false;
  int drag_seek_target = -1;
  {
    std::lock_guard lock(s_ui_mutex);
    const bool inside = (x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f);
    moved = inside && (!s_pointer_inside || std::fabs(x - s_pointer_x) > 0.0015f ||
                       std::fabs(y - s_pointer_y) > 0.0015f);
    s_pointer_x = x;
    s_pointer_y = y;
    s_pointer_inside = inside;
    if (s_dragging && s_layout.valid)
    {
      s_drag_frame = FrameForTrackX(x, s_layout);
      const s64 now = NowMs();
      if (now - s_last_drag_seek_ms >= DRAG_SEEK_INTERVAL_MS)
      {
        s_last_drag_seek_ms = now;
        drag_seek_target = s_drag_frame;
      }
      consumed = true;
    }
    else if (s_layout.valid && s_layout.bar.Contains(x, y))
    {
      consumed = true;
    }
  }
  if (drag_seek_target >= 0)
    RequestSeek(drag_seek_target);
  if (moved)
    TouchActivity();
  return consumed;
}

bool PointerButton(float x, float y, bool down)
{
  if (!Enabled())
    return false;
  const int frame = s_frame.load(std::memory_order_relaxed);
  const int last = s_last.load(std::memory_order_relaxed);
  if (frame < 0 || last < TheSettings()->start)
    return false;

  BarLayout layout;
  bool was_dragging = false;
  int final_drag_frame = -1;
  {
    std::lock_guard lock(s_ui_mutex);
    s_pointer_x = x;
    s_pointer_y = y;
    s_pointer_inside = (x >= 0.0f && x <= 1.0f && y >= 0.0f && y <= 1.0f);
    layout = s_layout;
    if (!down && s_dragging)
    {
      was_dragging = true;
      s_dragging = false;
      final_drag_frame = layout.valid ? FrameForTrackX(x, layout) : s_drag_frame;
      s_drag_frame = -1;
    }
  }

  if (was_dragging)
  {
    if (final_drag_frame >= 0)
      RequestSeek(final_drag_frame);
    return true;
  }

  if (!down || !layout.valid || !layout.bar.Contains(x, y))
    return false;

  TouchActivity();
  if (layout.track_hit.Contains(x, y))
  {
    const int target = FrameForTrackX(x, layout);
    {
      std::lock_guard lock(s_ui_mutex);
      s_dragging = true;
      s_drag_frame = target;
      s_last_drag_seek_ms = NowMs();
    }
    RequestSeek(target);
    return true;
  }
  if (layout.btn_stop.Contains(x, y))
  {
    Core::Stop(Core::System::GetInstance());
    return true;
  }
  if (layout.btn_play.Contains(x, y))
  {
    s_paused = !s_paused.load();
    TouchActivity();
    return true;
  }
  if (layout.btn_back.Contains(x, y))
  {
    RequestRelativeSeek(-STEP_SKIP_FRAMES);
    return true;
  }
  if (layout.btn_fwd.Contains(x, y))
  {
    RequestRelativeSeek(STEP_SKIP_FRAMES);
    return true;
  }
  if (layout.btn_step_back.Contains(x, y))
  {
    StepFrame(-1);
    return true;
  }
  if (layout.btn_step_fwd.Contains(x, y))
  {
    StepFrame(1);
    return true;
  }
  if (layout.btn_prev_level.Contains(x, y))
  {
    JumpLevel(-1);
    return true;
  }
  if (layout.btn_next_level.Contains(x, y))
  {
    JumpLevel(1);
    return true;
  }
  if (layout.btn_speed_down.Contains(x, y))
  {
    AdjustSpeed(-1);
    return true;
  }
  if (layout.btn_speed_up.Contains(x, y))
  {
    AdjustSpeed(1);
    return true;
  }
  if (layout.btn_speed.Contains(x, y))
  {
    CycleSpeed();
    return true;
  }
  return true;
}

bool ClickControls(float x, float y)
{
  const bool pressed = PointerButton(x, y, true);
  if (pressed)
    PointerButton(x, y, false);
  return pressed;
}

bool KeyEvent(ReplayKey key, bool repeat)
{
  if (!Enabled())
    return false;
  switch (key)
  {
  case ReplayKey::Space:
  case ReplayKey::K:
    if (!repeat)
    {
      s_paused = !s_paused.load();
      TouchActivity();
    }
    return true;
  case ReplayKey::Left:
    RequestRelativeSeek(-STEP_SKIP_FRAMES);
    return true;
  case ReplayKey::Right:
    RequestRelativeSeek(STEP_SKIP_FRAMES);
    return true;
  case ReplayKey::J:
    RequestRelativeSeek(-BIG_SKIP_FRAMES);
    return true;
  case ReplayKey::L:
    RequestRelativeSeek(BIG_SKIP_FRAMES);
    return true;
  case ReplayKey::Comma:
    StepFrame(-1);
    return true;
  case ReplayKey::Period:
    StepFrame(1);
    return true;
  case ReplayKey::Minus:
    if (!repeat)
      AdjustSpeed(-1);
    return true;
  case ReplayKey::Plus:
    if (!repeat)
      AdjustSpeed(1);
    return true;
  case ReplayKey::Zero:
    if (!repeat)
      ResetSpeed();
    return true;
  case ReplayKey::P:
  case ReplayKey::PageUp:
    if (!repeat)
      JumpLevel(-1);
    return true;
  case ReplayKey::N:
  case ReplayKey::PageDown:
    if (!repeat)
      JumpLevel(1);
    return true;
  case ReplayKey::Home:
    if (!repeat)
      RequestSeek(TheSettings()->start);
    return true;
  case ReplayKey::Q:
  case ReplayKey::Escape:
    if (!repeat)
      Core::Stop(Core::System::GetInstance());
    return true;
  }
  return false;
}

std::optional<int> OnBoundary(Core::System& system,
                              const std::function<GCPadStatus()>& read_local_pad)
{
  Player& player = ThePlayer();
  if (!player.started)
    Start(system, player);
  if (player.ended)
    return std::nullopt;

  PollControllerShortcuts(player, read_local_pad);

  int frame = player.running + 1;
  std::optional<int> rewound;
  if (player.loaded_initial_state)
  {
    rewound = 0;
    player.loaded_initial_state = false;
  }

  int requested = s_requested_frame.exchange(-1, std::memory_order_acq_rel);
  int step_fwd = s_step_forward.load(std::memory_order_relaxed);
  if (s_paused.load(std::memory_order_relaxed) && requested < 0 && step_fwd <= 0 &&
      !player.seeking && player.running >= player.target)
  {
    Status("paused");
    s_mute_audio.store(true, std::memory_order_relaxed);
    auto last_present = std::chrono::steady_clock::now();
    auto present_now = [&] {
      AsyncRequests::GetInstance()->PushEvent([] {
        if (g_presenter)
          g_presenter->RepresentLast();
      });
      last_present = std::chrono::steady_clock::now();
    };
    present_now();
    do
    {
      if (Core::GetState(system) == Core::State::Stopping)
        return std::nullopt;
      PollControllerShortcuts(player, read_local_pad);
      const auto now = std::chrono::steady_clock::now();
      if (s_ui_dirty.load(std::memory_order_relaxed) &&
          now - last_present >= std::chrono::milliseconds(16))
      {
        s_ui_dirty.store(false, std::memory_order_relaxed);
        present_now();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      requested = s_requested_frame.exchange(-1, std::memory_order_acq_rel);
      step_fwd = s_step_forward.load(std::memory_order_relaxed);
    } while (s_paused.load(std::memory_order_relaxed) && requested < 0 && step_fwd <= 0);
    player.reported = false;
    player.port->ResetPacing();
  }

  if (step_fwd > 0)
  {
    s_step_forward.fetch_sub(1, std::memory_order_relaxed);
    // Keep the current state in StepRing so stepping back immediately afterwards is instant.
    if (!player.watch.IsOpen() && !player.cache.HasStepFrame(frame))
    {
      if (PodraceReplay::CaptureState(system, &player.step_image))
        player.cache.StoreStepFrame(frame, player.step_image);
    }
    player.target = frame;
  }

  const Settings& s = *TheSettings();
  // A RAM trace is chronological and is used by the launcher to split older recordings.
  if (requested >= 0 && !player.watch.IsOpen())
  {
    player.target = requested;
    player.seeked = true;
    s_seeked.store(true, std::memory_order_relaxed);

    // 1. Instant hit in StepRing (for single-frame reverse stepping).
    Rollback::MachineImage img;
    if (player.cache.LoadStepFrame(requested, &img))
    {
      if (!RestoreImage(system, player, std::move(img), requested))
      {
        End(system, player, "couldn't restore a replay step frame", true);
        return std::nullopt;
      }
      frame = requested;
      rewound = frame;
    }
    else
    {
      // 2. Bidirectional jump via ReplayCache (both backward AND forward past cached checkpoints!).
      const auto best = player.cache.NearestCheckpoint(requested);
      const bool should_jump =
          requested < frame || (best.has_value() && *best > frame + 30 && *best <= requested);
      if (should_jump)
      {
        if (!best.has_value() || !player.cache.Load(*best, &img))
        {
          End(system, player, "couldn't restore a replay checkpoint", true);
          return std::nullopt;
        }
        if (!RestoreImage(system, player, std::move(img), *best))
        {
          End(system, player, "couldn't restore a replay checkpoint", true);
          return std::nullopt;
        }
        frame = *best;
        rewound = frame;
      }
    }
  }
  else if (requested >= 0 && player.watch.IsOpen())
  {
    // Forward-only seek while recording a RamWatch trace.
    if (requested >= frame)
      player.target = requested;
  }

  // Initial seek from ORCA_LINK_REPLAY_FROM can also jump immediately using the local disk cache!
  if (frame == 0 && player.target > 30 && !player.watch.IsOpen())
  {
    if (const auto best = player.cache.NearestCheckpoint(player.target); best && *best > 0)
    {
      Rollback::MachineImage img;
      if (player.cache.Load(*best, &img) && RestoreImage(system, player, std::move(img), *best))
      {
        player.seeked = true;
        s_seeked.store(true, std::memory_order_relaxed);
        frame = *best;
        rewound = frame;
      }
    }
  }

  if (frame > player.last)
  {
    const std::string base =
        frame == static_cast<int>(player.recording.size()) ? "end of the replay" :
                                                             "end of the clip";
    const std::string reason =
        player.seeked ? (base + " (seeked, not verified)") : base;
    End(system, player, reason, false);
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
      AddMarkerSorted(
          PodraceReplay::Marker{static_cast<u32>(frame), PodraceReplay::kMarkerDesync, 0, 0});
      End(system, player,
          fmt::format(
              "it no longer matches the run (Desync at frame {}: {:016x} here, {:016x} there)",
              frame, actual, record.checksum),
          true);
      return std::nullopt;
    }
    ++player.checked;
  }

  bool level_changed = false;
  SampleLiveMarkers(system, player, frame, &level_changed);

  // Save checkpoints asynchronously (keyframes every 60 s + frame 0, deltas every 10 s and on
  // level changes).
  if (!player.watch.IsOpen())
  {
    const bool want_keyframe = (frame == 0) || (frame % KEYFRAME_INTERVAL == 0);
    const bool want_delta = (frame % CHECKPOINT_INTERVAL == 0) || (frame == s.from) ||
                            (level_changed && !player.cache.HasNear(frame, LEVEL_CHECKPOINT_MIN_GAP));
    if ((want_keyframe || want_delta) && !player.cache.Has(frame))
    {
      Rollback::MachineImage snap;
      if (PodraceReplay::CaptureState(system, &snap))
      {
        player.cache.StoreAsync(frame, std::move(snap), want_keyframe);
        s_max_cached.store(std::max(s_max_cached.load(std::memory_order_relaxed), frame),
                           std::memory_order_relaxed);
      }
    }

    // When seeking into a paused frame (e.g. first `,` step-back), populate StepRing on the last
    // 16 frames so subsequent `,` presses are instant.
    if (s_paused.load(std::memory_order_relaxed) && frame <= player.target &&
        player.target - frame < STEP_BACK_PRECAPTURE && !player.cache.HasStepFrame(frame))
    {
      if (PodraceReplay::CaptureState(system, &player.step_image))
        player.cache.StoreStepFrame(frame, player.step_image);
    }
  }

  player.watch.Sample(system, frame);
  player.watch.Write(frame + 1);
  player.port->SetPads(frame, record.pads);
  player.running = frame;
  s_frame.store(frame, std::memory_order_relaxed);
  UpdateSeek(system, player, frame, requested >= 0);
  return rewound;
}
}  // namespace Rollback::LinkReplay
