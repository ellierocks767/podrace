// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/SoloRun.h"

#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string>

#include <fmt/format.h>
#include <picojson.h>

#include "Common/Logging/Log.h"
#include "Core/HW/GCPad.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/PadCodec.h"
#include "Core/Orca/Session/Session.h"
#include "Core/Orca/UX/Overlay.h"
#include "Core/Rollback/PodraceReplay.h"
#include "Core/Rollback/RamWatch.h"
#include "Core/Rollback/Rollback.h"
#include "Core/System.h"
#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/GCAdapter.h"

namespace Rollback::SoloRun
{
namespace
{
// As a link run records them (LinkMatch.cpp, Record), so LinkReplay checks the same frames.
constexpr int CHECKSUM_EVERY = 60;
// The first frames' pads are neutral, as a link run's are before its input delay has passed, so
// the replay's session (which has no pads for them either) runs them the same.
constexpr int NEUTRAL_FRAMES = 8;

struct Run
{
  bool started = false;
  int frame = -1;
  std::array<Orca::Net::Pad, 2> pads{};
  bool have_pads = false;
  PodraceReplay::Writer record;
  int replay_base = 0;
  bool seen_new_game = false;
  std::optional<u32> prev_new_game;
  RamWatch watch;
};

void ReportReplay(const std::string& path)
{
  picojson::object message;
  message["replay"] = picojson::value(path);
  const std::string line = fmt::format("lk {}\n", picojson::value(message).serialize());
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fflush(stdout);
}

Run& TheRun()
{
  static Run run;
  return run;
}

void Start(Run& run)
{
  run.started = true;
  const std::string perf_mode = Orca::GetEnv("ORCA_LINK_PERF");
  Orca::UX::SetPerf(perf_mode == "fps"      ? Orca::UX::Perf::Fps :
                    perf_mode == "detailed" ? Orca::UX::Perf::Detailed :
                                              Orca::UX::Perf::Off);
  if (const std::string record = Orca::GetEnv("ORCA_LINK_RECORD"); !record.empty())
  {
    if (run.record.Open(record))
      NOTICE_LOG_FMT(ROLLBACK, "Solo: recording the run to {}", record);
    else
      ERROR_LOG_FMT(ROLLBACK, "Solo: couldn't open {} to record the run", record);
  }
  if (const std::string rooms = Orca::GetEnv("ORCA_ROOM_TIMER"); !rooms.empty())
    run.watch.EnableRoomTimer(Orca::GetEnv("ORCA_LINK_WATCH"), rooms);
  if (const std::string out = Orca::GetEnv("ORCA_LINK_WATCH_OUT"); !out.empty())
    run.watch.Open(Orca::GetEnv("ORCA_LINK_WATCH"), out);
  NOTICE_LOG_FMT(ROLLBACK, "Solo: a run with no link, no input delay");
}

void Write(Run& run, Core::System& system)
{
  if (!run.record.IsOpen())
    return;
  u64 checksum = 0;
  if (run.frame % CHECKSUM_EVERY == 0)
  {
    auto& memory = system.GetMemory();
    const std::span<const u8> mem2 =
        memory.GetEXRAM() ? std::span<const u8>(memory.GetEXRAM(), memory.GetExRamSize()) :
                            std::span<const u8>{};
    checksum = RamChecksum({memory.GetRAM(), memory.GetRamSize()}, mem2);
  }
  Orca::Net::Pads pads{};
  pads[0] = run.pads[0];
  pads[1] = run.pads[1];
  pads[2] = Orca::Net::UNPLUGGED_PAD;
  pads[3] = Orca::Net::UNPLUGGED_PAD;
  if (const auto progress = PodraceReplay::ReadLsw1Progress(system))
    run.record.NoteProgress(*progress);
  if (!run.record.WriteFrame(run.frame - run.replay_base, pads, checksum))
  {
    ERROR_LOG_FMT(ROLLBACK, "Solo: couldn't write the run's recording; it stops at frame {}",
                  run.frame);
    run.record.Close();
    return;
  }
}
}  // namespace

void OnBoundary(Core::System& system, const GCPadStatus& local, bool reset)
{
  Run& run = TheRun();
  if (!run.started)
    Start(run);
  ++run.frame;

  // The pads go through the link's wire format, so the game sees exactly what the recording
  // keeps and a replay plays.
  if (run.frame < NEUTRAL_FRAMES)
  {
    run.pads = {};
  }
  else
  {
    run.pads[0] = Orca::Net::EncodePad(local);
    if (reset)
      run.pads[0][0] |= static_cast<u8>(Orca::Net::PAD_SYNCED_RESET >> 8);
    run.pads[1] = PortTwoPad();
  }
  run.have_pads = true;

  run.watch.Sample(system, run.frame);
  run.watch.Write(run.frame + 1);
  if (run.record.IsOpen())
  {
    if (const auto ng = PodraceReplay::ReadLsw1NewGameFlag(system))
    {
      if (run.prev_new_game && *run.prev_new_game == 0 && *ng != 0)
      {
        if (!run.seen_new_game && run.frame < PodraceReplay::kFirstRunGraceFrames)
        {
          run.seen_new_game = true;
          run.record.NoteNewGame();
        }
        else
        {
          run.seen_new_game = true;
          Rollback::MachineImage image;
          if (PodraceReplay::CaptureState(system, &image))
          {
            const std::string next =
                run.record.Split(PodraceReplay::NowUnix(), std::move(image));
            if (!next.empty())
            {
              run.replay_base = run.frame;
              ReportReplay(next);
            }
          }
        }
      }
      run.prev_new_game = *ng;
    }
  }
  Write(run, system);
}

Orca::Net::Pad PortTwoPad()
{
  const bool on_adapter = UsesLocalGameCubeAdapter() && GCAdapter::IsDetected(nullptr);
  const bool adapter = on_adapter && GCAdapter::DeviceConnected(1);
  GCPadStatus pad;
  if (adapter)
  {
    pad = GCAdapter::Input(1);
  }
  else
  {
    // Dolphin's port 2 mapping (GCPadNew.ini [GCPad2]), plugged only while its device is. Port 1
    // already updated the inputs this frame unless it played on the adapter.
    if (on_adapter && GCAdapter::DeviceConnected(0))
    {
      g_controller_interface.SetCurrentInputChannel(ciface::InputChannel::SerialInterface);
      g_controller_interface.UpdateInput();
    }
    pad = ::Pad::GetStatus(1);
  }
  const bool plugged = pad.isConnected;
  static int s_last_logged = -1;
  const int source = plugged ? (adapter ? 1 : 2) : 0;
  if (s_last_logged != source)
  {
    s_last_logged = source;
    NOTICE_LOG_FMT(ROLLBACK, "Port 2 is {}",
                   source == 1 ? "the GameCube adapter's port 2" :
                   source == 2 ? "Dolphin's port 2 mapping" :
                                 "unplugged");
  }
  return plugged ? Orca::Net::EncodePad(pad) : Orca::Net::UNPLUGGED_PAD;
}

std::optional<GCPadStatus> Pad(int port)
{
  const Run& run = TheRun();
  if (!run.have_pads || port < 0 || port >= static_cast<int>(run.pads.size()))
    return std::nullopt;
  return Orca::Net::DecodePad(run.pads[port]);
}
}  // namespace Rollback::SoloRun
