// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/Games/Lsw1/DropOut.h"

#include "Common/CommonTypes.h"
#include "Core/Core.h"
#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Games/Lsw1/Nameplates.h"
#include "Core/Orca/Profile.h"
#include "Core/System.h"

namespace Orca::Lsw1
{
namespace
{
// Addresses from the matching decompilation (lsw1-decomp, config/GL5E4F/symbols.txt),
// matching game/main.c fn_8009ED84 and game/levels.c fn_800B203C.
constexpr u32 kPlayers = 0x801D5338;       // gPlayer1Pointer[2]
constexpr u32 kFlags = 0x20C;              // NUGAMEOBJECT_s::flags
constexpr u32 kJoined = 0x01000000;        // player is dropped in (human-controlled)
constexpr u32 kLevel = 0x80409410;         // lbl_80409410 (current level struct pointer)
constexpr u32 kLevelId = 0x198;            // level area id
constexpr u32 kLevelInfo = 0x1A8;          // level info struct pointer (+4: flags)
constexpr u32 kHudOff = 0x4000;            // status/special screens where both pads may navigate
constexpr u32 kMenuDepth = 0x80408A24;     // gMenuDepth
constexpr u32 kMenuStack = 0x803D906C;     // gMenuStack
constexpr u32 kMenuEntry = 0xE0;
constexpr u32 kMenuEntries = 10;           // gMenuStack is 0x8C0 bytes
constexpr u32 kMenuId = 0x14;              // s16; -1 when no menu is open
constexpr u32 kCutsceneActive = 0x8040AFAC;
constexpr u32 kPaused = 0x8040912C;
constexpr u32 kInputDisabled = 0x80409118;
constexpr u32 kForceMode1 = 0x80408FA0;
constexpr u32 kPendingLevel = 0x804093B0;  // s32; -1 when no level load is pending
constexpr u32 kDemoState = 0x80408EA8;     // 0 during normal play
constexpr u32 kMem1 = 0x80000000;
constexpr u32 kMem1End = 0x81800000;

bool InMem1(u32 address)
{
  return address >= kMem1 && address < kMem1End;
}

bool Word(const Orca::UX::GuestMemory& memory, u32 address)
{
  return memory.Valid(address) && memory.Valid(address + 3);
}

bool MenuClosed(const Orca::UX::GuestMemory& memory)
{
  if (!Word(memory, kMenuDepth))
    return false;
  const u32 depth = memory.Read32(kMenuDepth);
  if (depth >= kMenuEntries)
    return false;
  const u32 at = kMenuStack + depth * kMenuEntry + kMenuId;
  if (!memory.Valid(at) || !memory.Valid(at + 1))
    return false;
  return static_cast<s16>(memory.Read16(at)) == -1;
}
}  // namespace

std::optional<int> DroppedOutSeat(const Orca::UX::GuestMemory& memory)
{
  if (!Word(memory, kLevel) || !Word(memory, kCutsceneActive) || !Word(memory, kPaused) ||
      !Word(memory, kInputDisabled) || !Word(memory, kForceMode1) || !Word(memory, kPendingLevel) ||
      !Word(memory, kDemoState) || !Word(memory, kPlayers) || !Word(memory, kPlayers + 4))
  {
    return std::nullopt;
  }

  if (memory.Read32(kCutsceneActive) != 0 || memory.Read32(kPaused) != 0 ||
      memory.Read32(kInputDisabled) != 0 || memory.Read32(kForceMode1) != 0 ||
      memory.Read32(kDemoState) != 0 || static_cast<s32>(memory.Read32(kPendingLevel)) != -1)
  {
    return std::nullopt;
  }

  if (!MenuClosed(memory))
    return std::nullopt;

  const u32 level = memory.Read32(kLevel);
  if (!InMem1(level) || !Word(memory, level + kLevelId) || !Word(memory, level + kLevelInfo))
    return std::nullopt;

  const u32 area = memory.Read32(level + kLevelId);
  // Title / status / hidden frontend areas read both pads directly (mode 1 in fn_8009ED84).
  if (area == 0x7C || area == 0x7D || area == 0x7E)
    return std::nullopt;

  const u32 info = memory.Read32(level + kLevelInfo);
  if (!InMem1(info) || !Word(memory, info + 4))
    return std::nullopt;
  if ((memory.Read32(info + 4) & kHudOff) != 0)
    return std::nullopt;

  bool joined[2] = {false, false};
  for (int i = 0; i < 2; ++i)
  {
    const u32 ptr = memory.Read32(kPlayers + static_cast<u32>(i * 4));
    if (InMem1(ptr) && Word(memory, ptr + kFlags))
      joined[i] = (memory.Read32(ptr + kFlags) & kJoined) != 0;
  }

  if (joined[0] == joined[1])
    return std::nullopt;
  return joined[0] ? 1 : 0;
}

std::optional<int> DroppedOutSeat(Core::System& system)
{
  const Orca::Profile* profile = Orca::ActiveProfile();
  if (!profile || profile->game_id != Orca::UX::Lsw1::GAME_ID)
    return std::nullopt;
  Core::CPUThreadGuard guard(system);
  Orca::UX::GuardMemory memory(guard);
  return DroppedOutSeat(memory);
}
}  // namespace Orca::Lsw1
