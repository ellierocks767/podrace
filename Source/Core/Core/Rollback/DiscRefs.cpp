// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/DiscRefs.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <thread>

#include <fmt/format.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Core/Rollback/DiscRefsHash.h"
#include "DiscIO/Volume.h"
#include "DiscIO/VolumeDisc.h"

namespace Rollback::DiscRefs
{
namespace
{
using namespace Hash;

// Keep anchors whose key's top byte is 0: about 1 window in 256.
constexpr int kSelectShift = 56;
// Disc copies of the same bytes (padding, repeated files) beyond this many add nothing.
constexpr size_t kMaxAnchorsPerKey = 4;
constexpr size_t kScanChunk = 16u << 20;
constexpr size_t kCompareChunk = 64u << 10;
constexpr char kCacheMagic[4] = {'P', 'D', 'I', 'X'};
constexpr u32 kCacheVersion = 1;

std::mutex s_boot_mutex;
std::string s_boot_disc;

bool Selected(u64 key)
{
  return (key >> kSelectShift) == 0;
}

bool Uniform(const u8* data)
{
  const u64 repeated = data[0] * 0x0101010101010101ull;
  std::array<u64, kWindow / sizeof(u64)> words;
  std::memcpy(words.data(), data, kWindow);
  return words[0] == repeated && words[1] == repeated && words[2] == repeated &&
         words[3] == repeated;
}

std::string CachePath(const std::string& disc_id)
{
  std::string name;
  for (const char c : disc_id)
    name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
  return File::GetUserPath(D_CACHE_IDX) + "PodraceDiscIndex" DIR_SEP + name + ".idx";
}
}  // namespace

void SetBootDisc(const std::string& path)
{
  std::lock_guard lock(s_boot_mutex);
  s_boot_disc = path;
}

std::string BootDisc()
{
  std::lock_guard lock(s_boot_mutex);
  return s_boot_disc;
}

std::string DiscIdOf(const DiscIO::Volume& volume)
{
  return fmt::format("{} rev {}, {} bytes", volume.GetGameID(), volume.GetRevision().value_or(0),
                     volume.GetDataSize());
}

Index::~Index() = default;

bool Index::ReadDisc(u64 offset, size_t length, u8* out) const
{
  if (offset > m_disc_size || length > m_disc_size - offset)
    return false;
  std::lock_guard lock(m_read_mutex);
  return m_volume->Read(offset, length, out, DiscIO::PARTITION_NONE);
}

std::unique_ptr<Index> Index::Open(const std::string& path)
{
  if (path.empty())
    return nullptr;
  std::unique_ptr<Index> index(new Index);
  index->m_volume = DiscIO::CreateVolume(path);
  if (!index->m_volume || index->m_volume->GetPartitions().size() > 0)
    return nullptr;  // Only GameCube discs: Wii partitions are encrypted on disc.
  index->m_disc_size = index->m_volume->GetDataSize();
  index->m_disc_id = DiscIdOf(*index->m_volume);
  if (index->m_disc_size < kWindow || index->m_disc_size / 4 > 0xFFFFFFFFull)
    return nullptr;

  const std::string cache = CachePath(index->m_disc_id);
  {
    File::IOFile file(cache, "rb");
    char magic[4]{};
    u32 version = 0;
    u64 disc_size = 0;
    u64 count = 0;
    if (file.IsOpen() && file.ReadBytes(magic, 4) && std::memcmp(magic, kCacheMagic, 4) == 0 &&
        file.ReadArray(&version, 1) && version == kCacheVersion && file.ReadArray(&disc_size, 1) &&
        disc_size == index->m_disc_size && file.ReadArray(&count, 1) && count < (64u << 20))
    {
      index->m_anchors.resize(count);
      if (file.ReadArray(index->m_anchors.data(), count))
        return index;
      index->m_anchors.clear();
    }
  }

  const auto start = std::chrono::steady_clock::now();
  constexpr unsigned max_threads = 8;
  const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, max_threads);
  auto buffer = std::make_unique_for_overwrite<u8[]>(kScanChunk + kWindow);
  std::array<std::vector<Anchor>, max_threads> slices;
  index->m_anchors.reserve(index->m_disc_size / 1024);
  size_t carried = 0;
  for (u64 offset = 0; offset < index->m_disc_size;)
  {
    const size_t length =
        static_cast<size_t>(std::min<u64>(kScanChunk, index->m_disc_size - offset));
    if (!index->m_volume->Read(offset, length, buffer.get() + carried, DiscIO::PARTITION_NONE))
    {
      ERROR_LOG_FMT(ROLLBACK, "Replay: couldn't read {} at {} to index it", path, offset);
      return nullptr;
    }

    // Keep the first unscanned aligned window at the start of the next buffer.
    const u64 buffer_start = offset - carried;
    const size_t valid = carried + length;
    if (valid < kWindow)
      break;
    const size_t windows = (valid - kWindow) / 4 + 1;
    const unsigned count = valid < (256u << 10) ? 1 : threads;
    const auto scan = [&](unsigned slice) {
      auto& anchors = slices[slice];
      anchors.clear();
      const size_t first = windows * slice / count;
      const size_t end = windows * (slice + 1) / count;
      anchors.reserve((end - first) / 256);
      const u8* data = buffer.get() + first * 4;
      u64 h = HashWindow(data);
      for (size_t i = first;; ++i)
      {
        const u64 key = Mix(h);
        if (Selected(key) && !Uniform(data))
          anchors.push_back({key, static_cast<u32>(buffer_start / 4 + i)});
        if (i + 1 == end)
          break;
        h = Roll4(h, data, data + kWindow);
        data += 4;
      }
    };

    std::array<std::thread, max_threads - 1> workers;
    for (unsigned i = 1; i < count; ++i)
      workers[i - 1] = std::thread(scan, i);
    scan(0);
    for (unsigned i = 1; i < count; ++i)
      workers[i - 1].join();
    for (unsigned i = 0; i < count; ++i)
      index->m_anchors.insert(index->m_anchors.end(), slices[i].begin(), slices[i].end());

    carried = valid - windows * 4;
    std::memmove(buffer.get(), buffer.get() + windows * 4, carried);
    offset += length;
  }

  std::sort(index->m_anchors.begin(), index->m_anchors.end());
  // Cap each key's copies; keep the earliest offsets.
  auto out = index->m_anchors.begin();
  for (auto it = index->m_anchors.begin(); it != index->m_anchors.end();)
  {
    auto end = it;
    while (end != index->m_anchors.end() && end->key == it->key)
      ++end;
    const size_t keep = std::min<size_t>(kMaxAnchorsPerKey, end - it);
    out = std::move(it, it + keep, out);
    it = end;
  }
  index->m_anchors.erase(out, index->m_anchors.end());
  index->m_anchors.shrink_to_fit();

  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - start)
                      .count();
  NOTICE_LOG_FMT(ROLLBACK, "Replay: indexed {} ({} anchors) in {} ms", index->m_disc_id,
                 index->m_anchors.size(), ms);

  File::CreateFullPath(cache);
  const std::string temp = cache + ".tmp";
  {
    File::IOFile file(temp, "wb");
    const u64 count = index->m_anchors.size();
    const bool ok = file.IsOpen() && file.WriteBytes(kCacheMagic, 4) &&
                    file.WriteArray(&kCacheVersion, 1) && file.WriteArray(&index->m_disc_size, 1) &&
                    file.WriteArray(&count, 1) && file.WriteArray(index->m_anchors.data(), count);
    if (!ok)
      WARN_LOG_FMT(ROLLBACK, "Replay: couldn't cache the disc index at {}", temp);
  }
  File::Rename(temp, cache);
  return index;
}

std::vector<Ref> Index::Find(const u8* data, size_t size, u64 base, u32 min_length) const
{
  std::vector<Ref> refs;
  if (size < kWindow || m_anchors.empty())
    return refs;

  // Each call owns its blocks. Keep both sides of a boundary for each candidate
  // even when the four copies are spaced an exact multiple of the cache size apart.
  struct Block
  {
    u64 start = ~u64{0};
    std::unique_ptr<u8[]> bytes;
  };
  std::array<Block, 2 * kMaxAnchorsPerKey> blocks;
  size_t next = 0;
  const auto byte_at = [&](u64 offset) -> const u8* {
    const u64 start = offset - offset % kCompareChunk;
    for (const Block& block : blocks)
    {
      if (block.start == start)
        return block.bytes.get() + (offset - start);
    }
    Block& block = blocks[next];
    next = (next + 1) % blocks.size();
    block.start = ~u64{0};
    if (!block.bytes)
      block.bytes = std::make_unique_for_overwrite<u8[]>(kCompareChunk);
    const size_t length = static_cast<size_t>(std::min<u64>(kCompareChunk, m_disc_size - start));
    if (!ReadDisc(start, length, block.bytes.get()))
      return nullptr;
    block.start = start;
    return block.bytes.get() + (offset - start);
  };

  size_t covered = 0;
  size_t p = 0;
  u64 h = HashWindow(data);
  while (true)
  {
    const u64 key = Mix(h);
    bool matched = false;
    if (Selected(key) && !Uniform(data + p))
    {
      auto it = std::lower_bound(m_anchors.begin(), m_anchors.end(), Anchor{key, 0});
      for (; it != m_anchors.end() && it->key == key && !matched; ++it)
      {
        const u64 d = static_cast<u64>(it->offset_div4) * 4;
        if (d > m_disc_size || m_disc_size - d < kWindow)
          continue;

        // Check the anchor and extend it in the same pass, stopping at block boundaries.
        size_t forward = 0;
        const size_t forward_limit = static_cast<size_t>(std::min<u64>(size - p, m_disc_size - d));
        while (forward < forward_limit)
        {
          const u64 at = d + forward;
          const u8* disc = byte_at(at);
          if (!disc)
            break;
          const size_t step =
              std::min<size_t>(kCompareChunk - at % kCompareChunk, forward_limit - forward);
          const u8* image = data + p + forward;
          if (std::memcmp(disc, image, step) != 0)
          {
            forward += std::mismatch(disc, disc + step, image).first - disc;
            break;
          }
          forward += step;
        }
        if (forward < kWindow)
          continue;

        // Extend backwards, never into the previous copy.
        size_t back = 0;
        const size_t back_limit = static_cast<size_t>(std::min<u64>(p - covered, d));
        while (back < back_limit)
        {
          const u64 at = d - back - 1;
          const u8* disc = byte_at(at);
          if (!disc)
            break;
          const size_t step = std::min<size_t>(at % kCompareChunk + 1, back_limit - back);
          size_t same = 0;
          while (same < step && *(disc - same) == data[p - back - 1 - same])
            ++same;
          back += same;
          if (same < step)
            break;
        }

        if (back + forward >= min_length)
        {
          refs.push_back({base + p - back, d - back, static_cast<u32>(back + forward)});
          covered = p + forward;
          matched = true;
        }
      }
    }

    if (matched)
    {
      p = covered;
      if (p + kWindow > size)
        break;
      h = HashWindow(data + p);
      continue;
    }
    if (p + kWindow >= size)
      break;
    h = Roll(h, data[p], data[p + kWindow]);
    ++p;
  }
  return refs;
}

bool Restore(const std::string& disc_path, const std::vector<Ref>& refs, u8* image,
             size_t image_size)
{
  if (refs.empty())
    return true;
  const std::unique_ptr<DiscIO::Volume> volume = DiscIO::CreateVolume(disc_path);
  if (!volume)
    return false;
  const u64 disc_size = volume->GetDataSize();
  for (const Ref& ref : refs)
  {
    if (ref.image_offset > image_size || ref.length > image_size - ref.image_offset ||
        ref.disc_offset > disc_size || ref.length > disc_size - ref.disc_offset)
    {
      return false;
    }
    if (!volume->Read(ref.disc_offset, ref.length, image + ref.image_offset,
                      DiscIO::PARTITION_NONE))
    {
      return false;
    }
  }
  return true;
}
}  // namespace Rollback::DiscRefs
