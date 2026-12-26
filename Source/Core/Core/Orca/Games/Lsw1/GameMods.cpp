// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Orca/Games/Lsw1/GameMods.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <utility>

#include <fmt/format.h>

#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/IniFile.h"
#include "Common/Logging/Log.h"
#include "Common/StringUtil.h"
#include "Common/Swap.h"
#include "Core/Core.h"
#include "Core/Debugger/PPCDebugInterface.h"
#include "Core/GeckoCodeConfig.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Games/Lsw1/Nameplates.h"
#include "Core/Orca/Mod.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Status.h"
#include "Core/Orca/UX/GamePatches.h"
#include "Core/PowerPC/Gekko.h"
#include "Core/PowerPC/MMU.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/System.h"
#include "DiscIO/DiscUtils.h"
#include "DiscIO/VolumeDisc.h"

namespace Orca::Lsw1::GameMods
{
namespace
{
constexpr u32 API = 1;
constexpr u32 HEADER = 64;
constexpr u32 MOD_SIZE = 32;
constexpr u32 CHANGE_SIZE = 32;
// Runtime header and scratch space (Launcher/gc/runtime/runtime.c).
constexpr u32 COUNT = 16;
constexpr u32 TABLE = 20;
constexpr u32 LOG = 512;
constexpr u32 LOG_SIZE = 512;
constexpr u32 STEP = 0x800a137c;
constexpr u32 DRAW = 0x800a1464;
Plan s_plan;

u32 Read(std::string_view data, size_t at)
{
  u32 value;
  std::memcpy(&value, data.data() + at, sizeof(value));
  return Common::swap32(value);
}

void Write(std::string& data, size_t at, u32 value)
{
  value = Common::swap32(value);
  std::memcpy(data.data() + at, &value, sizeof(value));
}

u32 Align(u32 bytes)
{
  return (bytes + 31) & ~31u;
}

u32 Branch(u32 at, u32 to, bool link)
{
  return 0x48000000 | ((to - at) & 0x03fffffc) | u32(link);
}

std::string AddPatch(Plan& plan, std::string_view owner, u32 at, u32 stock, u32 value,
                     bool call = false)
{
  // A small file could reuse the same two arrays for thousands of MOD_WORDS ranges.
  if (plan.patches.size() >= CAPACITY / 4)
    return "changes more than 1 MiB of the game";
  auto [it, added] = plan.patches.try_emplace(at, Patch{stock, value, std::string(owner), call});
  if (!added)
    return fmt::format("clashes with {} at 0x{:08X}", it->second.owner, at);
  return {};
}

// A private, relocated image. Interior offsets are checked against this image alone,
// even when the following mod, its workspace or a trampoline would fit the address.
struct Image
{
  u32 base;
  std::string bytes;
  // Pointers filled in by the loader must not rewrite the validated descriptor
  // or a subsequent change. Keep their writes separate until all checks pass.
  std::map<u32, u32> pointers;

  bool Has(u32 p, u32 size = 4) const
  {
    return !(p & 3) && p >= base && size <= bytes.size() && p - base <= bytes.size() - size;
  }
  u32 Get(u32 p) const { return Read(bytes, p - base); }

  bool Relocate(std::string_view records)
  {
    u32 end = 0;
    for (size_t i = 0; i < records.size(); i += 8)
    {
      const u32 tag = Read(records, i);
      const u32 offset = tag & 0xffffff;
      const u32 type = tag >> 24;
      const u32 target = Read(records, i + 4);
      const u32 width = type == 1 ? 4 : 2;
      if (type < 1 || type > 4 || offset < end || offset % width || offset + width > bytes.size() ||
          target >= bytes.size())
        return false;
      end = offset + width;
      const u32 address = base + target;
      if (type == 1)
      {
        Write(bytes, offset, address);
      }
      else
      {
        const u16 half = Common::swap16(
            static_cast<u16>(type == 2 ? address : (address + (type == 4 ? 0x8000 : 0)) >> 16));
        std::memcpy(bytes.data() + offset, &half, 2);
      }
    }
    return true;
  }

  std::string Change(Plan& plan, std::string_view id, u32 p)
  {
    const u32 kind = Get(p);
    const u32 at = Get(p + 4);
    const u32 target = Get(p + 8);
    const u32 stock = Get(p + 12);
    const u32 words = Get(p + 16);
    const u32 size = Get(p + 20);
    const u32 hook = Get(p + 24);
    const u32 original = Get(p + 28);
    // Only stock DOL sections are patchable. The precise sections and values
    // are checked against the disc before boot.
    if ((at & 3) || at < 0x80003100 || at >= BASE || size > BASE - at || size % 4)
      return "invalid change address or size";
    switch (kind)
    {
    case 1:  // MOD_WORDS
      if (!size || !Has(stock, size) || !Has(words, size) || target || hook || original)
        return "invalid MOD_WORDS";
      for (u32 i = 0; i < size; i += 4)
      {
        if (auto error = AddPatch(plan, id, at + i, Get(stock + i), Get(words + i)); !error.empty())
          return error;
      }
      return {};
    case 2:  // MOD_CALL
      if (size || !Has(hook) || target < 0x80003100 || target >= BASE || (target & 3) || stock ||
          words || original)
        return "invalid MOD_CALL";
      return AddPatch(plan, id, at, Branch(at, target, true), Branch(at, hook, true), true);
    case 3:  // MOD_WRAP
    {
      if (size != 4 || !Has(stock) || !Has(hook) || (original && !Has(original)) || target || words)
        return "invalid MOD_WRAP";
      const u32 first = Get(stock);
      const u32 op = first >> 26;
      const u32 xo = (first >> 1) & 1023;
      if (op == 16 || op == 18 || (op == 19 && (xo == 16 || xo == 528)))
        return "MOD_WRAP cannot move a branch";
      if (original)
      {
        if (plan.image.size() > CAPACITY - 8)
          return "no room for a trampoline";
        const u32 entry = static_cast<u32>(plan.image.size());
        plan.image.resize(entry + 8);
        Write(plan.image, entry, first);
        Write(plan.image, entry + 4, Branch(BASE + entry + 4, at + 4, false));
        if (!pointers.emplace(original, BASE + entry).second)
          return "repeated MOD_ORIGINAL pointer";
      }
      return AddPatch(plan, id, at, first, Branch(at, hook, false));
    }
    case 4:  // MOD_POINTER: data may be byte-aligned.
      if (size != 4 || hook - base >= bytes.size() || stock || words || original)
        return "invalid MOD_POINTER";
      return AddPatch(plan, id, at, target, hook);
    default:
      return "unknown change kind";
    }
  }
};
}  // namespace

std::string Append(Plan& plan, std::string_view id, std::string_view file)
{
  if (file.size() < HEADER || file.substr(0, 4) != "PGCM" || Read(file, 4) != 1 ||
      file.substr(12, 8) != std::string_view("GL5E4F\0\0", 8) ||
      file.substr(40, 24).find_first_not_of('\0') != std::string_view::npos)
    return "not a GL5E4F mod.gcm in format 1";
  if (Read(file, 8) != API)
    return fmt::format("needs mod interface {} (this build has {})", Read(file, 8), API);
  const u32 size = Read(file, 20);
  const u32 relocations = Read(file, 24);
  const u32 mod = Read(file, 28);
  const u32 api = Read(file, 32);
  if (size < MOD_SIZE || size % 32 || size > CAPACITY || mod % 4 || mod > size - MOD_SIZE ||
      (api != 0xffffffff && (api % 4 || api > size - 4)) || Read(file, 36) != file.size() ||
      file.size() != HEADER + size + 8ull * relocations)
    return "invalid image size, table or offset";
  if (plan.image.size() < LOG + LOG_SIZE || plan.image.size() > CAPACITY - size)
    return "not enough room in the 1 MiB mod area";
  const u32 count = Read(plan.image, COUNT);
  if (count >= MAX_MODS)
    return "too many mods";
  const u32 start = static_cast<u32>(plan.image.size());
  Image image{BASE + start, std::string(file.substr(HEADER, size)), {}};
  if (!image.Relocate(file.substr(HEADER + size)))
    return "invalid, overlapping or unordered relocations";
  const u32 descriptor = image.base + mod;
  if (image.Get(descriptor) != API)
    return "wrong Mod interface";
  const u32 changes = image.Get(descriptor + 4);
  const u32 n = image.Get(descriptor + 8);
  const u32 memory = image.Get(descriptor + 12);
  const u32 bytes = image.Get(descriptor + 16);
  if (n > size / CHANGE_SIZE || (n ? !image.Has(changes, n * CHANGE_SIZE) : changes != 0))
    return "invalid ModChange table";
  if (bytes > 65536 || (bytes ? !image.Has(memory) : memory != 0))
    return "invalid MOD_MEMORY";
  if (start + size + Align(bytes) > CAPACITY)
    return "not enough room for mod memory";
  for (u32 i = 20; i < MOD_SIZE; i += 4)
  {
    const u32 fn = image.Get(descriptor + i);
    if (fn && !image.Has(fn))
      return "invalid start, step or draw function";
  }
  if (api != 0xffffffff)
    image.pointers.emplace(image.base + api, Read(plan.image, 4));
  if (memory && !image.pointers.emplace(memory, image.base + size).second)
    return "MOD_MEMORY overlaps mod_api";
  plan.image.resize(start + size + Align(bytes));
  for (u32 i = 0; i < n; ++i)
  {
    if (auto error = image.Change(plan, id, changes + i * CHANGE_SIZE); !error.empty())
      return error;
  }
  for (const auto& [at, value] : image.pointers)
  {
    if (at - descriptor < MOD_SIZE || at - changes < n * CHANGE_SIZE)
      return "loader pointer overlaps mod metadata";
    Write(image.bytes, at - image.base, value);
  }
  plan.image.resize(Align(static_cast<u32>(plan.image.size())));
  std::memcpy(plan.image.data() + start, image.bytes.data(), size);
  Write(plan.image, TABLE + 4 * count, descriptor);
  Write(plan.image, COUNT, count + 1);
  return {};
}

namespace
{
bool Load(const std::string& path, size_t limit, std::string& out)
{
  File::IOFile file(path, "rb");
  const auto size = file.GetSizeOnDisk();
  if (!size || !*size || *size > limit)
    return false;
  out.resize(*size);
  return file.ReadBytes(out.data(), out.size());
}

// Cover absolute Gecko writes and C2 hooks, including bundled Nocuts.
// Skip machine code and string payloads. Arbitrary C0 code and computed addresses
// can only be checked by the author.
std::string CheckGecko(const Plan& plan)
{
  const std::string file = LinkCodesFile();
  if (file.empty())
    return {};
  Common::IniFile ini;
  if (!ini.Load(file))
    return "Cannot read the Gecko codes.";
  for (const auto& code : Gecko::LoadCodes(Common::IniFile(), ini))
  {
    if (!code.enabled)
      continue;
    for (size_t i = 0; i < code.codes.size(); ++i)
    {
      const auto& op = code.codes[i];
      const u32 type = op.address >> 24 & 0xfe;
      const u32 at = 0x80000000 | (op.address & 0x01ffffff);
      // How many bytes this line writes to the game.
      u64 size = 0;
      if (type == 0x00)
        size = (op.data >> 16) + 1;
      else if (type == 0x02)
        size = 2 * (u64(op.data >> 16) + 1);
      else if (type == 0x04 || type == 0xc2 || type == 0xc6)
        size = 4;
      else if (type == 0x06)
        size = op.data;
      if (size)
      {
        if (auto it = plan.patches.lower_bound(at & ~3u);
            it != plan.patches.end() && it->first < at + size)
          return fmt::format("{} clashes with Gecko code {} at 0x{:08X}.", it->second.owner,
                             code.name, it->first);
      }
      if (type == 0xc0 || type == 0xc2)
        i += op.data;
      else if (type == 0x06)
        i += (u64(op.data) + 7) / 8;
      else if (type == 0x08)
        ++i;
    }
  }
  return {};
}

std::string CheckGame(Plan& plan, const DiscIO::VolumeDisc& disc)
{
  const auto partition = DiscIO::PARTITION_NONE;
  const auto offset = DiscIO::GetBootDOLOffset(disc, partition);
  const auto size = offset ? DiscIO::GetBootDOLSize(disc, partition, *offset) : std::nullopt;
  if (!size || *size < 256 || *size > 0x1800000)
    return "Cannot find the game's executable.";
  std::string dol(*size, '\0');
  if (!disc.Read(*offset, *size, reinterpret_cast<u8*>(dol.data()), partition))
    return "Cannot read the game's executable.";

  // These writers sit outside the patch files. The frame hook belongs to
  // the session and the nametag code uses the rest of the disabled FMV routine.
  for (const auto& [at, patch] : plan.patches)
  {
    if (at == 0x80025c0c ||
        (at >= UX::Lsw1::kFmvEntry && at < UX::Lsw1::kNametagHost + UX::Lsw1::kNametagHostSize))
      return fmt::format("{} clashes with Podrace at 0x{:08X}.", patch.owner, at);
  }
  for (const auto& suffix : {".patches", ".fastloads.patches", ".quickloads.patches"})
  {
    const std::string path = File::GetSysDirectory() + "Orca/GL5E4F" + suffix;
    std::string text, error;
    if (!File::ReadFileToString(path, text))
      return "Cannot read " + path;
    const auto patches = UX::ParseGamePatches(text, &error);
    if (!patches)
      return path + ": " + error;
    for (const auto& p : *patches)
    {
      if (auto it = plan.patches.find(p.address); it != plan.patches.end())
        return fmt::format("{} clashes with Podrace at 0x{:08X}.", it->second.owner, p.address);
    }
  }

  if (auto error = CheckGecko(plan); !error.empty())
    return error;
  for (auto& [at, patch] : plan.patches)
  {
    // Seven text and eleven data sections. Never allow changes to BSS, low
    // memory, the Gecko handler or mod memory, even with a matching value.
    std::optional<u32> word;
    for (u32 i = 0; i < 18 * 4; i += 4)
    {
      const u32 pos = at - Read(dol, 72 + i);
      const u32 length = Read(dol, 144 + i);
      const u32 start = Read(dol, i);
      if (length >= 4 && pos <= length - 4 && length <= *size && start <= *size - length)
      {
        word = Read(dol, start + pos);
        break;
      }
    }
    // MOD_CALL also accepts a tail jump, preserving LK in both cases.
    if (patch.call && word == (patch.stock & ~1u))
    {
      patch.stock &= ~1u;
      patch.value &= ~1u;
    }
    if (word != patch.stock)
      return fmt::format("{}: the game doesn't match at 0x{:08X}.", patch.owner, at);
  }
  return {};
}
}  // namespace

std::string Prepare(const DiscIO::VolumeDisc* disc)
{
  s_plan = {};
  const std::string path = GetEnv("ORCA_GAME_MODS");
  if (path.empty())
    return {};
  if (!disc || disc->GetGameID() != "GL5E4F")
    return "GameCube mods need the GL5E4F disc.";
  std::string list;
  if (!Load(path, 4 << 20, list) || list.back() != '\n' ||
      list.find_first_of(std::string_view("\r\0", 2)) != std::string::npos)
    return "Cannot read the GameCube mod list.";
  Plan plan;
  if (!Load(File::GetSysDirectory() + "Orca/Mods/GL5E4F/runtime.bin", CAPACITY, plan.image) ||
      plan.image.size() < LOG + LOG_SIZE || plan.image.size() % 32 ||
      plan.image.substr(0, 4) != "PGRT" || Read(plan.image, COUNT) != 0)
    return "Missing or damaged GameCube mod runtime. Reinstall Podrace.";
  const auto valid = [&](u32 at, u32 size) {
    return !(at & 3) && at - BASE >= LOG + LOG_SIZE && at - BASE <= plan.image.size() - size;
  };
  const u32 api = Read(plan.image, 4);
  if (!valid(api, 24) || Read(plan.image, api - BASE) != API || !valid(Read(plan.image, 8), 4) ||
      !valid(Read(plan.image, 12), 4))
    return "Incompatible GameCube mod runtime. Reinstall Podrace.";
  for (u32 i = 4; i < 24; i += 4)
  {
    if (!valid(Read(plan.image, api - BASE + i), 4))
      return "Damaged GameCube mod runtime. Reinstall Podrace.";
  }
  plan.key = "|runtime=" + Mod::Sha256Hex(plan.image);
  AddPatch(plan, "Podrace runtime", STEP, 0x4806a88d, Branch(STEP, Read(plan.image, 8), true));
  AddPatch(plan, "Podrace runtime", DRAW, 0x48036bd5, Branch(DRAW, Read(plan.image, 12), true));

  std::string_view previous, remaining(list);
  while (!remaining.empty())
  {
    const auto line = remaining.substr(0, remaining.find('\n'));
    remaining.remove_prefix(line.size() + 1);
    const auto id = line.substr(0, line.find(' '));
    if (id.empty() || id.size() > 128 ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") != std::string_view::npos ||
        line.size() <= id.size() + 66 || line[id.size() + 65] != ' ')
      return "Malformed GameCube mod list.";
    if (id <= previous)
      return fmt::format("{}: repeated or out of order in the mod list.", id);
    previous = id;
    const std::string file(line.substr(id.size() + 66));
    std::string data;
    if (!StringToPath(file).is_absolute() || !Load(file, HEADER + 5 * CAPACITY, data))
      return fmt::format("{}: cannot read mod.gcm.", id);
    const auto hash = line.substr(id.size() + 1, 64);
    if (hash != Mod::Sha256Hex(data))
      return fmt::format("{}: mod.gcm has changed. Install it again.", id);
    if (const auto error = Append(plan, id, data); !error.empty())
      return fmt::format("{}: {}.", id, error);
    plan.key += fmt::format("|mod={}@{}", id, hash);
  }
  if (auto error = CheckGame(plan, *disc); !error.empty())
    return error;
  s_plan = std::move(plan);
  return {};
}

std::string_view Key()
{
  return s_plan.key;
}

bool Install(const Core::CPUThreadGuard& guard)
{
  if (s_plan.image.empty())
    return true;
  auto& system = guard.GetSystem();
  auto& memory = system.GetMemory();
  auto& spr = system.GetPPCState().spr;
  if (memory.GetMappedRamSize() != 0x01800000 + CAPACITY || (spr[SPR_IBAT3U] & 3) ||
      (spr[SPR_DBAT3U] & 3))
  {
    Status::Error("mods", "The GameCube mod area is unavailable.");
    return false;
  }
  for (const auto& [at, patch] : s_plan.patches)
  {
    if (memory.Read_U32(at) != patch.stock)
    {
      Status::Error("mods",
                    fmt::format("{}: the loaded game differs at 0x{:08X}.", patch.owner, at));
      return false;
    }
  }

  // GL5E4F's OS uses BATs 0 and 2 for cached MEM1 and 1 for uncached memory.
  // Give BAT 3 eight 128 KiB blocks of the existing 32 MiB snapshot. Save states
  // already include both BATs and memory. Leave the arena and OS memory size alone.
  spr[SPR_IBAT3L] = spr[SPR_DBAT3L] = 0x01800002;
  spr[SPR_IBAT3U] = spr[SPR_DBAT3U] = BASE | 0x1f;
  system.GetMMU().IBATUpdated();
  system.GetMMU().DBATUpdated();
  std::memcpy(memory.GetRAM() + 0x01800000, s_plan.image.data(), s_plan.image.size());
  for (const auto& [at, patch] : s_plan.patches)
    ApplyMemoryPatch<u32>(guard, patch.value, at);
  NOTICE_LOG_FMT(ROLLBACK, "GameCube mods: installed {} bytes, {} changes", s_plan.image.size(),
                 s_plan.patches.size());
  return true;
}

void OnBoundary(const Core::CPUThreadGuard& guard, bool resimulating)
{
  if (s_plan.image.empty())
    return;
  auto* log = reinterpret_cast<char*>(guard.GetSystem().GetMemory().GetRAM() + 0x01800000 + LOG);
  if (!*log)
    return;
  if (!resimulating)
  {
    std::string_view lines(log, std::find(log, log + LOG_SIZE, '\0') - log);
    while (!lines.empty())
    {
      const auto line = lines.substr(0, lines.find_first_of("\r\n"));
      if (!line.empty())
        NOTICE_LOG_FMT(ROLLBACK, "GameCube mod: {}", line);
      lines.remove_prefix(std::min(lines.size(), line.size() + 1));
    }
  }
  *log = 0;
}
}  // namespace Orca::Lsw1::GameMods
