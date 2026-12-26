// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Common/CommonTypes.h"

namespace DiscIO
{
class Volume;
}

// Finds the parts of a RAM image that are byte-for-byte copies of the game disc, so a replay's
// starting state can store "these bytes come from the disc at offset X" instead of the bytes.
// Most of a GameCube game's ARAM (sound banks) and much of MEM1 is data read straight off the
// disc and, already compressed, barely shrinks with zstd.
//
// The index holds content-defined anchors: a 32-byte window's rolling hash at 4-byte-aligned disc
// offsets (disc reads start 4-byte aligned), keeping about 1 in 256. A RAM image is hashed at every
// byte, so a copy at any alignment hits an anchor every ~1 KiB; each hit is checked and extended
// against the real disc bytes, so a stale or wrong index can only miss, never corrupt.
namespace Rollback::DiscRefs
{
// The disc the emulator booted (Boot.cpp), so the replay writer and reader can open their own copy.
void SetBootDisc(const std::string& path);
std::string BootDisc();

struct Ref
{
  u64 image_offset = 0;
  u64 disc_offset = 0;
  u32 length = 0;
};

class Index
{
public:
  ~Index();

  // Loads the cached index for the disc at `path`, or builds (and caches) it by reading the whole
  // disc. Slow the first time (seconds); call it off the emulation thread. Null on failure.
  static std::unique_ptr<Index> Open(const std::string& path);

  // Disc copies at least `min_length` bytes long inside `data`; their offsets are relative to
  // `data` plus `base`.
  std::vector<Ref> Find(const u8* data, size_t size, u64 base, u32 min_length = 64) const;

  const std::string& DiscId() const { return m_disc_id; }

private:
  Index() = default;
  bool ReadDisc(u64 offset, size_t length, u8* out) const;

  struct Anchor
  {
    u64 key;
    u32 offset_div4;
    bool operator<(const Anchor& other) const
    {
      return key != other.key ? key < other.key : offset_div4 < other.offset_div4;
    }
  };

  std::unique_ptr<DiscIO::Volume> m_volume;
  std::string m_disc_id;
  u64 m_disc_size = 0;
  std::vector<Anchor> m_anchors;
  mutable std::mutex m_read_mutex;
};

// The disc's id as the replay stores it ("GL5E4F rev 0, <size> bytes").
std::string DiscIdOf(const DiscIO::Volume& volume);

// Fills each ref's bytes in `image` from the disc at `disc_path`. False if the disc can't be read.
bool Restore(const std::string& disc_path, const std::vector<Ref>& refs, u8* image,
             size_t image_size);
}  // namespace Rollback::DiscRefs
