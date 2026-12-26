// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Common/CommonTypes.h"
#include "Core/Rollback/PodraceReplay.h"
#include "Core/Rollback/Rollback.h"

struct ZSTD_CCtx_s;
struct ZSTD_DCtx_s;

namespace Rollback::LinkReplay
{
// Bidirectional checkpoint cache and local disk cache for GameCube replay seeking.
//
// Checkpoints are stored in two tiers:
//   - Keyframes (standalone zstd-1 compressed MachineImage) roughly every 60 s.
//   - Delta checkpoints (per-section XOR against the nearest preceding keyframe, then zstd-1)
//     every 10 s and on level transitions.
//
// Compression and disk persistence run on a single background worker thread so emulation never
// stalls. Only states created locally on this machine are ever written to or read from the disk
// cache; it is invalidated automatically whenever the replay file or build/settings stamp changes.
class ReplayCache
{
public:
  static constexpr size_t kDefaultRamBudget = 512ull << 20;   // 512 MiB
  static constexpr size_t kDefaultDiskBudget = 2ull << 30;    // 2 GiB
  static constexpr size_t kMaxStepFrames = 24;

  ReplayCache() = default;
  ~ReplayCache();

  ReplayCache(const ReplayCache&) = delete;
  ReplayCache& operator=(const ReplayCache&) = delete;

  // Initializes the cache for `replay_path`. If `cache_dir` is non-empty, loads any existing
  // compatible local `.seekcache` file (indexing disk offsets without reading blobs into RAM) and
  // starts persisting new checkpoints/markers there.
  void Init(const std::string& replay_path, const std::string& cache_dir, u64 compat_hash,
            size_t ram_budget = kDefaultRamBudget, size_t disk_budget = kDefaultDiskBudget);

  // Flushes pending work, closes the disk cache file, and joins the worker thread.
  void Close();

  // Queues `image` at `frame` for background compression and persistence.
  // If `is_keyframe` is false and the worker queue is already saturated during fast-forward,
  // the delta may be skipped so emulation never stalls.
  void StoreAsync(int frame, Rollback::MachineImage image, bool is_keyframe);

  // Stores a marker in memory and persists it to the local disk cache.
  void StoreMarker(const PodraceReplay::Marker& marker);

  // Returns all markers loaded from the disk cache or stored in this session.
  std::vector<PodraceReplay::Marker> Markers() const;

  // True if a checkpoint at `frame` is already stored or queued.
  bool Has(int frame) const;

  // True if any checkpoint exists within `distance` frames of `frame`.
  bool HasNear(int frame, int distance) const;

  // Largest cached checkpoint frame <= `target_frame`, or nullopt if none.
  std::optional<int> NearestCheckpoint(int target_frame) const;

  // Restores the checkpoint at `frame` into `out` (blocking briefly if it is still being
  // compressed by the worker thread). Returns false if missing or damaged.
  bool Load(int frame, Rollback::MachineImage* out);

  // Synchronous tiny ring of recent frames for instant single-frame reverse stepping while paused.
  // Each frame keeps only the 4 KiB pages that differ from the ring's anchor frame. `out` may hold
  // an earlier image: its buffers are reused.
  void StoreStepFrame(int frame, const Rollback::MachineImage& image);
  bool LoadStepFrame(int frame, Rollback::MachineImage* out) const;
  bool HasStepFrame(int frame) const;
  void ClearStepFrames();

  // Highest checkpoint frame currently available (for UI cached-range highlight), or -1.
  int MaxCachedFrame() const;
  // Total number of indexed checkpoints (RAM + disk).
  size_t CheckpointCount() const;
  // Current compressed bytes held in RAM (excluding raw keyframe LRU).
  size_t RamBytes() const;

  // Computes a fast identity hash of a replay file (size + head + tail) for cache keying.
  static u64 HashReplayFile(const std::string& path, u64* out_size = nullptr);

private:
  struct Entry
  {
    int frame = -1;
    int base_frame = -1;  // -1 if standalone keyframe
    u32 state_size = 0;
    u32 mem1_size = 0;
    u32 mem2_size = 0;
    u32 l1_size = 0;
    u64 raw_hash = 0;
    std::vector<u8> compressed;  // Empty if evicted from RAM (backed by disk_offset)
    u64 disk_offset = 0;         // Byte offset of compressed payload in cache file (0 = not on disk)
    u32 disk_size = 0;
    u64 last_used = 0;
  };

  struct RawKeyframe
  {
    int frame = -1;
    std::shared_ptr<const Rollback::MachineImage> image;
    u64 last_used = 0;
  };

  struct WorkItem
  {
    enum class Kind
    {
      Checkpoint,
      Marker,
      Stop,
    };
    Kind kind = Kind::Checkpoint;
    int frame = -1;
    bool is_keyframe = false;
    Rollback::MachineImage image;
    PodraceReplay::Marker marker{};
  };

  // Consecutive pages of a section, rebuilt from the anchor's bytes `shift` further on.
  struct StepRun
  {
    u32 pages = 0;
    s32 shift = 0;
    bool dirty = false;  // XOR'd with the next bytes of StepEntry::compressed
  };

  struct StepSection
  {
    size_t size = 0;
    std::vector<StepRun> runs;
  };

  struct StepEntry
  {
    int frame = -1;
    std::array<StepSection, 4> sections;  // state, mem1, mem2, l1_cache
    std::vector<u8> compressed;           // The dirty pages; empty if there are none
  };

  struct ZstdDeleter
  {
    void operator()(ZSTD_CCtx_s* ctx) const;
    void operator()(ZSTD_DCtx_s* ctx) const;
  };
  using CompressContext = std::unique_ptr<ZSTD_CCtx_s, ZstdDeleter>;
  using DecompressContext = std::unique_ptr<ZSTD_DCtx_s, ZstdDeleter>;

  void WorkerLoop();
  void LoadExistingCacheFile();
  void PruneCacheDirectory() const;
  bool EnsureDiskFileOpen();
  void EvictRamLocked();
  bool DecompressEntryLocked(Entry& entry, const Rollback::MachineImage* base,
                             Rollback::MachineImage* out);
  std::shared_ptr<const Rollback::MachineImage> LoadRawKeyframeLocked(int frame);
  void RememberRawKeyframeLocked(int frame, std::shared_ptr<const Rollback::MachineImage> image);
  bool ReadBlobFromDisk(u64 offset, u32 size, std::vector<u8>* out);

  static StepSection DiffStepSection(const std::vector<u8>& image, const std::vector<u8>& anchor,
                                     bool can_shift);
  static u64 HashImage(const Rollback::MachineImage& image);

  std::string m_cache_dir;
  std::string m_cache_path;
  u64 m_compat_hash = 0;
  u64 m_replay_hash = 0;
  u64 m_replay_size = 0;
  size_t m_ram_budget = kDefaultRamBudget;
  size_t m_disk_budget = kDefaultDiskBudget;
  bool m_disk_enabled = false;
  bool m_disk_header_written = false;
  // Held while the cache file is open. Windows can't open it for reading during an append.
  // Taken after m_mutex when both are needed.
  std::mutex m_disk_mutex;

  mutable std::mutex m_mutex;
  std::condition_variable m_cv;
  std::condition_variable m_done_cv;
  std::deque<WorkItem> m_queue;
  std::map<int, Entry> m_entries;
  std::map<int, int> m_queued_frames;  // frame -> refcount currently in queue
  std::vector<RawKeyframe> m_raw_keyframes;
  std::vector<PodraceReplay::Marker> m_markers;
  size_t m_ram_bytes = 0;
  u64 m_use_clock = 0;
  int m_max_cached_frame = -1;
  bool m_running = false;
  std::thread m_worker;
  CompressContext m_worker_cctx;  // Worker thread only
  DecompressContext m_load_dctx;  // Guarded by m_mutex

  // Step-back ring (CPU thread only; guarded by m_step_mutex for cleanliness).
  mutable std::mutex m_step_mutex;
  int m_step_anchor_frame = -1;
  Rollback::MachineImage m_step_anchor;
  std::deque<StepEntry> m_step_entries;
  CompressContext m_step_cctx;
  mutable DecompressContext m_step_dctx;
};
}  // namespace Rollback::LinkReplay
