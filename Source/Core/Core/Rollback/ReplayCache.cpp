// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/ReplayCache.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <xxh3.h>
#include <zstd.h>

#include "Common/CommonPaths.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/Logging/Log.h"
#include "Common/StringUtil.h"

namespace Rollback::LinkReplay
{
namespace
{
constexpr char kCacheMagic[4] = {'P', 'R', 'S', 'C'};
constexpr u32 kCacheVersion = 1;
constexpr size_t kCacheHeaderSize = 32;
constexpr u8 kRecordCheckpoint = 1;
constexpr u8 kRecordMarker = 2;
constexpr size_t kCheckpointMetaSize = 32;
constexpr size_t kMarkerRecordSize = 12;
constexpr int kZstdFastLevel = 1;
constexpr size_t kMaxWorkerQueue = 3;
constexpr size_t kMaxRawKeyframes = 2;
constexpr size_t kMaxImageBytes = 256ull << 20;
constexpr size_t kChunkSize = 16 << 10;
constexpr size_t kStepPageSize = 4096;
// How many pages in a row may fail to turn up elsewhere in the anchor before the search stops.
constexpr int kMaxFailedShiftSearches = 64;

void PutU16(u8* p, u16 v)
{
  p[0] = static_cast<u8>(v & 0xff);
  p[1] = static_cast<u8>((v >> 8) & 0xff);
}

void PutU32(u8* p, u32 v)
{
  p[0] = static_cast<u8>(v & 0xff);
  p[1] = static_cast<u8>((v >> 8) & 0xff);
  p[2] = static_cast<u8>((v >> 16) & 0xff);
  p[3] = static_cast<u8>((v >> 24) & 0xff);
}

void PutU64(u8* p, u64 v)
{
  for (int i = 0; i < 8; ++i)
    p[i] = static_cast<u8>((v >> (i * 8)) & 0xff);
}

u32 GetU32(const u8* p)
{
  return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
         (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}

u64 GetU64(const u8* p)
{
  u64 v = 0;
  for (int i = 0; i < 8; ++i)
    v |= static_cast<u64>(p[i]) << (i * 8);
  return v;
}

// dst = src ^ base. Bytes past the end of `base` are copied. The buffers must not overlap.
void XorSection(u8* __restrict dst, const u8* __restrict src, size_t src_len,
                const u8* __restrict base, size_t base_len)
{
  const size_t overlap = std::min(src_len, base_len);
  size_t i = 0;
  for (; i + sizeof(u64) <= overlap; i += sizeof(u64))
  {
    u64 a, b;
    std::memcpy(&a, src + i, sizeof(a));
    std::memcpy(&b, base + i, sizeof(b));
    a ^= b;
    std::memcpy(dst + i, &a, sizeof(a));
  }
  for (; i < overlap; ++i)
    dst[i] = src[i] ^ base[i];
  if (src_len > overlap)
    std::memcpy(dst + overlap, src + overlap, src_len - overlap);
}

// The sections of an image, in the order they are stored.
std::array<const std::vector<u8>*, 4> Sections(const Rollback::MachineImage& image)
{
  return {&image.state, &image.mem1, &image.mem2, &image.l1_cache};
}

std::array<std::vector<u8>*, 4> Sections(Rollback::MachineImage& image)
{
  return {&image.state, &image.mem1, &image.mem2, &image.l1_cache};
}

// Compresses `total` bytes, written in any number of pieces, into one zstd frame.
class ZstdWriter
{
public:
  ZstdWriter(ZSTD_CCtx* ctx, u64 total, std::vector<u8>* out) : m_ctx(ctx), m_out(out)
  {
    m_out->clear();
    m_ok = m_ctx && !ZSTD_isError(ZSTD_CCtx_reset(m_ctx, ZSTD_reset_session_and_parameters)) &&
           !ZSTD_isError(ZSTD_CCtx_setParameter(m_ctx, ZSTD_c_compressionLevel, kZstdFastLevel)) &&
           !ZSTD_isError(ZSTD_CCtx_setPledgedSrcSize(m_ctx, total));
  }

  void Write(const u8* data, size_t size)
  {
    ZSTD_inBuffer in{data, size, 0};
    while (m_ok && in.pos < in.size)
      Run(&in, ZSTD_e_continue);
  }

  // False if anything failed, including fewer or more bytes than `total`.
  bool Finish()
  {
    ZSTD_inBuffer in{nullptr, 0, 0};
    while (m_ok && Run(&in, ZSTD_e_end) != 0)
    {
    }
    if (!m_ok)
      m_out->clear();
    // What's kept counts against a RAM budget by size, so don't hold spare capacity.
    m_out->shrink_to_fit();
    return m_ok;
  }

private:
  size_t Run(ZSTD_inBuffer* in, ZSTD_EndDirective directive)
  {
    ZSTD_outBuffer out{m_buffer.data(), m_buffer.size(), 0};
    const size_t left = ZSTD_compressStream2(m_ctx, &out, in, directive);
    m_ok = !ZSTD_isError(left);
    if (m_ok)
      m_out->insert(m_out->end(), m_buffer.data(), m_buffer.data() + out.pos);
    return left;
  }

  ZSTD_CCtx* m_ctx;
  std::vector<u8>* m_out;
  bool m_ok = false;
  std::array<u8, kChunkSize> m_buffer;
};

// Reads one zstd frame back in any number of pieces.
class ZstdReader
{
public:
  ZstdReader(ZSTD_DCtx* ctx, const std::vector<u8>& blob)
      : m_ctx(ctx), m_in{blob.data(), blob.size(), 0}
  {
    m_ok = m_ctx && !ZSTD_isError(ZSTD_DCtx_reset(m_ctx, ZSTD_reset_session_only));
  }

  bool Read(u8* dst, size_t size)
  {
    ZSTD_outBuffer out{dst, size, 0};
    while (m_ok && out.pos < out.size)
    {
      const size_t in_before = m_in.pos;
      const size_t out_before = out.pos;
      m_left = ZSTD_decompressStream(m_ctx, &out, &m_in);
      // No progress means the blob is cut short.
      m_ok = !ZSTD_isError(m_left) && (m_in.pos != in_before || out.pos != out_before);
      if (m_left == 0)
        break;
    }
    m_ok = m_ok && out.pos == out.size;
    return m_ok;
  }

  // True if the frame held exactly the bytes that were read.
  bool Finish()
  {
    if (m_ok && m_left != 0)
    {
      ZSTD_outBuffer out{nullptr, 0, 0};
      m_left = ZSTD_decompressStream(m_ctx, &out, &m_in);
    }
    return m_ok && m_left == 0;
  }

private:
  ZSTD_DCtx* m_ctx;
  ZSTD_inBuffer m_in;
  size_t m_left = 1;
  bool m_ok = false;
};

// Compresses the image's sections back to back, XOR'd with those of `base` if there is one.
bool CompressImage(ZSTD_CCtx* ctx, const Rollback::MachineImage& image,
                   const Rollback::MachineImage* base, std::vector<u8>* out)
{
  const auto sections = Sections(image);
  u64 total = 0;
  for (const auto* section : sections)
    total += section->size();
  ZstdWriter writer(ctx, total, out);
  std::array<u8, kChunkSize> chunk;
  for (size_t s = 0; s < sections.size(); ++s)
  {
    const std::span<const u8> src = *sections[s];
    const std::span<const u8> ref = base ? *Sections(*base)[s] : std::span<const u8>{};
    const size_t overlap = std::min(src.size(), ref.size());
    for (size_t pos = 0; pos < overlap; pos += kChunkSize)
    {
      const size_t len = std::min(kChunkSize, overlap - pos);
      XorSection(chunk.data(), src.data() + pos, len, ref.data() + pos, len);
      writer.Write(chunk.data(), len);
    }
    writer.Write(src.data() + overlap, src.size() - overlap);
  }
  return writer.Finish();
}

// Undoes CompressImage. The sections of `out` must already have their sizes.
bool DecompressImage(ZSTD_DCtx* ctx, const std::vector<u8>& blob,
                     const Rollback::MachineImage* base, Rollback::MachineImage* out)
{
  ZstdReader reader(ctx, blob);
  const auto sections = Sections(*out);
  std::array<u8, kChunkSize> chunk;
  for (size_t s = 0; s < sections.size(); ++s)
  {
    const std::span<u8> dst = *sections[s];
    const std::span<const u8> ref = base ? *Sections(*base)[s] : std::span<const u8>{};
    const size_t overlap = std::min(dst.size(), ref.size());
    for (size_t pos = 0; pos < overlap; pos += kChunkSize)
    {
      const size_t len = std::min(kChunkSize, overlap - pos);
      if (!reader.Read(chunk.data(), len))
        return false;
      XorSection(dst.data() + pos, chunk.data(), len, ref.data() + pos, len);
    }
    if (!reader.Read(dst.data() + overlap, dst.size() - overlap))
      return false;
  }
  return reader.Finish();
}

// The anchor's bytes from `pos` on, or nothing if that is outside it.
std::span<const u8> AnchorFrom(const std::vector<u8>& anchor, s64 pos)
{
  if (pos < 0 || pos >= static_cast<s64>(anchor.size()))
    return {};
  return std::span<const u8>(anchor).subspan(static_cast<size_t>(pos));
}

bool MatchesAnchor(std::span<const u8> page, const std::vector<u8>& anchor, s64 pos)
{
  const std::span<const u8> ref = AnchorFrom(anchor, pos);
  return ref.size() >= page.size() && std::memcmp(page.data(), ref.data(), page.size()) == 0;
}

// Looks for `page` within a page's distance of `offset` in the anchor.
std::optional<s32> FindShift(std::span<const u8> page, const std::vector<u8>& anchor, size_t offset)
{
  constexpr size_t kProbeSize = 32;
  // Search for a piece that starts where the bytes change: a run of equal bytes is everywhere.
  const auto change = std::adjacent_find(page.begin(), page.end(), std::not_equal_to<>());
  const size_t probe = static_cast<size_t>(change - page.begin());
  if (probe + kProbeSize > page.size())
    return std::nullopt;
  const size_t begin = std::min(anchor.size(), offset - std::min(offset, kStepPageSize));
  const size_t end = std::min(anchor.size(), offset + page.size() + kStepPageSize);
  const std::string_view window(reinterpret_cast<const char*>(anchor.data()) + begin, end - begin);
  const std::string_view needle(reinterpret_cast<const char*>(page.data()) + probe, kProbeSize);
  // The first few places are enough. More means repetitive data.
  size_t at = window.find(needle);
  for (int tries = 0; at != std::string_view::npos && tries < 8; ++tries)
  {
    const s64 pos = static_cast<s64>(begin + at) - static_cast<s64>(probe);
    if (MatchesAnchor(page, anchor, pos))
      return static_cast<s32>(pos - static_cast<s64>(offset));
    at = window.find(needle, at + 1);
  }
  return std::nullopt;
}
}  // namespace

void ReplayCache::ZstdDeleter::operator()(ZSTD_CCtx* ctx) const
{
  ZSTD_freeCCtx(ctx);
}

void ReplayCache::ZstdDeleter::operator()(ZSTD_DCtx* ctx) const
{
  ZSTD_freeDCtx(ctx);
}

ReplayCache::~ReplayCache()
{
  Close();
}

u64 ReplayCache::HashReplayFile(const std::string& path, u64* out_size)
{
  File::IOFile file(path, "rb");
  if (!file.IsOpen())
  {
    if (out_size)
      *out_size = 0;
    return 0;
  }
  const u64 size = file.GetSize();
  if (out_size)
    *out_size = size;

  constexpr size_t kSample = 64 << 10;
  std::vector<u8> buf(8 + std::min<u64>(size, kSample * 2));
  PutU64(buf.data(), size);
  if (size <= kSample * 2)
  {
    if (size > 0 && !file.ReadBytes(buf.data() + 8, static_cast<size_t>(size)))
      return 0;
  }
  else
  {
    if (!file.ReadBytes(buf.data() + 8, kSample))
      return 0;
    if (!file.Seek(static_cast<s64>(size - kSample), File::SeekOrigin::Begin) ||
        !file.ReadBytes(buf.data() + 8 + kSample, kSample))
    {
      return 0;
    }
  }
  return XXH3_64bits(buf.data(), buf.size());
}

void ReplayCache::Init(const std::string& replay_path, const std::string& cache_dir,
                       u64 compat_hash, size_t ram_budget, size_t disk_budget)
{
  Close();
  m_compat_hash = compat_hash;
  m_ram_budget = ram_budget;
  m_disk_budget = disk_budget;
  m_cache_dir = cache_dir;
  m_replay_hash = HashReplayFile(replay_path, &m_replay_size);
  m_disk_enabled = !m_cache_dir.empty() && m_replay_hash != 0 && m_disk_budget > 0;
  m_disk_header_written = false;

  if (m_disk_enabled)
  {
    File::CreateFullPath(m_cache_dir + DIR_SEP);
    m_cache_path =
        m_cache_dir + DIR_SEP + fmt::format("{:016x}.seekcache", m_replay_hash);
    PruneCacheDirectory();
    LoadExistingCacheFile();
  }

  m_running = true;
  m_worker = std::thread([this] { WorkerLoop(); });
}

void ReplayCache::Close()
{
  if (m_worker.joinable())
  {
    {
      std::lock_guard lock(m_mutex);
      WorkItem stop;
      stop.kind = WorkItem::Kind::Stop;
      m_queue.push_back(std::move(stop));
    }
    m_cv.notify_all();
    m_worker.join();
  }
  std::lock_guard lock(m_mutex);
  m_running = false;
  m_queue.clear();
  m_queued_frames.clear();
  m_entries.clear();
  m_raw_keyframes.clear();
  m_markers.clear();
  m_ram_bytes = 0;
  m_max_cached_frame = -1;
  m_worker_cctx.reset();
  m_load_dctx.reset();
  ClearStepFrames();
}

void ReplayCache::PruneCacheDirectory() const
{
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path dir = StringToPath(m_cache_dir);
  if (!fs::is_directory(dir, ec))
    return;

  struct FileInfo
  {
    fs::path path;
    u64 size;
    fs::file_time_type mtime;
  };
  std::vector<FileInfo> files;
  u64 total = 0;
  const fs::path keep = StringToPath(m_cache_path);
  for (const auto& entry : fs::directory_iterator(dir, ec))
  {
    if (!entry.is_regular_file(ec) || entry.path().extension() != ".seekcache")
      continue;
    const u64 sz = entry.file_size(ec);
    const auto mtime = entry.last_write_time(ec);
    if (!ec)
    {
      total += sz;
      files.push_back({entry.path(), sz, mtime});
    }
  }
  if (total <= m_disk_budget)
    return;
  std::sort(files.begin(), files.end(),
            [](const FileInfo& a, const FileInfo& b) { return a.mtime < b.mtime; });
  for (const auto& info : files)
  {
    if (total <= m_disk_budget)
      break;
    if (info.path == keep)
      continue;
    fs::remove(info.path, ec);
    if (!ec)
      total = total > info.size ? total - info.size : 0;
  }
}

void ReplayCache::LoadExistingCacheFile()
{
  File::IOFile file(m_cache_path, "rb");
  if (!file.IsOpen())
    return;
  const u64 file_size = file.GetSize();
  if (file_size < kCacheHeaderSize)
  {
    file.Close();
    File::Delete(m_cache_path);
    return;
  }
  u8 hdr[kCacheHeaderSize]{};
  if (!file.ReadBytes(hdr, sizeof(hdr)) || std::memcmp(hdr, kCacheMagic, 4) != 0 ||
      GetU32(hdr + 4) != kCacheVersion || GetU64(hdr + 8) != m_compat_hash ||
      GetU64(hdr + 16) != m_replay_hash || GetU64(hdr + 24) != m_replay_size)
  {
    file.Close();
    File::Delete(m_cache_path);
    return;
  }

  u64 pos = kCacheHeaderSize;
  size_t loaded_checkpoints = 0;
  while (pos + 5 <= file_size)
  {
    u8 rec_hdr[5]{};
    if (!file.ReadBytes(rec_hdr, sizeof(rec_hdr)))
      break;
    const u8 type = rec_hdr[0];
    const u32 len = GetU32(rec_hdr + 1);
    pos += 5;
    if (len > file_size - pos)
      break;

    if (type == kRecordCheckpoint && len > kCheckpointMetaSize)
    {
      u8 meta[kCheckpointMetaSize]{};
      if (!file.ReadBytes(meta, sizeof(meta)))
        break;
      Entry e;
      e.frame = static_cast<s32>(GetU32(meta + 0));
      e.base_frame = static_cast<s32>(GetU32(meta + 4));
      e.state_size = GetU32(meta + 8);
      e.mem1_size = GetU32(meta + 12);
      e.mem2_size = GetU32(meta + 16);
      e.l1_size = GetU32(meta + 20);
      e.raw_hash = GetU64(meta + 24);
      e.disk_offset = pos + kCheckpointMetaSize;
      e.disk_size = len - static_cast<u32>(kCheckpointMetaSize);
      const u64 raw_total =
          static_cast<u64>(e.state_size) + e.mem1_size + e.mem2_size + e.l1_size;
      if (e.frame >= 0 && raw_total > 0 && raw_total <= kMaxImageBytes &&
          (e.base_frame < 0 || m_entries.contains(e.base_frame)))
      {
        m_max_cached_frame = std::max(m_max_cached_frame, e.frame);
        m_entries[e.frame] = std::move(e);
        ++loaded_checkpoints;
      }
      pos += len;
      if (!file.Seek(static_cast<s64>(pos), File::SeekOrigin::Begin))
        break;
    }
    else if (type == kRecordMarker && len == kMarkerRecordSize)
    {
      u8 body[kMarkerRecordSize]{};
      if (!file.ReadBytes(body, sizeof(body)))
        break;
      PodraceReplay::Marker m;
      m.frame = GetU32(body + 0);
      m.kind = body[4];
      m.flags = body[5];
      m.value = static_cast<s32>(GetU32(body + 8));
      m_markers.push_back(m);
      pos += len;
    }
    else
    {
      pos += len;
      if (!file.Seek(static_cast<s64>(pos), File::SeekOrigin::Begin))
        break;
    }
  }

  // If the file ended with a truncated record from a prior crash, truncate cleanly back to `pos`.
  file.Close();
  if (pos < file_size)
  {
    std::error_code ec;
    std::filesystem::resize_file(StringToPath(m_cache_path), pos, ec);
  }
  m_disk_header_written = true;
  if (loaded_checkpoints > 0 || !m_markers.empty())
  {
    NOTICE_LOG_FMT(ROLLBACK, "ReplayCache: loaded {} checkpoints and {} markers from {}",
                   loaded_checkpoints, m_markers.size(), m_cache_path);
  }
}

bool ReplayCache::EnsureDiskFileOpen()
{
  if (!m_disk_enabled)
    return false;
  if (m_disk_header_written)
    return true;
  File::IOFile file(m_cache_path, "wb");
  if (!file.IsOpen())
  {
    m_disk_enabled = false;
    return false;
  }
  u8 hdr[kCacheHeaderSize]{};
  std::memcpy(hdr, kCacheMagic, 4);
  PutU32(hdr + 4, kCacheVersion);
  PutU64(hdr + 8, m_compat_hash);
  PutU64(hdr + 16, m_replay_hash);
  PutU64(hdr + 24, m_replay_size);
  if (!file.WriteBytes(hdr, sizeof(hdr)) || !file.Flush())
  {
    m_disk_enabled = false;
    return false;
  }
  m_disk_header_written = true;
  return true;
}

void ReplayCache::StoreAsync(int frame, Rollback::MachineImage image, bool is_keyframe)
{
  if (frame < 0 || image.state.empty())
    return;
  std::lock_guard lock(m_mutex);
  if (!m_running || m_entries.contains(frame) || m_queued_frames.contains(frame))
    return;
  if (!is_keyframe && m_queue.size() >= kMaxWorkerQueue)
    return;
  WorkItem item;
  item.kind = WorkItem::Kind::Checkpoint;
  item.frame = frame;
  item.is_keyframe = is_keyframe;
  item.image = std::move(image);
  m_queued_frames[frame]++;
  m_queue.push_back(std::move(item));
  m_cv.notify_one();
}

void ReplayCache::StoreMarker(const PodraceReplay::Marker& marker)
{
  std::lock_guard lock(m_mutex);
  for (const auto& existing : m_markers)
  {
    if (existing.frame == marker.frame && existing.kind == marker.kind &&
        existing.flags == marker.flags && existing.value == marker.value)
    {
      return;
    }
  }
  m_markers.push_back(marker);
  if (!m_running || !m_disk_enabled)
    return;
  WorkItem item;
  item.kind = WorkItem::Kind::Marker;
  item.marker = marker;
  m_queue.push_back(std::move(item));
  m_cv.notify_one();
}

std::vector<PodraceReplay::Marker> ReplayCache::Markers() const
{
  std::lock_guard lock(m_mutex);
  return m_markers;
}

bool ReplayCache::Has(int frame) const
{
  std::lock_guard lock(m_mutex);
  return m_entries.contains(frame) || m_queued_frames.contains(frame);
}

bool ReplayCache::HasNear(int frame, int distance) const
{
  std::lock_guard lock(m_mutex);
  auto check = [&](const auto& map) {
    auto it = map.lower_bound(frame - distance);
    return it != map.end() && it->first <= frame + distance;
  };
  return check(m_entries) || check(m_queued_frames);
}

std::optional<int> ReplayCache::NearestCheckpoint(int target_frame) const
{
  std::lock_guard lock(m_mutex);
  int best = -1;
  if (!m_entries.empty())
  {
    auto it = m_entries.upper_bound(target_frame);
    if (it != m_entries.begin())
    {
      --it;
      best = std::max(best, it->first);
    }
  }
  if (!m_queued_frames.empty())
  {
    auto it = m_queued_frames.upper_bound(target_frame);
    if (it != m_queued_frames.begin())
    {
      --it;
      best = std::max(best, it->first);
    }
  }
  if (best < 0)
    return std::nullopt;
  return best;
}

int ReplayCache::MaxCachedFrame() const
{
  std::lock_guard lock(m_mutex);
  return m_max_cached_frame;
}

size_t ReplayCache::CheckpointCount() const
{
  std::lock_guard lock(m_mutex);
  return m_entries.size();
}

size_t ReplayCache::RamBytes() const
{
  std::lock_guard lock(m_mutex);
  return m_ram_bytes;
}

u64 ReplayCache::HashImage(const Rollback::MachineImage& image)
{
  XXH3_state_t* state = XXH3_createState();
  XXH3_64bits_reset(state);
  if (!image.state.empty())
    XXH3_64bits_update(state, image.state.data(), image.state.size());
  if (!image.mem1.empty())
    XXH3_64bits_update(state, image.mem1.data(), image.mem1.size());
  if (!image.mem2.empty())
    XXH3_64bits_update(state, image.mem2.data(), image.mem2.size());
  if (!image.l1_cache.empty())
    XXH3_64bits_update(state, image.l1_cache.data(), image.l1_cache.size());
  const u64 hash = XXH3_64bits_digest(state);
  XXH3_freeState(state);
  return hash;
}

void ReplayCache::RememberRawKeyframeLocked(int frame,
                                            std::shared_ptr<const Rollback::MachineImage> image)
{
  ++m_use_clock;
  for (auto& kf : m_raw_keyframes)
  {
    if (kf.frame == frame)
    {
      kf.last_used = m_use_clock;
      return;
    }
  }
  if (m_raw_keyframes.size() >= kMaxRawKeyframes)
  {
    auto oldest = std::min_element(m_raw_keyframes.begin(), m_raw_keyframes.end(),
                                   [](const RawKeyframe& a, const RawKeyframe& b) {
                                     return a.last_used < b.last_used;
                                   });
    m_raw_keyframes.erase(oldest);
  }
  m_raw_keyframes.push_back({frame, std::move(image), m_use_clock});
}

bool ReplayCache::ReadBlobFromDisk(u64 offset, u32 size, std::vector<u8>* out)
{
  std::lock_guard disk_lock(m_disk_mutex);
  File::IOFile file(m_cache_path, "rb");
  if (!file.IsOpen() || !file.Seek(static_cast<s64>(offset), File::SeekOrigin::Begin))
    return false;
  out->resize(size);
  return file.ReadBytes(out->data(), size);
}

std::shared_ptr<const Rollback::MachineImage> ReplayCache::LoadRawKeyframeLocked(int frame)
{
  for (auto& kf : m_raw_keyframes)
  {
    if (kf.frame == frame)
    {
      kf.last_used = ++m_use_clock;
      return kf.image;
    }
  }
  auto it = m_entries.find(frame);
  if (it == m_entries.end() || it->second.base_frame >= 0)
    return nullptr;
  auto image = std::make_shared<Rollback::MachineImage>();
  if (!DecompressEntryLocked(it->second, nullptr, image.get()))
    return nullptr;
  RememberRawKeyframeLocked(frame, image);
  return image;
}

bool ReplayCache::DecompressEntryLocked(Entry& entry, const Rollback::MachineImage* base,
                                        Rollback::MachineImage* out)
{
  std::vector<u8> disk_blob;
  const std::vector<u8>* blob = &entry.compressed;
  if (blob->empty())
  {
    if (entry.disk_offset == 0 || entry.disk_size == 0 ||
        !ReadBlobFromDisk(entry.disk_offset, entry.disk_size, &disk_blob))
    {
      return false;
    }
    blob = &disk_blob;
  }

  const u64 raw_total =
      static_cast<u64>(entry.state_size) + entry.mem1_size + entry.mem2_size + entry.l1_size;
  if (raw_total == 0 || raw_total > kMaxImageBytes)
    return false;
  out->state.resize(entry.state_size);
  out->mem1.resize(entry.mem1_size);
  out->mem2.resize(entry.mem2_size);
  out->l1_cache.resize(entry.l1_size);
  if (!m_load_dctx)
    m_load_dctx.reset(ZSTD_createDCtx());
  return DecompressImage(m_load_dctx.get(), *blob, base, out) && HashImage(*out) == entry.raw_hash;
}

bool ReplayCache::Load(int frame, Rollback::MachineImage* out)
{
  std::unique_lock lock(m_mutex);
  // If this checkpoint is currently in the worker queue, wait briefly for it to finish.
  m_done_cv.wait(lock, [this, frame] {
    return !m_queued_frames.contains(frame) || !m_running;
  });
  auto it = m_entries.find(frame);
  if (it == m_entries.end())
    return false;
  Entry& entry = it->second;
  entry.last_used = ++m_use_clock;
  const auto keyframe = LoadRawKeyframeLocked(entry.base_frame >= 0 ? entry.base_frame : frame);
  if (!keyframe)
    return false;
  if (entry.base_frame >= 0)
    return DecompressEntryLocked(entry, keyframe.get(), out);
  *out = *keyframe;
  return true;
}

void ReplayCache::EvictRamLocked()
{
  while (m_ram_bytes > m_ram_budget)
  {
    // Prefer evicting disk-backed entries first (they remain instantly indexed on disk),
    // then non-keyframe deltas, and finally oldest keyframes (never frame 0).
    auto victim = m_entries.end();
    int best_tier = 10;
    u64 best_age = std::numeric_limits<u64>::max();

    for (auto it = m_entries.begin(); it != m_entries.end(); ++it)
    {
      const Entry& e = it->second;
      if (e.compressed.empty() || e.frame == 0)
        continue;
      int tier = 0;
      if (e.disk_offset != 0)
        tier = e.base_frame >= 0 ? 0 : 1;
      else
        tier = e.base_frame >= 0 ? 2 : 3;
      if (tier < best_tier || (tier == best_tier && e.last_used < best_age))
      {
        best_tier = tier;
        best_age = e.last_used;
        victim = it;
      }
    }
    if (victim == m_entries.end())
      break;

    m_ram_bytes -= victim->second.compressed.size();
    victim->second.compressed.clear();
    victim->second.compressed.shrink_to_fit();
    // If not backed by disk, drop the entry (and any deltas referencing it if it was a keyframe).
    if (victim->second.disk_offset == 0)
    {
      const int dropped_frame = victim->first;
      const bool was_keyframe = victim->second.base_frame < 0;
      m_entries.erase(victim);
      if (was_keyframe)
      {
        for (auto it = m_entries.begin(); it != m_entries.end();)
        {
          if (it->second.base_frame == dropped_frame)
          {
            m_ram_bytes -= it->second.compressed.size();
            it = m_entries.erase(it);
          }
          else
          {
            ++it;
          }
        }
      }
    }
  }
}

void ReplayCache::WorkerLoop()
{
  for (;;)
  {
    WorkItem item;
    {
      std::unique_lock lock(m_mutex);
      m_cv.wait(lock, [this] { return !m_queue.empty(); });
      item = std::move(m_queue.front());
      m_queue.pop_front();
    }

    if (item.kind == WorkItem::Kind::Stop)
      break;

    if (item.kind == WorkItem::Kind::Marker)
    {
      std::lock_guard disk_lock(m_disk_mutex);
      if (EnsureDiskFileOpen())
      {
        File::IOFile file(m_cache_path, "ab");
        if (file.IsOpen())
        {
          u8 rec[5 + kMarkerRecordSize]{};
          rec[0] = kRecordMarker;
          PutU32(rec + 1, static_cast<u32>(kMarkerRecordSize));
          PutU32(rec + 5, item.marker.frame);
          rec[9] = item.marker.kind;
          rec[10] = item.marker.flags;
          PutU16(rec + 11, 0);
          PutU32(rec + 13, static_cast<u32>(item.marker.value));
          file.WriteBytes(rec, sizeof(rec));
          file.Flush();
        }
      }
      continue;
    }

    // Find a base keyframe in the raw keyframe LRU if storing a delta.
    int base_frame = -1;
    std::shared_ptr<const Rollback::MachineImage> base;
    if (!item.is_keyframe)
    {
      std::lock_guard lock(m_mutex);
      int best_kf = -1;
      for (const auto& kf : m_raw_keyframes)
      {
        if (kf.frame < item.frame && kf.frame > best_kf)
          best_kf = kf.frame;
      }
      if (best_kf >= 0)
      {
        for (const auto& kf : m_raw_keyframes)
        {
          if (kf.frame == best_kf)
          {
            base_frame = best_kf;
            base = kf.image;
            break;
          }
        }
      }
    }

    const u64 raw_hash = HashImage(item.image);
    if (!m_worker_cctx)
      m_worker_cctx.reset(ZSTD_createCCtx());
    std::vector<u8> compressed;
    const bool ok = CompressImage(m_worker_cctx.get(), item.image, base.get(), &compressed);

    u64 disk_offset = 0;
    u32 disk_size = 0;
    if (std::lock_guard disk_lock(m_disk_mutex); ok && EnsureDiskFileOpen())
    {
      File::IOFile file(m_cache_path, "ab");
      if (file.IsOpen())
      {
        const u64 cur_size = file.GetSize();
        const u32 rec_len = static_cast<u32>(kCheckpointMetaSize + compressed.size());
        if (cur_size + 5 + rec_len <= m_disk_budget)
        {
          u8 header[5 + kCheckpointMetaSize]{};
          header[0] = kRecordCheckpoint;
          PutU32(header + 1, rec_len);
          PutU32(header + 5 + 0, static_cast<u32>(item.frame));
          PutU32(header + 5 + 4, static_cast<u32>(base_frame));
          PutU32(header + 5 + 8, static_cast<u32>(item.image.state.size()));
          PutU32(header + 5 + 12, static_cast<u32>(item.image.mem1.size()));
          PutU32(header + 5 + 16, static_cast<u32>(item.image.mem2.size()));
          PutU32(header + 5 + 20, static_cast<u32>(item.image.l1_cache.size()));
          PutU64(header + 5 + 24, raw_hash);
          if (file.WriteBytes(header, sizeof(header)) &&
              file.WriteBytes(compressed.data(), compressed.size()) && file.Flush())
          {
            disk_offset = cur_size + 5 + kCheckpointMetaSize;
            disk_size = static_cast<u32>(compressed.size());
          }
        }
      }
    }

    {
      std::lock_guard lock(m_mutex);
      if (ok)
      {
        Entry e;
        e.frame = item.frame;
        e.base_frame = base_frame;
        e.state_size = static_cast<u32>(item.image.state.size());
        e.mem1_size = static_cast<u32>(item.image.mem1.size());
        e.mem2_size = static_cast<u32>(item.image.mem2.size());
        e.l1_size = static_cast<u32>(item.image.l1_cache.size());
        e.raw_hash = raw_hash;
        e.disk_offset = disk_offset;
        e.disk_size = disk_size;
        e.last_used = ++m_use_clock;
        m_ram_bytes += compressed.size();
        e.compressed = std::move(compressed);
        m_entries[item.frame] = std::move(e);
        m_max_cached_frame = std::max(m_max_cached_frame, item.frame);
        if (base_frame < 0)
        {
          RememberRawKeyframeLocked(
              item.frame, std::make_shared<const Rollback::MachineImage>(std::move(item.image)));
        }
        EvictRamLocked();
      }
      auto qit = m_queued_frames.find(item.frame);
      if (qit != m_queued_frames.end())
      {
        if (--qit->second <= 0)
          m_queued_frames.erase(qit);
      }
    }
    m_done_cv.notify_all();
  }
}

ReplayCache::StepSection ReplayCache::DiffStepSection(const std::vector<u8>& image,
                                                      const std::vector<u8>& anchor, bool can_shift)
{
  StepSection section;
  section.size = image.size();
  const s32 tail_shift =
      static_cast<s32>(static_cast<s64>(anchor.size()) - static_cast<s64>(image.size()));
  s32 shift = 0;
  int failed_searches = 0;
  for (size_t offset = 0; offset < image.size(); offset += kStepPageSize)
  {
    const std::span<const u8> page(image.data() + offset,
                                   std::min(kStepPageSize, image.size() - offset));
    const s64 pos = static_cast<s64>(offset);
    bool dirty = !MatchesAnchor(page, anchor, pos + shift);
    if (dirty && can_shift)
    {
      std::optional<s32> found;
      if (MatchesAnchor(page, anchor, pos))
        found = 0;
      else if (MatchesAnchor(page, anchor, pos + tail_shift))
        found = tail_shift;
      else if (failed_searches < kMaxFailedShiftSearches)
        found = FindShift(page, anchor, offset);

      if (found.has_value())
      {
        shift = *found;
        dirty = false;
        failed_searches = 0;
      }
      else
      {
        ++failed_searches;
      }
    }
    if (section.runs.empty() || section.runs.back().shift != shift ||
        section.runs.back().dirty != dirty)
    {
      section.runs.push_back({0, shift, dirty});
    }
    ++section.runs.back().pages;
  }
  return section;
}

void ReplayCache::StoreStepFrame(int frame, const Rollback::MachineImage& image)
{
  std::lock_guard lock(m_step_mutex);
  if (m_step_anchor_frame < 0 || std::abs(frame - m_step_anchor_frame) > 120)
  {
    m_step_anchor_frame = frame;
    m_step_anchor = image;
    m_step_entries.clear();
  }
  for (const auto& e : m_step_entries)
  {
    if (e.frame == frame)
      return;
  }

  StepEntry entry;
  entry.frame = frame;
  const auto sections = Sections(image);
  const auto anchors = Sections(std::as_const(m_step_anchor));
  u64 dirty_bytes = 0;
  // Calls `fn(section, offset, size, shift)` for every dirty page.
  const auto for_each_dirty_page = [&](const auto& fn) {
    for (size_t s = 0; s < sections.size(); ++s)
    {
      size_t offset = 0;
      for (const StepRun& run : entry.sections[s].runs)
      {
        const size_t end =
            std::min(offset + size_t{run.pages} * kStepPageSize, sections[s]->size());
        for (; run.dirty && offset < end; offset += kStepPageSize)
          fn(s, offset, std::min(kStepPageSize, end - offset), run.shift);
        offset = end;
      }
    }
  };
  // Only the savestate has variable-length parts that move what follows them. RAM stays put.
  for (size_t s = 0; s < sections.size(); ++s)
    entry.sections[s] = DiffStepSection(*sections[s], *anchors[s], s == 0);
  for_each_dirty_page([&](size_t, size_t, size_t size, s32) { dirty_bytes += size; });

  if (dirty_bytes > 0)
  {
    if (!m_step_cctx)
      m_step_cctx.reset(ZSTD_createCCtx());
    ZstdWriter writer(m_step_cctx.get(), dirty_bytes, &entry.compressed);
    std::array<u8, kStepPageSize> page;
    for_each_dirty_page([&](size_t s, size_t offset, size_t size, s32 shift) {
      const auto ref = AnchorFrom(*anchors[s], static_cast<s64>(offset) + shift);
      XorSection(page.data(), sections[s]->data() + offset, size, ref.data(), ref.size());
      writer.Write(page.data(), size);
    });
    if (!writer.Finish())
      return;
  }
  m_step_entries.push_back(std::move(entry));
  while (m_step_entries.size() > kMaxStepFrames)
    m_step_entries.pop_front();
}

bool ReplayCache::HasStepFrame(int frame) const
{
  std::lock_guard lock(m_step_mutex);
  for (const auto& e : m_step_entries)
  {
    if (e.frame == frame)
      return true;
  }
  return false;
}

bool ReplayCache::LoadStepFrame(int frame, Rollback::MachineImage* out) const
{
  std::lock_guard lock(m_step_mutex);
  const auto it = std::ranges::find(m_step_entries, frame, &StepEntry::frame);
  if (it == m_step_entries.end())
    return false;

  if (!m_step_dctx)
    m_step_dctx.reset(ZSTD_createDCtx());
  ZstdReader reader(m_step_dctx.get(), it->compressed);
  const auto anchors = Sections(m_step_anchor);
  const auto outs = Sections(*out);
  std::array<u8, kStepPageSize> diff;
  std::array<u8, kStepPageSize> page;
  for (size_t s = 0; s < outs.size(); ++s)
  {
    const StepSection& section = it->sections[s];
    std::vector<u8>& dst = *outs[s];
    // Append instead of resizing first, which would clear the whole section to write it again.
    dst.clear();
    dst.reserve(section.size);
    for (const StepRun& run : section.runs)
    {
      const size_t end = std::min(dst.size() + size_t{run.pages} * kStepPageSize, section.size);
      if (!run.dirty)
      {
        const auto ref = AnchorFrom(*anchors[s], static_cast<s64>(dst.size()) + run.shift);
        dst.insert(dst.end(), ref.begin(), ref.begin() + (end - dst.size()));
        continue;
      }
      while (dst.size() < end)
      {
        const size_t size = std::min(kStepPageSize, end - dst.size());
        if (!reader.Read(diff.data(), size))
          return false;
        const auto ref = AnchorFrom(*anchors[s], static_cast<s64>(dst.size()) + run.shift);
        XorSection(page.data(), diff.data(), size, ref.data(), ref.size());
        dst.insert(dst.end(), page.begin(), page.begin() + size);
      }
    }
  }
  return it->compressed.empty() || reader.Finish();
}

void ReplayCache::ClearStepFrames()
{
  std::lock_guard lock(m_step_mutex);
  m_step_anchor_frame = -1;
  m_step_anchor = {};
  m_step_entries.clear();
  m_step_cctx.reset();
  m_step_dctx.reset();
}
}  // namespace Rollback::LinkReplay
