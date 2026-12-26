// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/ScopeGuard.h"
#include "Core/Rollback/DiscRefs.h"
#include "Core/Rollback/DiscRefsHash.h"
#include "Core/Rollback/Loopback.h"
#include "Core/Rollback/PodraceReplay.h"
#include "Core/Rollback/ReplayCache.h"

namespace
{
namespace fs = std::filesystem;

struct TempDir
{
  fs::path path;
  TempDir()
  {
    path = fs::temp_directory_path() /
           ("podrace-replay-unit-" + std::to_string(Rollback::PodraceReplay::NowUnix()) + "-" +
            std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(path);
  }
  ~TempDir()
  {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

void WriteLauncherHeader(const fs::path& file_path, const std::string& meta_json,
                         const std::string& codes_ini)
{
  File::IOFile file(file_path.string(), "wb");
  ASSERT_TRUE(file.IsOpen());
  const u8 header[8] = {'P', 'O', 'D', 'R', 2, 0, 0, 0};
  ASSERT_TRUE(file.WriteBytes(header, sizeof(header)));

  auto write_chunk = [&](u8 tag, const std::string& body) {
    const u32 len = static_cast<u32>(body.size());
    u8 ch[5] = {tag, static_cast<u8>(len & 0xff), static_cast<u8>((len >> 8) & 0xff),
                static_cast<u8>((len >> 16) & 0xff), static_cast<u8>((len >> 24) & 0xff)};
    ASSERT_TRUE(file.WriteBytes(ch, sizeof(ch)));
    if (!body.empty())
    {
      ASSERT_TRUE(file.WriteBytes(body.data(), body.size()));
    }
  };
  write_chunk(Rollback::PodraceReplay::kTagMeta, meta_json);
  if (!codes_ini.empty())
    write_chunk(Rollback::PodraceReplay::kTagCodes, codes_ini);
}

Orca::Net::Pads MakePads(int frame, bool four_ports = false)
{
  Orca::Net::Pads pads{};
  pads[0] = {static_cast<u8>(frame & 3), 0, static_cast<u8>(128 + (frame % 25)), 128, 128, 128, 0,
             0};
  pads[1] = {0, static_cast<u8>((frame / 10) & 7), 128, static_cast<u8>(128 - (frame % 15)), 128,
             128, 0, 0};
  if (four_ports)
  {
    pads[2] = {1, 2, 3, 4, 5, 6, 7, 8};
    pads[3] = {8, 7, 6, 5, 4, 3, 2, 1};
  }
  else
  {
    pads[2] = Orca::Net::UNPLUGGED_PAD;
    pads[3] = Orca::Net::UNPLUGGED_PAD;
  }
  return pads;
}
struct Chunk
{
  u8 tag;
  std::string body;
};

std::vector<Chunk> ReadChunks(const std::string& path, u16* version = nullptr)
{
  std::string raw;
  EXPECT_TRUE(File::ReadFileToString(path, raw));
  std::vector<Chunk> chunks;
  if (raw.size() < 8)
    return chunks;
  if (version)
    *version = static_cast<u16>(static_cast<u8>(raw[4]) | (static_cast<u8>(raw[5]) << 8));
  size_t pos = 8;
  while (pos + 5 <= raw.size())
  {
    u32 len = 0;
    std::memcpy(&len, raw.data() + pos + 1, 4);
    if (len > raw.size() - pos - 5)
      break;
    chunks.push_back({static_cast<u8>(raw[pos]), raw.substr(pos + 5, len)});
    pos += 5 + len;
  }
  return chunks;
}

// The last PROGRESS chunk: (starts at a New Game, furthest level).
std::optional<std::pair<bool, s32>> LastProgress(const std::string& path)
{
  std::optional<std::pair<bool, s32>> progress;
  for (const Chunk& chunk : ReadChunks(path))
  {
    if (chunk.tag != Rollback::PodraceReplay::kTagProgress || chunk.body.size() < 5)
      continue;
    s32 furthest = 0;
    std::memcpy(&furthest, chunk.body.data() + 1, 4);
    progress = std::pair{(chunk.body[0] & 1) != 0, furthest};
  }
  return progress;
}

std::vector<u8> RandomBytes(size_t size, u32 seed)
{
  std::vector<u8> bytes(size);
  std::mt19937 rng(seed);
  size_t i = 0;
  for (; i + 4 <= size; i += 4)
  {
    const u32 v = static_cast<u32>(rng());
    std::memcpy(bytes.data() + i, &v, sizeof(v));
  }
  for (; i < size; ++i)
    bytes[i] = static_cast<u8>(rng());
  return bytes;
}

Rollback::MachineImage RandomImage(size_t state, size_t mem1, size_t mem2, size_t l1, u32 seed)
{
  return {RandomBytes(state, seed), RandomBytes(mem1, seed + 1), RandomBytes(mem2, seed + 2),
          RandomBytes(l1, seed + 3)};
}

void ExpectSameImage(const Rollback::MachineImage& actual, const Rollback::MachineImage& expected)
{
  // Not EXPECT_EQ: it would print megabytes on failure.
  EXPECT_TRUE(actual.state == expected.state);
  EXPECT_TRUE(actual.mem1 == expected.mem1);
  EXPECT_TRUE(actual.mem2 == expected.mem2);
  EXPECT_TRUE(actual.l1_cache == expected.l1_cache);
}

// Stores `images` as frames 100, 101, ... (the first is the anchor) and expects each one back,
// newest first, into both a fresh image and one that held another frame.
void ExpectStepFramesRoundTrip(const std::vector<Rollback::MachineImage>& images)
{
  Rollback::LinkReplay::ReplayCache cache;
  for (size_t i = 0; i < images.size(); ++i)
    cache.StoreStepFrame(100 + static_cast<int>(i), images[i]);
  Rollback::MachineImage reused;
  for (size_t i = images.size(); i-- > 0;)
  {
    SCOPED_TRACE(i);
    Rollback::MachineImage fresh;
    ASSERT_TRUE(cache.LoadStepFrame(100 + static_cast<int>(i), &fresh));
    ExpectSameImage(fresh, images[i]);
    ASSERT_TRUE(cache.LoadStepFrame(100 + static_cast<int>(i), &reused));
    ExpectSameImage(reused, images[i]);
  }
}
}  // namespace

TEST(PodraceReplayTest, RoundTripCompressesAndPreservesFramesAndChecksums)
{
  TempDir tmp;
  const fs::path path = tmp.path / "2026-12-07_010000.podrace";
  WriteLauncherHeader(path, R"({"started":1796481845,"solo":true})", "[Gecko]\n$Test\n");

  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(path.string()));
  constexpr int kFrames = 250;
  for (int f = 0; f < kFrames; ++f)
  {
    const u64 cs = (f % 60 == 0) ? (0x1000000000000000ull + static_cast<u64>(f)) : 0;
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), cs));
  }
  ASSERT_TRUE(writer.Close());
  ASSERT_TRUE(fs::exists(path));
  // 250 frames of binary compressed inputs should be well under raw (250 * 16 = 4000 bytes).
  EXPECT_LT(fs::file_size(path), 2048u);

  const auto loaded = Rollback::PodraceReplay::Load(path.string());
  EXPECT_FALSE(loaded.initial_state.has_value());
  ASSERT_EQ(loaded.frames.size(), static_cast<size_t>(kFrames));
  for (int f = 0; f < kFrames; ++f)
  {
    EXPECT_EQ(loaded.frames[f].pads, MakePads(f)) << "frame " << f;
    const u64 expected_cs = (f % 60 == 0) ? (0x1000000000000000ull + static_cast<u64>(f)) : 0;
    EXPECT_EQ(loaded.frames[f].checksum, expected_cs) << "frame " << f;
  }
}

TEST(PodraceReplayTest, FourPortFramesRoundTripLosslessly)
{
  TempDir tmp;
  const fs::path path = tmp.path / "four-port.podrace";

  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(path.string()));
  for (int f = 0; f < 90; ++f)
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f, true), 0));
  ASSERT_TRUE(writer.Close());

  const auto loaded = Rollback::PodraceReplay::Load(path.string());
  ASSERT_EQ(loaded.frames.size(), 90u);
  for (int f = 0; f < 90; ++f)
    EXPECT_EQ(loaded.frames[f].pads, MakePads(f, true));
}

TEST(PodraceReplayTest, SplitCreatesIndependentFileWithStateAndUpdatedTimestamp)
{
  TempDir tmp;
  const fs::path first = tmp.path / "2026-12-07_010000.podrace";
  WriteLauncherHeader(first, R"({"version":"0.5.0","started":1796481845,"solo":true})",
                      "[Gecko]\n$Nocuts\n");

  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(first.string()));
  for (int f = 0; f < 100; ++f)
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), f == 60 ? 0xabcdu : 0));

  Rollback::MachineImage img;
  img.state = {1, 2, 3, 4, 5, 6, 7, 8};
  img.mem1.assign(4096, 0x5a);
  img.mem2 = {};
  img.l1_cache = {0xde, 0xad, 0xbe, 0xef};

  const std::string second = writer.Split(1796482000, img);
  ASSERT_FALSE(second.empty());
  EXPECT_NE(second, first.string());
  for (int f = 0; f < 80; ++f)
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f + 1000), f == 20 ? 0x1234u : 0));
  ASSERT_TRUE(writer.Close());

  const auto loaded1 = Rollback::PodraceReplay::Load(first.string());
  EXPECT_FALSE(loaded1.initial_state.has_value());
  ASSERT_EQ(loaded1.frames.size(), 100u);
  EXPECT_EQ(loaded1.frames[60].checksum, 0xabcdu);

  const auto loaded2 = Rollback::PodraceReplay::Load(second);
  ASSERT_TRUE(loaded2.initial_state.has_value());
  EXPECT_EQ(loaded2.initial_state->state, img.state);
  EXPECT_EQ(loaded2.initial_state->mem1, img.mem1);
  EXPECT_EQ(loaded2.initial_state->mem2, img.mem2);
  EXPECT_EQ(loaded2.initial_state->l1_cache, img.l1_cache);
  ASSERT_EQ(loaded2.frames.size(), 80u);
  EXPECT_EQ(loaded2.frames[0].pads, MakePads(1000));
  EXPECT_EQ(loaded2.frames[20].checksum, 0x1234u);

  // Verify the updated `"started"` timestamp and preserved codes made it into the split file.
  std::string raw_second;
  ASSERT_TRUE(File::ReadFileToString(second, raw_second));
  EXPECT_NE(raw_second.find(R"("started":1796482000)"), std::string::npos);
  EXPECT_NE(raw_second.find("[Gecko]\n$Nocuts\n"), std::string::npos);
}

TEST(PodraceReplayTest, CrashTruncatedTailStillLoadsCompleteChunks)
{
  TempDir tmp;
  const fs::path path = tmp.path / "crashed.podrace";

  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(path.string()));
  for (int f = 0; f < 180; ++f)
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), 0));
  ASSERT_TRUE(writer.Close());

  // Remove the footer and append a half-written FRAMES chunk header.
  const u64 size = fs::file_size(path);
  fs::resize_file(path, size - 13);
  {
    File::IOFile append(path.string(), "ab");
    const u8 garbage[7] = {Rollback::PodraceReplay::kTagFrames, 0xff, 0x00, 0x00, 0x00, 0x01, 0x02};
    ASSERT_TRUE(append.WriteBytes(garbage, sizeof(garbage)));
  }

  const auto loaded = Rollback::PodraceReplay::Load(path.string());
  ASSERT_EQ(loaded.frames.size(), 180u);
  EXPECT_EQ(loaded.frames[179].pads, MakePads(179));
}

TEST(PodraceReplayTest, ShortRecordingIsDeletedOnCleanClose)
{
  TempDir tmp;
  const fs::path path = tmp.path / "short.podrace";

  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(path.string()));
  for (int f = 0; f < 30; ++f)
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), 0));
  ASSERT_TRUE(writer.Close());
  EXPECT_FALSE(fs::exists(path));
}

TEST(PodraceReplayTest, NonPodraceExtensionWritesTextPadsForBenchmarkTools)
{
  TempDir tmp;
  const fs::path path = tmp.path / "seat0.pads";
  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(path.string()));
  for (int f = 0; f < 5; ++f)
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), f == 2 ? 0x123456789abcdef0ull : 0));
  ASSERT_TRUE(writer.Close());

  std::string text;
  ASSERT_TRUE(File::ReadFileToString(path.string(), text));
  EXPECT_NE(text.find("2 "), std::string::npos);
  EXPECT_NE(text.find("123456789abcdef0"), std::string::npos);

  const auto loaded = Rollback::PodraceReplay::Load(path.string());
  ASSERT_EQ(loaded.frames.size(), 5u);
  EXPECT_EQ(loaded.frames[2].checksum, 0x123456789abcdef0ull);
}

TEST(PodraceReplayTest, FallsBackToLegacyTextPadsFormat)
{
  TempDir tmp;
  const fs::path path = tmp.path / "run.pads";
  {
    File::IOFile file(path.string(), "wb");
    for (int f = 0; f < 5; ++f)
    {
      ASSERT_TRUE(file.WriteString(
          Rollback::Loopback::FormatRecordedFrame(f, MakePads(f), f == 3 ? 0xfeedfaceu : 0)));
    }
  }
  const auto loaded = Rollback::PodraceReplay::Load(path.string());
  EXPECT_FALSE(loaded.initial_state.has_value());
  ASSERT_EQ(loaded.frames.size(), 5u);
  EXPECT_EQ(loaded.frames[3].checksum, 0xfeedfaceu);
  EXPECT_EQ(loaded.frames[4].pads, MakePads(4));
}

TEST(PodraceReplayTest, ProgressRecordsNewGameAndFurthestLevel)
{
  TempDir tmp;
  const fs::path first = tmp.path / "2026-12-08_000000.podrace";
  WriteLauncherHeader(first, R"({"started":1796688000,"solo":true})", "");

  using Rollback::PodraceReplay::Lsw1Progress;
  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(first.string()));
  int frame = 0;
  auto play = [&](s32 level, s32 pending, int frames) {
    for (int i = 0; i < frames; ++i, ++frame)
    {
      writer.NoteProgress(Lsw1Progress{level, pending});
      ASSERT_TRUE(writer.WriteFrame(frame, MakePads(frame), 0));
    }
  };
  // The level the file starts on doesn't count until it changes (a stale level at boot).
  play(40, -1, 30);
  EXPECT_FALSE(LastProgress(first.string()).has_value());
  writer.NoteNewGame();
  play(130, -1, 30);  // The title screen and the Diner aren't levels.
  play(130, 0, 30);   // Loading into level 0.
  play(0, -1, 60);
  play(3, -1, 60);
  play(2, -1, 60);  // Going back doesn't lower the furthest level.
  ASSERT_TRUE(writer.Close());

  const auto progress = LastProgress(first.string());
  ASSERT_TRUE(progress.has_value());
  EXPECT_TRUE(progress->first);
  EXPECT_EQ(progress->second, 3);
  // PROGRESS chunks don't disturb the frames.
  const auto loaded = Rollback::PodraceReplay::Load(first.string());
  ASSERT_EQ(loaded.frames.size(), static_cast<size_t>(frame));
  EXPECT_EQ(loaded.frames[200].pads, MakePads(200));
}

TEST(PodraceReplayTest, SplitStartsANewGameWithFreshProgress)
{
  TempDir tmp;
  const fs::path first = tmp.path / "2026-12-08_000000.podrace";
  WriteLauncherHeader(first, R"({"started":1796688000,"solo":true})", "");
  Rollback::DiscRefs::SetBootDisc("");

  using Rollback::PodraceReplay::Lsw1Progress;
  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(first.string()));
  for (int f = 0; f < 70; ++f)
  {
    writer.NoteProgress(Lsw1Progress{f < 10 ? 1 : 8, -1});
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), 0));
  }
  Rollback::MachineImage img;
  img.state = {1, 2, 3};
  img.mem1.assign(1024, 7);
  const std::string second = writer.Split(1796688100, img);
  ASSERT_FALSE(second.empty());
  for (int f = 0; f < 70; ++f)
  {
    writer.NoteProgress(Lsw1Progress{f < 10 ? 130 : 0, -1});
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), 0));
  }
  ASSERT_TRUE(writer.Close());

  EXPECT_EQ(LastProgress(first.string()), (std::pair<bool, s32>{false, 8}));
  EXPECT_EQ(LastProgress(second), (std::pair<bool, s32>{true, 0}));
  // Without a boot disc, the state is stored whole in a v2 file.
  u16 version = 0;
  ReadChunks(second, &version);
  EXPECT_EQ(version, 2);
  EXPECT_EQ(Rollback::PodraceReplay::Load(second).initial_state->state, img.state);
}

TEST(PodraceReplayTest, DiscHashAdvancesByFourScalarRolls)
{
  using namespace Rollback::DiscRefs::Hash;
  std::mt19937 rng(101);
  std::vector<u8> data(8195);
  for (u8& b : data)
    b = static_cast<u8>(rng());

  u64 h = HashWindow(data.data());
  for (size_t i = 0; i + kWindow + 4 <= data.size(); i += 4)
  {
    const u8* window = data.data() + i;
    u64 scalar = h;
    for (size_t j = 0; j < 4; ++j)
      scalar = Roll(scalar, window[j], window[j + kWindow]);
    h = Roll4(h, window, window + kWindow);
    ASSERT_EQ(h, scalar) << i;
    ASSERT_EQ(h, HashWindow(window + 4)) << i;
  }
}

TEST(PodraceReplayTest, DiscIndexMatchesScalarCacheAndRestoresBoundaryCopies)
{
  using namespace Rollback::DiscRefs;
  using namespace Rollback::DiscRefs::Hash;
  TempDir tmp;
  const std::string old_user = File::GetUserPath(D_USER_IDX);
  Common::ScopeGuard restore_user([&] { File::SetUserPath(D_USER_IDX, old_user); });
  File::SetUserPath(D_USER_IDX, (tmp.path / "User").string() + DIR_SEP);
  const std::string iso = (tmp.path / "test.iso").string();
  constexpr size_t chunk = 16u << 20;
  constexpr size_t crossing = chunk - 16;
  constexpr size_t large = chunk + (256u << 10) + 3;
  std::mt19937 rng(1234);
  for (size_t size : std::array<size_t, 6>{31, 32, 63, 4096, chunk + 3, large})
  {
    SCOPED_TRACE(size);
    std::vector<u8> disc(size);
    if (size >= chunk)
    {
      for (u8& b : disc)
        b = static_cast<u8>(rng());
    }
    std::memcpy(disc.data(), "GTSE01\0\0", 8);
    if (size >= kWindow)
      std::memcpy(disc.data() + 28, "\xc2\x33\x9f\x3d", 4);
    if (size == 32 || size == 63)
    {
      // Make the header itself a selected window, even on the smallest valid disc.
      disc[8] = 127;
      disc[9] = 1;
    }
    if (size == large)
    {
      // Force a selected window across both the scan and read-cache boundaries.
      // Later copies must lose to the four earliest, even after sorting.
      for (size_t i = 0; i < kWindow; ++i)
        disc[crossing + i] = static_cast<u8>(i);
      disc[crossing] = 32;
      disc[crossing + 1] = 0;
      for (size_t i = 1; i < 8; ++i)
        std::memcpy(disc.data() + crossing + 4096 * i, disc.data() + crossing, kWindow);
    }
    {
      File::IOFile file(iso, "wb");
      ASSERT_TRUE(file.WriteBytes(disc.data(), disc.size()));
    }
    const auto index = Index::Open(iso);
    if (size < kWindow)
    {
      EXPECT_FALSE(index);
      continue;
    }
    ASSERT_TRUE(index);

    // Original byte-at-a-time scan, independent of chunk and worker boundaries.
    std::map<u64, std::vector<u32>> expected;
    u64 h = HashWindow(disc.data());
    for (size_t i = 0;; ++i)
    {
      if (i % 4 == 0 && (Mix(h) >> 56) == 0 &&
          !std::all_of(disc.begin() + i, disc.begin() + i + kWindow,
                       [&](u8 b) { return b == disc[i]; }))
      {
        auto& offsets = expected[Mix(h)];
        if (offsets.size() < 4)
          offsets.push_back(static_cast<u32>(i / 4));
      }
      if (i + kWindow == size)
        break;
      h = Roll(h, disc[i], disc[i + kWindow]);
    }
    if (size == 4096)
    {
      EXPECT_TRUE(expected.empty());
    }
    if (size == 32 || size == 63)
    {
      EXPECT_EQ(expected.size(), 1u);
    }

    const fs::path cache = fs::path(File::GetUserPath(D_CACHE_IDX)) / "PodraceDiscIndex" /
                           ("GTSE01_rev_0__" + std::to_string(size) + "_bytes.idx");
    File::IOFile file(cache.string(), "rb");
    char magic[4];
    u32 version;
    u64 disc_size, count;
    ASSERT_TRUE(file.ReadBytes(magic, 4));
    ASSERT_EQ(std::string(magic, 4), "PDIX");
    ASSERT_TRUE(file.ReadArray(&version, 1));
    ASSERT_EQ(version, 1u);
    ASSERT_TRUE(file.ReadArray(&disc_size, 1));
    ASSERT_EQ(disc_size, size);
    ASSERT_TRUE(file.ReadArray(&count, 1));
    struct Record
    {
      u64 key;
      u32 offset_div4;
    };
    u64 seen = 0;
    for (const auto& [key, offsets] : expected)
    {
      for (u32 offset : offsets)
      {
        Record record;
        ASSERT_TRUE(file.ReadArray(&record, 1));
        ASSERT_EQ(record.key, key);
        ASSERT_EQ(record.offset_div4, offset);
        ++seen;
      }
    }
    EXPECT_EQ(count, seen);
    EXPECT_EQ(file.GetSize(), 24 + seen * sizeof(Record));

    if (size == large)
    {
      ASSERT_EQ(expected.at(0xae1ee35089e288ull).size(), 4u);
      for (size_t length : std::array<size_t, 2>{kWindow, size - crossing})
      {
        const auto refs = index->Find(disc.data() + crossing, length, 3, kWindow);
        ASSERT_EQ(refs.size(), 1u);
        EXPECT_EQ(refs[0].disc_offset, crossing);
        EXPECT_EQ(refs[0].image_offset, 3u);
        EXPECT_EQ(refs[0].length, length);
        std::vector<u8> image(length + 3);
        ASSERT_TRUE(Restore(iso, refs, image.data(), image.size()));
        EXPECT_EQ(std::memcmp(image.data() + 3, disc.data() + crossing, length), 0);
      }
    }
  }
}

TEST(PodraceReplayTest, SplitStoresDiscCopiesAsReferences)
{
  TempDir tmp;
  File::SetUserPath(D_USER_IDX, (tmp.path / "User").string() + DIR_SEP);

  // A fake GameCube disc: a header the disc reader accepts, then random (incompressible) data.
  std::vector<u8> disc(4u << 20);
  std::mt19937 rng(1234);
  for (u8& b : disc)
    b = static_cast<u8>(rng());
  std::memset(disc.data(), 0, 0x440);
  std::memcpy(disc.data(), "GTSE01", 6);
  const u8 magic[4] = {0xC2, 0x33, 0x9F, 0x3D};
  std::memcpy(disc.data() + 0x1C, magic, 4);
  std::memcpy(disc.data() + 0x20, "Test disc", 9);
  const fs::path iso = tmp.path / "test.iso";
  {
    File::IOFile file(iso.string(), "wb");
    ASSERT_TRUE(file.WriteBytes(disc.data(), disc.size()));
  }
  Rollback::DiscRefs::SetBootDisc(iso.string());

  // RAM holding disc data at odd offsets (as ARAM does), between bytes that aren't from the disc.
  Rollback::MachineImage img;
  img.state.assign(1u << 20, 0);
  std::memcpy(img.state.data() + 6, disc.data() + 0x100000, 300000);
  std::memcpy(img.state.data() + 500001, disc.data() + 0x2345678 % disc.size(), 200000);
  for (size_t i = 400000; i < 401000; ++i)
    img.state[i] = static_cast<u8>(rng());
  img.mem1.assign(2u << 20, 0);
  std::memcpy(img.mem1.data() + 4096, disc.data() + 0x300004, 1000000);
  img.mem1[4096 + 5000] ^= 0xFF;  // A patched byte splits a copy in two.
  img.l1_cache.assign(256, 0x11);

  const fs::path first = tmp.path / "2026-12-08_000000.podrace";
  WriteLauncherHeader(first, R"({"started":1796688000,"solo":true})", "");
  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(first.string()));
  for (int f = 0; f < 70; ++f)
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), 0));
  const std::string second = writer.Split(1796688100, img);
  ASSERT_FALSE(second.empty());
  for (int f = 0; f < 70; ++f)
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), 0));
  ASSERT_TRUE(writer.Close());

  u16 version = 0;
  const auto chunks = ReadChunks(second, &version);
  EXPECT_EQ(version, Rollback::PodraceReplay::kDiscStateVersion);
  size_t state_bytes = 0;
  for (const Chunk& chunk : chunks)
  {
    EXPECT_NE(chunk.tag, Rollback::PodraceReplay::kTagState);
    if (chunk.tag == Rollback::PodraceReplay::kTagDiscState)
      state_bytes = chunk.body.size();
  }
  // 1.5 MB of random disc bytes become references; only ~1 KB of random RAM remains.
  EXPECT_GT(state_bytes, 0u);
  EXPECT_LT(state_bytes, 20000u);

  const auto loaded = Rollback::PodraceReplay::Load(second);
  ASSERT_TRUE(loaded.initial_state.has_value()) << loaded.error;
  EXPECT_EQ(loaded.initial_state->state, img.state);
  EXPECT_EQ(loaded.initial_state->mem1, img.mem1);
  EXPECT_EQ(loaded.initial_state->l1_cache, img.l1_cache);
  EXPECT_EQ(loaded.frames.size(), 70u);

  // The cached index is reused, and a different disc can't restore the state.
  EXPECT_TRUE(fs::exists(tmp.path / "User" / "Cache" / "PodraceDiscIndex"));
  const fs::path other = tmp.path / "other.iso";
  disc[0x100000 + 10] ^= 1;
  {
    File::IOFile file(other.string(), "wb");
    ASSERT_TRUE(file.WriteBytes(disc.data(), disc.size()));
  }
  Rollback::DiscRefs::SetBootDisc(other.string());
  const auto mismatched = Rollback::PodraceReplay::Load(second);
  EXPECT_FALSE(mismatched.initial_state.has_value());
  EXPECT_NE(mismatched.error.find("needs the disc"), std::string::npos);
  Rollback::DiscRefs::SetBootDisc("");
  const auto missing = Rollback::PodraceReplay::Load(second);
  EXPECT_FALSE(missing.initial_state.has_value());
  EXPECT_NE(missing.error.find("needs the disc"), std::string::npos);
}

TEST(PodraceReplayTest, WritesAndLoadsTimelineMarkers)
{
  TempDir tmp;
  const fs::path path = tmp.path / "markers.podrace";
  WriteLauncherHeader(path, R"({"started":1796688000,"solo":true})", "");

  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(path.string()));
  for (int f = 0; f < 130; ++f)
  {
    Rollback::PodraceReplay::Lsw1Progress prog;
    prog.level = f < 40 ? 123 : 2;
    prog.pending = (f >= 35 && f < 40) ? 2 : -1;
    prog.paused = (f >= 70 && f < 90);
    writer.NoteProgress(prog);
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), 0));
  }
  ASSERT_TRUE(writer.Close());

  const auto loaded = Rollback::PodraceReplay::Load(path.string());
  EXPECT_EQ(loaded.frames.size(), 130u);
  ASSERT_EQ(loaded.markers.size(), 4u);
  EXPECT_EQ(loaded.markers[0].frame, 0u);
  EXPECT_EQ(loaded.markers[0].kind, Rollback::PodraceReplay::kMarkerLevel);
  EXPECT_EQ(loaded.markers[0].value, 123);
  EXPECT_EQ(loaded.markers[1].frame, 35u);
  EXPECT_EQ(loaded.markers[1].kind, Rollback::PodraceReplay::kMarkerLoad);
  EXPECT_EQ(loaded.markers[2].frame, 40u);
  EXPECT_EQ(loaded.markers[2].kind, Rollback::PodraceReplay::kMarkerLevel);
  EXPECT_EQ(loaded.markers[2].value, 2);
  EXPECT_EQ(loaded.markers[3].frame, 70u);
  EXPECT_EQ(loaded.markers[3].kind, Rollback::PodraceReplay::kMarkerPause);
}

TEST(PodraceReplayTest, WritesAndLoadsRoomSplitsAndAnyPercentBounds)
{
  TempDir tmp;
  const fs::path path = tmp.path / "rooms.podrace";
  WriteLauncherHeader(path, R"({"started":1796688000,"solo":true})", "");

  Rollback::PodraceReplay::Writer writer;
  ASSERT_TRUE(writer.Open(path.string()));
  for (int f = 0; f < 300; ++f)
  {
    Rollback::PodraceReplay::Lsw1Progress prog;
    if (f < 20)
    {
      prog.level = 124;
      prog.pending = (f >= 10) ? 123 : -1;
      prog.save_slot = -1;
    }
    else if (f < 40)
    {
      prog.level = 123;
      prog.pending = -1;
    }
    else if (f < 140)
    {
      prog.level = 0;  // Negotiations Room 1 -> Hangar at f=90 -> chapter end at f=130
      prog.pending = (f >= 130) ? 6 : -1;
      if (f >= 90)
        prog.door = "door_to_hangar";
    }
    else
    {
      prog.level = 44;  // Darth Maul -> Boss at f=180 -> outro at f=250
      prog.pending = -1;
      if (f >= 180)
        prog.door = "door_8";
      if (f >= 250)
      {
        prog.scene_playing = 1;
        prog.scene = 0x80500000;
        prog.scene_music = true;
      }
    }
    writer.NoteProgress(prog);
    ASSERT_TRUE(writer.WriteFrame(f, MakePads(f), 0));
  }
  ASSERT_TRUE(writer.Close());

  const auto loaded = Rollback::PodraceReplay::Load(path.string());
  EXPECT_EQ(loaded.frames.size(), 300u);
  ASSERT_GE(loaded.rooms.size(), 5u);

  EXPECT_EQ(loaded.rooms[0].kind, Rollback::PodraceReplay::kRoomNewGame);
  EXPECT_EQ(loaded.rooms[0].start_frame, 10u);

  EXPECT_EQ(loaded.rooms[1].kind, Rollback::PodraceReplay::kRoomSplit);
  EXPECT_EQ(loaded.rooms[1].start_frame, 40u);
  EXPECT_EQ(loaded.rooms[1].end_frame, 90u);
  EXPECT_EQ(loaded.rooms[1].name, "Negotiations · Room 1");

  EXPECT_EQ(loaded.rooms[2].kind, Rollback::PodraceReplay::kRoomChapterEnd);
  EXPECT_EQ(loaded.rooms[2].start_frame, 90u);
  EXPECT_EQ(loaded.rooms[2].end_frame, 130u);
  EXPECT_EQ(loaded.rooms[2].name, "Negotiations · Hangar");

  const auto& last = loaded.rooms.back();
  EXPECT_EQ(last.kind, Rollback::PodraceReplay::kRoomRunEnd);
  EXPECT_EQ(last.start_frame, 250u);
  EXPECT_TRUE((last.flags & Rollback::PodraceReplay::kRoomFlagMaulEnd) != 0);
}

TEST(PodraceReplayTest, ReplayCacheKeyframesDeltasDiskReloadAndStepRing)
{
  TempDir tmp;
  const fs::path replay = tmp.path / "run.podrace";
  {
    File::IOFile f(replay.string(), "wb");
    std::string body(2048, 'R');
    ASSERT_TRUE(f.WriteBytes(body.data(), body.size()));
  }
  const std::string cache_dir = (tmp.path / "cache").string();

  auto make_image = [](u8 seed, size_t state_extra = 0) {
    Rollback::MachineImage img;
    img.state.assign(4096 + state_extra, seed);
    img.mem1.assign(65536, 0x42);
    for (size_t i = 0; i < 256; ++i)
      img.mem1[i * 17] = static_cast<u8>(seed + i);
    img.l1_cache.assign(1024, static_cast<u8>(seed ^ 0x5A));
    return img;
  };

  const auto img0 = make_image(1, 0);
  const auto img600 = make_image(2, 64);
  const auto img1200 = make_image(3, 128);
  const auto img3600 = make_image(4, 0);

  {
    // Tiny RAM budget forces eviction to disk while keeping all entries indexed.
    Rollback::LinkReplay::ReplayCache cache;
    cache.Init(replay.string(), cache_dir, 0x1111222233334444ULL, 4096, 16ull << 20);
    cache.StoreAsync(0, img0, true);
    cache.StoreAsync(600, img600, false);
    cache.StoreAsync(1200, img1200, false);
    cache.StoreAsync(3600, img3600, true);
    cache.StoreMarker({600, Rollback::PodraceReplay::kMarkerLevel, 0, 2});

    // Load waits for queued compression and restores exact bytes even after RAM eviction.
    Rollback::MachineImage out;
    ASSERT_TRUE(cache.Load(1200, &out));
    EXPECT_EQ(out.state, img1200.state);
    EXPECT_EQ(out.mem1, img1200.mem1);
    EXPECT_EQ(out.l1_cache, img1200.l1_cache);

    // Bidirectional nearest-checkpoint lookup.
    EXPECT_EQ(cache.NearestCheckpoint(599), std::optional<int>(0));
    EXPECT_EQ(cache.NearestCheckpoint(600), std::optional<int>(600));
    EXPECT_EQ(cache.NearestCheckpoint(2500), std::optional<int>(1200));
    EXPECT_EQ(cache.NearestCheckpoint(4000), std::optional<int>(3600));

    // Step-back ring stores and restores exact single frames.
    const auto img1201 = make_image(9, 128);
    cache.StoreStepFrame(1200, img1200);
    cache.StoreStepFrame(1201, img1201);
    ASSERT_TRUE(cache.LoadStepFrame(1200, &out));
    EXPECT_EQ(out.state, img1200.state);
    EXPECT_EQ(out.mem1, img1200.mem1);
    cache.Close();
  }

  // Reopening with the same compat stamp reloads disk checkpoints and markers immediately.
  {
    Rollback::LinkReplay::ReplayCache reopened;
    reopened.Init(replay.string(), cache_dir, 0x1111222233334444ULL);
    EXPECT_EQ(reopened.CheckpointCount(), 4u);
    EXPECT_EQ(reopened.Markers().size(), 1u);
    EXPECT_EQ(reopened.MaxCachedFrame(), 3600);
    Rollback::MachineImage out;
    ASSERT_TRUE(reopened.Load(600, &out));
    EXPECT_EQ(out.state, img600.state);
    EXPECT_EQ(out.mem1, img600.mem1);
    EXPECT_EQ(out.l1_cache, img600.l1_cache);
    reopened.Close();
  }

  // Changing compat stamp invalidates the local disk cache cleanly.
  {
    Rollback::LinkReplay::ReplayCache invalidated;
    invalidated.Init(replay.string(), cache_dir, 0x9999888877776666ULL);
    EXPECT_EQ(invalidated.CheckpointCount(), 0u);
    EXPECT_TRUE(invalidated.Markers().empty());
    invalidated.Close();
  }
}

TEST(PodraceReplayTest, StepFramesRoundTripUnchangedPartlyAndFullyChanged)
{
  const auto anchor = RandomImage(50000, 1 << 20, 0, 1 << 14, 1);
  auto partial = anchor;
  partial.state[7] ^= 1;
  partial.state.back() ^= 0x80;  // In the short last page.
  for (size_t i = 0; i < partial.mem1.size(); i += 40961)
    partial.mem1[i] ^= 0xFF;
  partial.mem1[8191] ^= 1;  // Both sides of a page boundary.
  partial.mem1[8192] ^= 1;
  partial.l1_cache[0] ^= 1;
  auto full = anchor;
  for (auto* section : {&full.state, &full.mem1, &full.l1_cache})
  {
    for (u8& b : *section)
      b ^= 0xA5;
  }
  ExpectStepFramesRoundTrip(
      {anchor, anchor, partial, full, RandomImage(50000, 1 << 20, 0, 1 << 14, 77), partial});
}

TEST(PodraceReplayTest, StepFramesRoundTripWiiMemory)
{
  const auto anchor = RandomImage(123457, 1 << 20, 3 << 20, 1 << 18, 5);
  auto changed = anchor;
  for (size_t i = 100; i < changed.mem2.size(); i += 300007)
    changed.mem2[i] ^= 0x11;
  changed.mem2.back() ^= 1;
  changed.l1_cache[0x3FFFF] ^= 1;
  auto only_l1 = anchor;
  only_l1.l1_cache.assign(only_l1.l1_cache.size(), 0);
  ExpectStepFramesRoundTrip({anchor, changed, only_l1});
}

TEST(PodraceReplayTest, StepFramesRoundTripWhenTheStateChangesSize)
{
  const auto anchor = RandomImage(300001, 1 << 16, 0, 1 << 14, 9);
  std::vector<Rollback::MachineImage> images{anchor};
  for (const size_t size : {0, 1, 4095, 4096, 4097, 299999, 300002, 400000, 1000000})
  {
    auto cut = anchor;
    cut.state.resize(size, 0x3C);
    images.push_back(std::move(cut));
  }
  // Bytes added or removed early on move everything after them, as a queued event does.
  const auto extra = RandomBytes(9000, 10);
  for (const size_t count : {1, 32, 4096, 9000})
  {
    auto grown = anchor;
    grown.state.insert(grown.state.begin() + 5000, extra.begin(), extra.begin() + count);
    grown.state[200000] ^= 1;
    images.push_back(std::move(grown));
    auto shrunk = anchor;
    shrunk.state.erase(shrunk.state.begin() + 5000, shrunk.state.begin() + 5000 + count);
    images.push_back(std::move(shrunk));
  }
  // Two moves, the second one back, so the size stays the same.
  auto moved = anchor;
  moved.state.insert(moved.state.begin() + 5000, extra.begin(), extra.begin() + 32);
  moved.state.erase(moved.state.begin() + 250000, moved.state.begin() + 250032);
  images.push_back(std::move(moved));
  // Repetitive data matches in many places.
  auto repeated = anchor;
  for (size_t i = 0; i < repeated.state.size(); ++i)
    repeated.state[i] = static_cast<u8>(i % 48 == 0);
  images.push_back(std::move(repeated));
  ExpectStepFramesRoundTrip(images);

  // The other way round: the anchor is the small, large or repetitive one.
  std::ranges::reverse(images);
  ExpectStepFramesRoundTrip(images);
}

TEST(PodraceReplayTest, StepRingKeepsTheNewestFramesAndMovesItsAnchor)
{
  using Rollback::LinkReplay::ReplayCache;
  ReplayCache cache;
  auto image = RandomImage(5000, 1 << 16, 0, 1 << 14, 20);
  const auto at = [&](int frame) {
    auto copy = image;
    copy.mem1[static_cast<size_t>(frame) * 100] ^= 0xFF;
    return copy;
  };
  const int frames = static_cast<int>(ReplayCache::kMaxStepFrames) + 6;
  for (int f = 0; f < frames; ++f)
    cache.StoreStepFrame(f, at(f));
  Rollback::MachineImage out;
  EXPECT_FALSE(cache.HasStepFrame(5));
  EXPECT_FALSE(cache.LoadStepFrame(5, &out));
  for (int f = 6; f < frames; ++f)
  {
    ASSERT_TRUE(cache.LoadStepFrame(f, &out));
    ExpectSameImage(out, at(f));
  }
  // A far frame starts a new ring.
  cache.StoreStepFrame(500, at(500));
  cache.StoreStepFrame(501, at(501));
  EXPECT_FALSE(cache.HasStepFrame(frames - 1));
  ASSERT_TRUE(cache.LoadStepFrame(500, &out));
  ExpectSameImage(out, at(500));
  ASSERT_TRUE(cache.LoadStepFrame(501, &out));
  ExpectSameImage(out, at(501));
  cache.ClearStepFrames();
  EXPECT_FALSE(cache.LoadStepFrame(501, &out));
}

TEST(PodraceReplayTest, ReplayCacheEvictsToATightBudgetAndReloadsFromDisk)
{
  TempDir tmp;
  const fs::path replay = tmp.path / "run.podrace";
  {
    File::IOFile f(replay.string(), "wb");
    ASSERT_TRUE(f.WriteString(std::string(2048, 'R')));
  }
  const std::string cache_dir = (tmp.path / "cache").string();
  constexpr size_t kBudget = 1 << 20;

  // Random data, so every keyframe alone is over the budget. Deltas change size too.
  std::vector<Rollback::MachineImage> images;
  for (int i = 0; i < 9; ++i)
  {
    if (i % 3 == 0)
    {
      images.push_back(RandomImage(70000, 1 << 20, 1 << 18, 1 << 14, 40 + i * 4));
      continue;
    }
    auto delta = images[i - i % 3];
    delta.state.resize(i % 3 == 1 ? 60000 : 90001, 0x77);
    const auto noise = RandomBytes(300000, 90 + i);
    std::copy(noise.begin(), noise.end(), delta.mem1.begin() + 12345);
    images.push_back(std::move(delta));
  }
  const auto expect_all = [&](Rollback::LinkReplay::ReplayCache& cache) {
    // Newest first, then oldest first, so the kept keyframes are both hit and missed.
    Rollback::MachineImage out;
    for (int pass = 0; pass < 2; ++pass)
    {
      for (int n = 0; n < 9; ++n)
      {
        const int i = pass == 0 ? 8 - n : n;
        SCOPED_TRACE(i);
        ASSERT_TRUE(cache.Load(i * 600, &out));
        ExpectSameImage(out, images[i]);
      }
    }
  };

  {
    Rollback::LinkReplay::ReplayCache cache;
    cache.Init(replay.string(), cache_dir, 1, kBudget);
    Rollback::MachineImage out;
    for (int i = 0; i < 9; ++i)
    {
      cache.StoreAsync(i * 600, images[i], i % 3 == 0);
      // Read while the worker is still writing.
      cache.StoreMarker({static_cast<u32>(i), Rollback::PodraceReplay::kMarkerLevel, 0, i});
      ASSERT_TRUE(cache.Load(i * 600, &out));
      ExpectSameImage(out, images[i]);
    }
    // Frame 0 always stays in RAM. Everything else has to fit next to it or go.
    EXPECT_LT(cache.RamBytes(), kBudget * 2);
    EXPECT_EQ(cache.CheckpointCount(), 9u);
    expect_all(cache);
  }
  {
    Rollback::LinkReplay::ReplayCache reopened;
    reopened.Init(replay.string(), cache_dir, 1, kBudget);
    EXPECT_EQ(reopened.CheckpointCount(), 9u);
    EXPECT_EQ(reopened.Markers().size(), 9u);
    EXPECT_EQ(reopened.RamBytes(), 0u);
    expect_all(reopened);
  }
  // Damage a checkpoint on disk: loading it fails instead of restoring a wrong image.
  const fs::path file = fs::directory_iterator(cache_dir)->path();
  {
    File::IOFile f(file.string(), "r+b");
    ASSERT_TRUE(f.Seek(500000, File::SeekOrigin::Begin));
    ASSERT_TRUE(f.WriteString(std::string(64, 'x')));
  }
  Rollback::LinkReplay::ReplayCache damaged;
  damaged.Init(replay.string(), cache_dir, 1, kBudget);
  Rollback::MachineImage out;
  EXPECT_FALSE(damaged.Load(0, &out));
  EXPECT_FALSE(damaged.Load(600, &out));
  ASSERT_TRUE(damaged.Load(1800, &out));
  ExpectSameImage(out, images[3]);
  // Without a disk cache, evicted checkpoints are gone but frame 0 stays.
  Rollback::LinkReplay::ReplayCache ram_only;
  ram_only.Init(replay.string(), "", 1, kBudget);
  ram_only.StoreAsync(0, images[0], true);
  ram_only.StoreAsync(1800, images[3], true);
  EXPECT_FALSE(ram_only.Load(1800, &out));
  ASSERT_TRUE(ram_only.Load(0, &out));
  ExpectSameImage(out, images[0]);
}
