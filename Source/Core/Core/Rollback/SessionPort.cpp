// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/SessionPort.h"

#include <algorithm>
#include <chrono>
#include <optional>
#include <thread>

#include "Common/Logging/Log.h"
#include "Core/Core.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/PadCodec.h"
#include "Core/Orca/Session/Replay.h"
#include "Core/Rollback/Diag.h"
#include "Core/Rollback/OnlineMatch.h"
#include "Core/System.h"
#include "VideoCommon/Fifo.h"
#include "VideoCommon/Present.h"

namespace Rollback
{
namespace
{
RingPort* s_active = nullptr;

// How long a time-sync wait holds this machine: one NTSC (60 Hz) frame.
constexpr std::chrono::microseconds FRAME_PERIOD{16'667};
}  // namespace

RingPort::RingPort(Core::System& system, int max_rollback, bool unthrottled,
                   std::optional<int> replay_checksum_every)
    : m_system(system), m_replay_checksum_every(replay_checksum_every), m_unthrottled(unthrottled)
{
  const auto capacity = static_cast<std::size_t>(max_rollback) + 2;
  if (m_replay_checksum_every)
    m_replay_checksums.resize(capacity);
  else
    m_ring.emplace(capacity);

  // Until the session sets them, every port reads as connected with nothing pressed.
  m_pads.fill(Orca::Net::DecodePad(Orca::Net::Pad{}));
  s_active = this;
  if (m_unthrottled)
    Core::SetIsThrottlerTempDisabled(true);
  if (g_presenter && m_system.GetFifo().DualCoreNG())
    g_presenter->SetDefersPresents(true);
}

RingPort::~RingPort()
{
  if (g_presenter)
    g_presenter->SetDefersPresents(false);
  if (s_active == this)
    s_active = nullptr;
  if (m_ring)
    m_ring->Reset(m_system);
  Rollback::SetResimulating(false);
  if (m_unthrottled)
    Core::SetIsThrottlerTempDisabled(false);
}

RingPort* RingPort::Active()
{
  return s_active;
}

bool RingPort::Save(int frame)
{
  // A stalled boundary asks for the same frame again; nothing has run since.
  if (m_saved_since_run == frame)
    return true;
  if (m_replay_checksum_every)
  {
    const int interval = *m_replay_checksum_every;
    if (frame % interval == 0)
    {
      auto& memory = m_system.GetMemory();
      const auto mem2 = memory.GetEXRAM() ?
                            std::span<const u8>(memory.GetEXRAM(), memory.GetExRamSize()) :
                            std::span<const u8>{};
      m_replay_checksums[(frame / interval) % m_replay_checksums.size()] =
          std::pair{frame, RamChecksum({memory.GetRAM(), memory.GetRamSize()}, mem2)};
    }
    m_saved_since_run = frame;
    return true;
  }
  const auto start = std::chrono::steady_clock::now();
  const bool allocated = m_ring->Save(m_system, frame);
  double ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  if (Diag::SnapTime())
    Diag::AddPortSave(ms);
  // A slot's first use allocates ~100 MB, so it is not a representative sample. Otherwise blend in
  // 1/8 of each sample, capped at 4x the estimate so one slow save barely moves it.
  if (!allocated)
  {
    if (m_save_ms > 0)
      ms = std::min(ms, 4 * m_save_ms);
    m_save_ms = m_save_ms == 0 ? ms : m_save_ms + (ms - m_save_ms) / 8;
  }
  m_saved_since_run = frame;
  return true;
}

bool RingPort::SaveChecksum(int frame)
{
  for (const auto& entry : m_direct_checksums)
  {
    if (entry && entry->first == frame)
      return true;
  }
  auto& memory = m_system.GetMemory();
  const auto mem2 = memory.GetEXRAM() ?
                        std::span<const u8>(memory.GetEXRAM(), memory.GetExRamSize()) :
                        std::span<const u8>{};
  m_direct_checksums[m_direct_checksum_next] =
      std::pair{frame, RamChecksum({memory.GetRAM(), memory.GetRamSize()}, mem2)};
  m_direct_checksum_next = (m_direct_checksum_next + 1) % m_direct_checksums.size();
  return true;
}

void RingPort::ReleaseSnapshots()
{
  if (m_ring)
    m_ring->Pause(m_system);
  m_saved_since_run = -1;
}

bool RingPort::Load(int frame)
{
  if (!m_ring)
    return false;

  // Loading re-anchors the throttle. Keep the current reference so the time the rollback takes is
  // made up afterwards.
  if (!m_resimulating && !m_reference_before_load)
    m_reference_before_load = m_system.GetCoreTiming().GetThrottleReference();
  m_saved_since_run = -1;
  const auto start = std::chrono::steady_clock::now();
  const bool loaded = m_ring->Load(m_system, frame);
  if (Diag::SnapTime())
  {
    Diag::AddPortLoad(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }
  return loaded;
}

void RingPort::SetPads(int frame, const Orca::Net::Pads& pads)
{
  Orca::Net::ReplayRecordingScope::RecordPads(frame, pads);
  // Called once for every frame about to run.
  for (std::size_t port = 0; port < pads.size(); ++port)
    m_pads[port] = Orca::Net::DecodePad(pads[port]);
  m_saved_since_run = -1;
}

void RingPort::SetCatchingUp(bool catching_up)
{
  if (catching_up == m_catching_up)
    return;
  m_catching_up = catching_up;
  Rollback::SetResimulating(m_catching_up || m_resimulating);
  if (!catching_up)
  {
    m_reference_before_load.reset();
    ResetPacing();
  }
}

bool RingPort::LoadImage(MachineImage image, int frame)
{
  m_saved_since_run = -1;
  return m_ring && m_ring->LoadMachineImage(m_system, std::move(image), frame);
}

void RingPort::SetResimulating(bool resimulating)
{
  // While re-running, emulation is unthrottled, rendering is skipped and audio is dropped.
  m_resimulating = resimulating;
  Rollback::SetResimulating(resimulating || m_catching_up);
  if (!resimulating && m_reference_before_load)
  {
    m_system.GetCoreTiming().SetThrottleReference(*m_reference_before_load);
    m_reference_before_load.reset();
  }
}

std::optional<u64> RingPort::SnapshotChecksum(int frame)
{
  for (const auto& entry : m_direct_checksums)
  {
    if (entry && entry->first == frame)
      return entry->second;
  }
  if (m_ring)
  {
    // Hashed on a worker so the frame that asks doesn't pay for all of RAM: nullopt until it is
    // done, and the session asks again at the next boundary. YG_COW_SYNC_CHECKSUM=1 hashes in the
    // frame instead, as before.
    static const bool sync = Orca::GetEnv("YG_COW_SYNC_CHECKSUM") == "1";
    return sync ? m_ring->RamChecksum(frame) : m_ring->RamChecksumAsync(frame);
  }
  const int interval = *m_replay_checksum_every;
  const auto& entry = m_replay_checksums[(frame / interval) % m_replay_checksums.size()];
  if (entry && entry->first == frame)
    return entry->second;
  return std::nullopt;
}

void RingPort::ResetPacing()
{
  m_reference_before_load.reset();
  m_system.GetCoreTiming().ResetThrottleToNow();
}

namespace
{
Orca::Net::Step StepSessionImpl(
    Orca::Net::Session& session, Orca::Net::Game& game, int completed_frame,
    const std::function<Orca::Net::Pad(int)>& sample_local, const std::function<bool()>& stopping,
    std::chrono::microseconds stall_wait, std::chrono::milliseconds give_up_after, bool* gave_up,
    std::chrono::nanoseconds* waited_time,
    const std::function<bool(std::chrono::steady_clock::time_point)>& hold_silence,
    OnlineMatch::StallBudget* stall_budget,
    const std::function<bool(std::chrono::steady_clock::time_point)>& room_recovering,
    const std::function<void(std::chrono::microseconds)>& stall_sleep)
{
  const auto step_start = std::chrono::steady_clock::now();
  Orca::Net::Pads local_pads{};
  const auto sample = [&] {
    const int lead = session.LocalSeat();
    local_pads[lead] = sample_local(lead);
    for (int seat = 0; seat < Orca::Net::MAX_SEATS; ++seat)
      if (seat != lead && session.IsLocal(seat))
        local_pads[seat] = sample_local(seat);
  };
  sample();
  bool waited = false;
  // From the end of the first call that said wait or stall to the start of the last call.
  std::optional<std::chrono::steady_clock::time_point> wait_from;
  const auto end_wait = [&](std::chrono::steady_clock::time_point until) {
    if (waited_time && wait_from && until > *wait_from)
      *waited_time += until - *wait_from;
  };
  std::optional<std::chrono::steady_clock::time_point> held_since;
  std::optional<std::chrono::steady_clock::time_point> stall_start;
  const auto finish = [&](Orca::Net::Step result) {
    if (stall_budget)
      stall_budget->FinishStep(stall_start, std::chrono::steady_clock::now(), session.InputStalled(),
                               result.kind != Orca::Net::StepKind::Ended);
    return result;
  };
  std::chrono::steady_clock::time_point last_poll;
  // Whether this call has held the emulator longer than give_up_after. A gap of over a second
  // between polls means this process was suspended (e.g. the computer slept), not that the other
  // side went away, so the timer restarts.
  const auto held_too_long = [&] {
    const auto now = std::chrono::steady_clock::now();
    if (!held_since || now - last_poll > std::chrono::seconds(1))
      held_since = now;
    last_poll = now;
    if (give_up_after.count() <= 0 || now - *held_since <= give_up_after)
      return false;
    if (hold_silence && hold_silence(now))
    {
      if (stall_budget)
        stall_budget->ObserveRecovery(true);
      return false;
    }
    if (gave_up)
      *gave_up = true;
    return true;
  };
  const auto budget_too_long = [&](std::chrono::steady_clock::time_point now,
                                   std::chrono::steady_clock::time_point since) {
    if (!stall_budget || !stall_budget->Poll(now, since, room_recovering && room_recovering(now)))
      return false;
    WARN_LOG_FMT(ROLLBACK,
                 "Online: held on the other players for {} s of the last {} s: they count "
                 "as silent",
                 OnlineMatch::StallBudget::STALL_BUDGET.count(),
                 OnlineMatch::StallBudget::STALL_WINDOW.count());
    if (gave_up)
      *gave_up = true;
    return true;
  };
  while (true)
  {
    const auto call_start = std::chrono::steady_clock::now();
    const Orca::Net::Step step = session.OnBoundary(completed_frame, local_pads[session.LocalSeat()], &local_pads);
    if (step.kind == Orca::Net::StepKind::Wait || step.kind == Orca::Net::StepKind::Stall)
    {
      if (!wait_from)
        wait_from = std::chrono::steady_clock::now();
    }
    if (step.kind == Orca::Net::StepKind::Wait)
    {
      // Time sync: this machine is ahead. Hold one frame, then pace from now so the throttle
      // doesn't race to make up the held frame.
      if (stopping() || budget_too_long(std::chrono::steady_clock::now(), step_start) ||
          held_too_long())
      {
        end_wait(std::chrono::steady_clock::now());
        return finish({Orca::Net::StepKind::Ended, step.frame});
      }
      std::this_thread::sleep_for(FRAME_PERIOD);
      waited = true;
      // The session decides a wait before sampling, so the frame uses the pad read now.
      sample();
      continue;
    }
    if (step.kind != Orca::Net::StepKind::Stall)
    {
      end_wait(call_start);
      if (waited)
        game.ResetPacing();
      return finish(step);
    }
    const auto poll_time = std::chrono::steady_clock::now();
    if (!stall_start)
      stall_start = step_start;
    if (stopping() || budget_too_long(poll_time, *stall_start) || held_too_long())
    {
      end_wait(std::chrono::steady_clock::now());
      return finish({Orca::Net::StepKind::Ended, step.frame});
    }
    if (stall_wait.count() > 0)
    {
      if (stall_sleep)
        stall_sleep(stall_wait);
      else
        std::this_thread::sleep_for(stall_wait);
    }
  }
}
}  // namespace

Orca::Net::Step StepSession(Orca::Net::Session& session, Orca::Net::Game& game, int completed_frame,
                            const std::function<Orca::Net::Pad()>& sample_local,
                            const std::function<bool()>& stopping,
                            std::chrono::microseconds stall_wait,
                            std::chrono::milliseconds give_up_after, bool* gave_up,
                            std::chrono::nanoseconds* waited_time,
                            const std::function<bool(std::chrono::steady_clock::time_point)>&
                                hold_silence,
                            OnlineMatch::StallBudget* stall_budget,
                            const std::function<bool(std::chrono::steady_clock::time_point)>&
                                room_recovering)
{
  return StepSessionImpl(
      session, game, completed_frame,
      [&](int seat) { return seat == session.LocalSeat() ? sample_local() : Orca::Net::Pad{}; },
      stopping, stall_wait, give_up_after, gave_up, waited_time, hold_silence, stall_budget,
      room_recovering, {});
}

Orca::Net::Step StepSessionWithWait(
    Orca::Net::Session& session, Orca::Net::Game& game, int completed_frame,
    const std::function<Orca::Net::Pad()>& sample_local, const std::function<bool()>& stopping,
    std::chrono::microseconds stall_wait,
    const std::function<void(std::chrono::microseconds)>& stall_sleep,
    std::chrono::milliseconds give_up_after, bool* gave_up, std::chrono::nanoseconds* waited_time)
{
  return StepSessionImpl(
      session, game, completed_frame,
      [&](int seat) { return seat == session.LocalSeat() ? sample_local() : Orca::Net::Pad{}; },
      stopping, stall_wait, give_up_after, gave_up, waited_time, {}, nullptr, {}, stall_sleep);
}

Orca::Net::Step StepSession(Orca::Net::Session& session, Orca::Net::Game& game, int completed_frame,
                            const std::function<Orca::Net::Pad(int)>& sample_local,
                            const std::function<bool()>& stopping,
                            std::chrono::microseconds stall_wait,
                            std::chrono::milliseconds give_up_after, bool* gave_up,
                            std::chrono::nanoseconds* waited_time,
                            const std::function<bool(std::chrono::steady_clock::time_point)>&
                                hold_silence,
                            OnlineMatch::StallBudget* stall_budget,
                            const std::function<bool(std::chrono::steady_clock::time_point)>&
                                room_recovering)
{
  return StepSessionImpl(session, game, completed_frame, sample_local, stopping, stall_wait,
                         give_up_after, gave_up, waited_time, hold_silence, stall_budget,
                         room_recovering, {});
}
}  // namespace Rollback
