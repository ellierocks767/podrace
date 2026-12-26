// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <map>
#include <string>
#include <string_view>

#include "Common/CommonTypes.h"

namespace Core
{
class CPUThreadGuard;
}
namespace DiscIO
{
class VolumeDisc;
}

namespace Orca::Lsw1::GameMods
{
constexpr u32 BASE = 0x81800000;
constexpr u32 CAPACITY = 1 << 20;
constexpr u32 MAX_MODS = 64;

// Prepared before boot. Once the game starts the only mutable state is in guest memory.
struct Patch
{
  u32 stock;
  u32 value;
  std::string owner;
  bool call = false;
};
struct Plan
{
  std::string image;
  std::map<u32, Patch> patches;
  std::string key;
};

// Parses one untrusted mod.gcm (Launcher/gc/FORMAT.md). On error discard the whole plan.
std::string Append(Plan& plan, std::string_view id, std::string_view file);
std::string Prepare(const DiscIO::VolumeDisc* disc);
std::string_view Key();
bool Install(const Core::CPUThreadGuard& guard);
void OnBoundary(const Core::CPUThreadGuard& guard, bool resimulating);
}  // namespace Orca::Lsw1::GameMods
