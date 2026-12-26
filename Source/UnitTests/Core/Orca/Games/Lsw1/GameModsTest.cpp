// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>
#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "Common/CommonPaths.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/ScopeGuard.h"
#include "Common/Swap.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Games/Lsw1/GameMods.h"
#include "Core/PowerPC/Gekko.h"
#include "Core/PowerPC/Interpreter/Interpreter.h"
#include "Core/PowerPC/MMU.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/System.h"

namespace
{
using namespace Orca::Lsw1::GameMods;

void Set(std::string& bytes, size_t at, u32 n)
{
  n = Common::swap32(n);
  std::memcpy(bytes.data() + at, &n, sizeof(n));
}

u32 Word(const std::string& bytes, size_t at)
{
  return Common::swap32(reinterpret_cast<const u8*>(bytes.data() + at));
}

// A 128-byte image with its descriptor at zero and one optional change at 32.
constexpr u32 HEADER = 64;
constexpr u32 CHANGE = HEADER + 32;
constexpr u32 END = HEADER + 128;
constexpr u32 GAME = 0x80012340;

std::string FileWith(std::initializer_list<std::pair<u32, u32>> relocations = {})
{
  std::string bytes(END + 8 * relocations.size(), '\0');
  bytes.replace(0, 4, "PGCM");
  Set(bytes, 4, 1);
  Set(bytes, 8, 1);
  bytes.replace(12, 6, "GL5E4F");
  Set(bytes, 20, 128);
  Set(bytes, 24, static_cast<u32>(relocations.size()));
  Set(bytes, 32, 0xffffffff);
  Set(bytes, 36, static_cast<u32>(bytes.size()));
  Set(bytes, HEADER, 1);
  u32 at = END;
  for (const auto& [tag, target] : relocations)
  {
    Set(bytes, at, tag);
    Set(bytes, at + 4, target);
    at += 8;
  }
  return bytes;
}

Plan Blank()
{
  Plan plan;
  plan.image.resize(1024);
  Set(plan.image, 4, BASE + 512);
  return plan;
}

std::string Refused(std::string bytes, u32 at, u32 value)
{
  Set(bytes, at, value);
  auto plan = Blank();
  return Append(plan, "test", bytes);
}

TEST(GameMods, RejectsShortOrInconsistentHeaders)
{
  const auto file = FileWith({{0x01000018, 64}});
  for (size_t size = 0; size < file.size(); ++size)
  {
    auto plan = Blank();
    EXPECT_FALSE(Append(plan, "test", file.substr(0, size)).empty()) << size;
  }
  for (u32 offset : {0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 60, 64})
    EXPECT_FALSE(Refused(file, offset, 0xfffffffe).empty()) << offset;
  EXPECT_FALSE(Refused(file, 28, 100).empty());
  EXPECT_FALSE(Refused(file, 32, 128).empty());
}

TEST(GameMods, RejectsBadWidthsTargetsAndOverlaps)
{
  const auto file = FileWith({{0x01000018, 64}, {0x02000040, 64}});
  for (u32 tag : {0u, 0x05000020u, 0x01000001u, 0x01000080u, 0x02ffffffu})
    EXPECT_FALSE(Refused(file, END, tag).empty());
  for (u32 tag : {0x01000010u, 0x0200001au, 0x02000041u, 0x03000080u})
    EXPECT_FALSE(Refused(file, END + 8, tag).empty());
  EXPECT_FALSE(Refused(file, END + 4, 128).empty());
}

TEST(GameMods, RelocatesAtEachBaseAndAllocatesPrivateZeroedMemory)
{
  auto plan = Blank();
  plan.image.resize(0x8000);
  auto file = FileWith(
      {{0x0100000c, 72}, {0x01000018, 64}, {0x02000040, 3}, {0x03000042, 3}, {0x04000044, 3}});
  Set(file, 32, 76);
  Set(file, HEADER + 16, 33);
  for (u32 i = 0; i < 2; ++i)
  {
    const u32 start = 0x8000 + 192 * i;
    ASSERT_EQ("", Append(plan, "test", file));
    EXPECT_EQ(i + 1, Word(plan.image, 16));
    EXPECT_EQ(BASE + start, Word(plan.image, 20 + i * 4));
    EXPECT_EQ(BASE + start + 64, Word(plan.image, start + 24));
    EXPECT_EQ(((start + 3) << 16) | 0x8180, Word(plan.image, start + 64));
    EXPECT_EQ(0x81810000u, Word(plan.image, start + 68));
    EXPECT_EQ(BASE + start + 128, Word(plan.image, start + 72));
    EXPECT_EQ(BASE + 512, Word(plan.image, start + 76));
    EXPECT_EQ(std::string(64, '\0'), plan.image.substr(start + 128, 64));
  }
}

TEST(GameMods, RejectsForeignOrAliasedPointers)
{
  const auto file = FileWith();
  for (u32 offset : {4, 8, 12, 16, 20, 24, 28})
    EXPECT_FALSE(Refused(file, HEADER + offset, BASE).empty());
  EXPECT_FALSE(Refused(file, 32, 20).empty());
  auto kept = FileWith({{0x0100000c, 64}});
  Set(kept, HEADER + 16, 1);
  EXPECT_FALSE(Refused(kept, 32, 64).empty());
  EXPECT_FALSE(Refused(kept, HEADER + 16, 65537).empty());
  EXPECT_FALSE(Refused(kept, END + 4, 24).empty());
}

TEST(GameMods, BuildsAnOriginalTrampolineAndRefusesClashes)
{
  auto file = FileWith({{0x01000004, 32}, {0x0100002c, 64}, {0x01000038, 68}, {0x0100003c, 72}});
  Set(file, HEADER + 8, 1);
  Set(file, CHANGE, 3);
  Set(file, CHANGE + 4, GAME);
  Set(file, CHANGE + 20, 4);
  Set(file, HEADER + 64, 0x9421ffe0);
  auto plan = Blank();
  ASSERT_EQ("", Append(plan, "wrap", file));
  EXPECT_EQ(0x9421ffe0u, Word(plan.image, 1152));
  EXPECT_EQ(BASE + 1152, Word(plan.image, 1024 + 72));
  EXPECT_EQ(0x48000000u | ((GAME + 4 - (BASE + 1156)) & 0x03fffffc), Word(plan.image, 1156));
  EXPECT_EQ(0x48000000u | (BASE + 1092 - GAME), plan.patches.at(GAME).value);
  EXPECT_NE(std::string::npos, Append(plan, "other", file).find("wrap"));
  for (u32 branch : {0x48000001u, 0x41820010u, 0x4e800020u, 0x4e800420u})
    EXPECT_FALSE(Refused(file, HEADER + 64, branch).empty());
  for (u32 address : {0x80001800u, GAME + 1, BASE, 0xfffffffcu})
    EXPECT_FALSE(Refused(file, CHANGE + 4, address).empty());
  EXPECT_FALSE(Refused(file, END + 28, 40).empty());
  EXPECT_FALSE(Refused(file, HEADER + 8, 0xffffffff).empty());
  EXPECT_FALSE(Refused(file, CHANGE, 5).empty());
}

TEST(GameMods, ValidatesBothWordArraysAndEachDestination)
{
  auto file = FileWith({{0x01000004, 32}, {0x0100002c, 64}, {0x01000030, 72}});
  Set(file, HEADER + 8, 1);
  Set(file, CHANGE, 1);
  Set(file, CHANGE + 4, GAME);
  Set(file, CHANGE + 20, 8);
  Set(file, HEADER + 68, 42);
  Set(file, HEADER + 76, 43);
  auto plan = Blank();
  ASSERT_EQ("", Append(plan, "words", file));
  EXPECT_EQ(42u, plan.patches.at(GAME + 4).stock);
  EXPECT_EQ(43u, plan.patches.at(GAME + 4).value);
  for (u32 size : {0u, 3u, 60u, 0xfffffffcu})
    EXPECT_FALSE(Refused(file, CHANGE + 20, size).empty());
  EXPECT_FALSE(Refused(file, CHANGE + 4, BASE - 4).empty());
  EXPECT_FALSE(Refused(file, END + 12, 124).empty());
  EXPECT_FALSE(Refused(file, END + 20, 124).empty());
}

TEST(GameMods, ChecksCallAndPointerKinds)
{
  auto file = FileWith({{0x01000004, 32}, {0x01000038, 72}});
  Set(file, HEADER + 8, 1);
  Set(file, CHANGE, 2);
  Set(file, CHANGE + 4, GAME);
  Set(file, CHANGE + 8, GAME - 4);
  auto plan = Blank();
  ASSERT_EQ("", Append(plan, "call", file));
  EXPECT_EQ(0x4bfffffdu, plan.patches.at(GAME).stock);
  EXPECT_TRUE(plan.patches.at(GAME).call);
  EXPECT_FALSE(Refused(file, CHANGE + 8, GAME + 1).empty());
  EXPECT_FALSE(Refused(file, END + 12, 73).empty());
  Set(file, CHANGE, 4);
  Set(file, CHANGE + 20, 4);
  Set(file, END + 12, 73);
  plan = Blank();
  ASSERT_EQ("", Append(plan, "pointer", file));
  EXPECT_EQ(BASE + 1024 + 73, plan.patches.at(GAME).value);
  EXPECT_FALSE(Refused(file, CHANGE + 20, 0).empty());
}

TEST(GameMods, EnforcesTotalSpaceAndTableLimits)
{
  auto plan = Blank();
  plan.image.resize(CAPACITY - 128);
  EXPECT_EQ("", Append(plan, "last", FileWith()));
  EXPECT_FALSE(Append(plan, "overflow", FileWith()).empty());
  plan = Blank();
  for (u32 i = 0; i < MAX_MODS; ++i)
    ASSERT_EQ("", Append(plan, "test", FileWith()));
  EXPECT_FALSE(Append(plan, "extra", FileWith()).empty());
}

// Runs the shipped runtime.bin's step, from the game's pads to what a mod is given.
TEST(GameMods, GivesModsTheGamesButtons)
{
  std::string image;
  ASSERT_TRUE(
      File::ReadFileToString(File::GetSysDirectory() + "Orca/Mods/GL5E4F/runtime.bin", image));

  const std::string old_user = File::GetUserPath(D_USER_IDX);
  const std::string directory = File::CreateTempDir();
  File::SetUserPath(D_USER_IDX, directory + DIR_SEP);
  Config::Init();
  SConfig::Init();
  auto& system = Core::System::GetInstance();
  system.Initialize();
  const bool old_wii = system.IsWii();
  system.SetIsWii(false);
  auto& memory = system.GetMemory();
  memory.Init();
  auto& ppc = system.GetPPCState();
  // The runtime's own address, over memory that a console without mods has too.
  constexpr u32 PHYSICAL = 0x01000000;
  ppc.spr[SPR_IBAT0U] = ppc.spr[SPR_DBAT0U] = 0x80001fff;
  ppc.spr[SPR_IBAT0L] = ppc.spr[SPR_DBAT0L] = 0x00000002;
  ppc.spr[SPR_IBAT3U] = ppc.spr[SPR_DBAT3U] = BASE | 0x1f;
  ppc.spr[SPR_IBAT3L] = ppc.spr[SPR_DBAT3L] = PHYSICAL | 2;
  ppc.msr.IR = ppc.msr.DR = 1;
  system.GetMMU().IBATUpdated();
  system.GetMMU().DBATUpdated();
  system.GetPowerPC().MSRUpdated();
  Core::DeclareAsCPUThread();
  Common::ScopeGuard restore = [&] {
    Core::UndeclareAsCPUThread();
    for (const int spr : {SPR_IBAT0U, SPR_IBAT0L, SPR_DBAT0U, SPR_DBAT0L, SPR_IBAT3U, SPR_IBAT3L,
                          SPR_DBAT3U, SPR_DBAT3L, SPR_LR})
      ppc.spr[spr] = 0;
    ppc.msr.IR = ppc.msr.DR = 0;
    ppc.gpr[1] = ppc.pc = ppc.npc = 0;
    system.GetPowerPC().MSRUpdated();
    system.GetMMU().IBATUpdated();
    system.GetMMU().DBATUpdated();
    memory.Shutdown();
    system.SetIsWii(old_wii);
    SConfig::Shutdown();
    Config::Shutdown();
    File::SetUserPath(D_USER_IDX, old_user);
    File::DeleteDirRecursively(directory);
  };

  constexpr u32 PADS = 0x002292c0, PORTS = 0x0040a3c4, RETURN = 0x00003000;
  constexpr u32 PLAYERS = PHYSICAL + 280;  // Runtime::input.pads
  memory.CopyToEmu(PHYSICAL, image.data(), image.size());
  memory.Write_U32(0x4e800020, 0x0010bc08);  // The game's own function: blr
  memory.Write_U32(1, PORTS);                // Player 1 is on the second port
  memory.Write_U32(0, PORTS + 4);

  const auto held = [&](u16 buttons, u8 left = 0, u8 right = 0) {
    memory.Write_U16(buttons, PADS + 12);
    memory.Write_U8(left, PADS + 12 + 6);
    memory.Write_U8(right, PADS + 12 + 7);
    ppc.gpr[1] = 0x80700000;
    LR(ppc) = 0x80000000 | RETURN;
    ppc.pc = Word(image, 8);
    for (int i = 0; ppc.pc != (0x80000000 | RETURN); ++i)
    {
      if (i == 10000)
      {
        ADD_FAILURE() << "step doesn't return";
        break;
      }
      system.GetInterpreter().SingleStepInner();
    }
    return memory.Read_U32(PLAYERS);
  };

  EXPECT_EQ(0u, held(0));
  EXPECT_EQ(0x10u, held(0x0100));  // A, jump
  EXPECT_EQ(0x10u, memory.Read_U32(PLAYERS + 4));
  EXPECT_EQ(0x10u, held(0x0100));
  EXPECT_EQ(0u, memory.Read_U32(PLAYERS + 4));
  EXPECT_EQ(0x20u, held(0x0200));   // B, attack
  EXPECT_EQ(0x40u, held(0x0400));   // X, special
  EXPECT_EQ(0x80u, held(0x0800));   // Y, tag
  EXPECT_EQ(0x100u, held(0x1000));  // Start, pause
  EXPECT_EQ(0x800u, held(0x0010));  // Z
  EXPECT_EQ(0u, held(0x000f));      // The D-pad
  EXPECT_EQ(0u, held(0x0060));      // The game ignores the triggers' own buttons
  EXPECT_EQ(0u, held(0, 22, 22));
  EXPECT_EQ(0x200u, held(0, 23, 0));
  EXPECT_EQ(0x400u, held(0, 0, 23));
  EXPECT_EQ(0xff0u, held(0x1f10, 150, 150));
  EXPECT_EQ(0u, memory.Read_U32(PLAYERS + 16));  // Player 2 pressed nothing

  memory.Write_U32(0xffffffff, PORTS);
  EXPECT_EQ(0u, held(0x1f10, 150, 150));  // No controller in the seat
}
}  // namespace
