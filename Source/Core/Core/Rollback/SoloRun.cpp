// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/SoloRun.h"

#include <array>
#include <span>
#include <string>

#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/PadCodec.h"
#include "Core/Orca/Session/Session.h"
#include "Core/Orca/UX/Overlay.h"
#include "Core/Rollback/Loopback.h"
#include "Core/Rollback/RamWatch.h"
#include "Core/Rollback/Rollback.h"
#include "Core/System.h"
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
  File::IOFile record;
  RamWatch watch;
  int last_port_two = -1;
};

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
    if (run.record.Open(record, "wb"))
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

// The game's port 2: the GameCube adapter's port 2, when port 1 plays on the adapter.
Orca::Net::Pad PortTwo(Run& run)
{
  const bool adapter =
      UsesLocalGameCubeAdapter() && GCAdapter::IsDetected(nullptr) && GCAdapter::DeviceConnected(1);
  GCPadStatus pad;
  if (adapter)
    pad = GCAdapter::Input(1);
  const bool plugged = adapter && pad.isConnected;
  if (run.last_port_two != static_cast<int>(plugged))
  {
    run.last_port_two = static_cast<int>(plugged);
    NOTICE_LOG_FMT(ROLLBACK, "Solo: port 2 is {}",
                   plugged ? "the GameCube adapter's port 2" : "unplugged");
  }
  return plugged ? Orca::Net::EncodePad(pad) : Orca::Net::UNPLUGGED_PAD;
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
  if (!run.record.WriteString(Loopback::FormatRecordedFrame(run.frame, pads, checksum)))
  {
    ERROR_LOG_FMT(ROLLBACK, "Solo: couldn't write the run's recording; it stops at frame {}",
                  run.frame);
    run.record.Close();
    return;
  }
  // Once a second: a run the launcher stops loses at most that much.
  if (run.frame % CHECKSUM_EVERY == 0)
    run.record.Flush();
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
    run.pads[1] = PortTwo(run);
  }
  run.have_pads = true;

  run.watch.Sample(system, run.frame);
  run.watch.Write(run.frame + 1);
  Write(run, system);
}

std::optional<GCPadStatus> Pad(int port)
{
  const Run& run = TheRun();
  if (!run.have_pads || port < 0 || port >= static_cast<int>(run.pads.size()))
    return std::nullopt;
  return Orca::Net::DecodePad(run.pads[port]);
}
}  // namespace Rollback::SoloRun
