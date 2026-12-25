// SPDX-License-Identifier: GPL-2.0-or-later

#include "Core/Rollback/PodraceReplay.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <limits>
#include <vector>

#include <fmt/format.h>
#include <xxh3.h>
#include <zstd.h>

#include "Common/FileUtil.h"
#include "Common/Logging/Log.h"
#include "Common/StringUtil.h"
#include "Common/Swap.h"
#include "Core/HW/Memmap.h"
#include "Core/Orca/Games/Lsw1/Nameplates.h"
#include "Core/Orca/Profile.h"
#include "Core/System.h"
#include "VideoCommon/Fifo.h"

namespace Rollback::PodraceReplay
{
namespace
{
constexpr size_t kHeaderSize = 8;
constexpr size_t kChunkHeaderSize = 5;
constexpr size_t kFramesPrefixSize = 8;
constexpr size_t kStatePrefixSize = 16;
constexpr size_t kPadBytes = sizeof(Orca::Net::Pad);
constexpr char kFooterMagic[4] = {'E', 'N', 'D', 'R'};
constexpr int kZstdLevel = 3;
// MEM1 (24 MiB) + ARAM (16 MiB) + FakeVMEM (32 MiB) + device state is well under 256 MiB.
constexpr size_t kMaxStateRawBytes = 256ull << 20;

// Set to 1 only by choosing New Game on the title menu, cleared once the intro finishes
// (ellierocks767/autosplitters, lsw1).
constexpr u32 kLsw1NewGameAddress = 0x80409118;
// The level-table index being played, the one loading (-1 when none), and pause flag.
constexpr u32 kLsw1LevelAddress = 0x804093AC;
constexpr u32 kLsw1PendingLevelAddress = 0x804093B0;
constexpr u32 kLsw1PausedAddress = 0x8040912C;
// Level indices from here up are the Diner and the title screen, not story progress.
constexpr s32 kLsw1FirstHubLevel = 123;

void AppendU16(std::vector<u8>& out, u16 value)
{
  out.push_back(static_cast<u8>(value & 0xff));
  out.push_back(static_cast<u8>((value >> 8) & 0xff));
}

void AppendU32(std::vector<u8>& out, u32 value)
{
  out.push_back(static_cast<u8>(value & 0xff));
  out.push_back(static_cast<u8>((value >> 8) & 0xff));
  out.push_back(static_cast<u8>((value >> 16) & 0xff));
  out.push_back(static_cast<u8>((value >> 24) & 0xff));
}

void AppendU64(std::vector<u8>& out, u64 value)
{
  for (int i = 0; i < 8; ++i)
    out.push_back(static_cast<u8>((value >> (i * 8)) & 0xff));
}

u16 ReadU16(const u8* data)
{
  return static_cast<u16>(data[0]) | (static_cast<u16>(data[1]) << 8);
}

u32 ReadU32(const u8* data)
{
  return static_cast<u32>(data[0]) | (static_cast<u32>(data[1]) << 8) |
         (static_cast<u32>(data[2]) << 16) | (static_cast<u32>(data[3]) << 24);
}

u64 ReadU64(const u8* data)
{
  u64 value = 0;
  for (int i = 0; i < 8; ++i)
    value |= static_cast<u64>(data[i]) << (i * 8);
  return value;
}

bool HasMagic(const std::string& path)
{
  File::IOFile probe(path, "rb");
  if (!probe.IsOpen())
    return false;
  u8 magic[4]{};
  return probe.ReadBytes(magic, sizeof(magic)) && std::memcmp(magic, kMagic, 4) == 0;
}

bool HasPodraceExtension(const std::string& path)
{
  constexpr std::string_view ext = ".podrace";
  return path.size() >= ext.size() &&
         std::string_view(path).substr(path.size() - ext.size()) == ext;
}

bool HasActiveUpperPorts(const std::vector<Orca::Net::Pads>& frames)
{
  for (const auto& pads : frames)
  {
    if (pads[2] != Orca::Net::UNPLUGGED_PAD || pads[3] != Orca::Net::UNPLUGGED_PAD)
      return true;
  }
  return false;
}

bool WriteRawChunk(File::IOFile& file, u8 tag, const void* payload, size_t len)
{
  if (len > std::numeric_limits<u32>::max())
    return false;
  u8 header[kChunkHeaderSize];
  header[0] = tag;
  const u32 len32 = static_cast<u32>(len);
  header[1] = static_cast<u8>(len32 & 0xff);
  header[2] = static_cast<u8>((len32 >> 8) & 0xff);
  header[3] = static_cast<u8>((len32 >> 16) & 0xff);
  header[4] = static_cast<u8>((len32 >> 24) & 0xff);
  return file.WriteBytes(header, sizeof(header)) && (len == 0 || file.WriteBytes(payload, len));
}

bool KnownVersion(u16 version)
{
  return version == kVersion || version == kDiscStateVersion;
}

bool WriteHeader(File::IOFile& file, u16 version = kVersion)
{
  std::vector<u8> header;
  header.reserve(kHeaderSize);
  header.insert(header.end(), kMagic, kMagic + 4);
  AppendU16(header, version);
  AppendU16(header, 0);
  return file.WriteBytes(header.data(), header.size());
}

// Reads the initial META and CODES chunks from a launcher-created PODR v2 file.
void ReadHeaderMetadata(const std::string& path, std::string* meta_json, std::vector<u8>* codes)
{
  meta_json->clear();
  codes->clear();
  File::IOFile file(path, "rb");
  if (!file.IsOpen())
    return;
  const u64 file_size = file.GetSize();
  if (file_size < kHeaderSize)
    return;
  u8 header[kHeaderSize]{};
  if (!file.ReadBytes(header, sizeof(header)) || std::memcmp(header, kMagic, 4) != 0 ||
      !KnownVersion(ReadU16(header + 4)))
  {
    return;
  }
  u64 pos = kHeaderSize;
  while (pos + kChunkHeaderSize <= file_size)
  {
    u8 ch[kChunkHeaderSize]{};
    if (!file.ReadBytes(ch, sizeof(ch)))
      break;
    const u8 tag = ch[0];
    const u32 len = ReadU32(ch + 1);
    pos += kChunkHeaderSize;
    if (len > file_size - pos)
      break;
    if (tag == kTagMeta)
    {
      meta_json->resize(len);
      if (len > 0 && !file.ReadBytes(meta_json->data(), len))
        meta_json->clear();
      pos += len;
    }
    else if (tag == kTagCodes)
    {
      codes->resize(len);
      if (len > 0 && !file.ReadBytes(codes->data(), len))
        codes->clear();
      pos += len;
    }
    else
    {
      break;
    }
  }
}

// Updates `"started":<digits>` in compact JSON metadata without floating-point formatting.
std::string WithStartedTimestamp(const std::string& meta_json, u64 started_unix)
{
  if (meta_json.empty())
    return fmt::format("{{\"started\":{}}}", started_unix);
  const std::string key = "\"started\"";
  const size_t key_pos = meta_json.find(key);
  if (key_pos == std::string::npos)
    return meta_json;
  size_t colon = meta_json.find(':', key_pos + key.size());
  if (colon == std::string::npos)
    return meta_json;
  size_t val_start = colon + 1;
  while (val_start < meta_json.size() &&
         (meta_json[val_start] == ' ' || meta_json[val_start] == '\t'))
  {
    ++val_start;
  }
  size_t val_end = val_start;
  while (val_end < meta_json.size() && meta_json[val_end] >= '0' && meta_json[val_end] <= '9')
    ++val_end;
  if (val_end == val_start)
    return meta_json;
  return meta_json.substr(0, val_start) + fmt::format("{}", started_unix) +
         meta_json.substr(val_end);
}

// Howard Hinnant's civil_from_days: matches Launcher/podrace/src/replays.rs::civil.
std::string FormatUtcFilenameBase(u64 secs)
{
  const s64 days = static_cast<s64>(secs / 86'400);
  const u64 rem = secs % 86'400;
  const s64 z = days + 719'468;
  const s64 era = (z >= 0 ? z : z - 146'096) / 146'097;
  const u64 doe = static_cast<u64>(z - era * 146'097);
  const u64 yoe = (doe - doe / 1460 + doe / 36'524 - doe / 146'096) / 365;
  const s64 y_raw = static_cast<s64>(yoe) + era * 400;
  const u64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const u64 mp = (5 * doy + 2) / 153;
  const u32 d = static_cast<u32>(doy - (153 * mp + 2) / 5 + 1);
  const u32 m = static_cast<u32>(mp < 10 ? mp + 3 : mp - 9);
  const s64 y = y_raw + (m <= 2 ? 1 : 0);
  const u32 h = static_cast<u32>(rem / 3600);
  const u32 mi = static_cast<u32>(rem / 60 % 60);
  const u32 s = static_cast<u32>(rem % 60);
  return fmt::format("{:04}-{:02}-{:02}_{:02}{:02}{:02}", y, m, d, h, mi, s);
}
}  // namespace

std::optional<u32> ReadLsw1NewGameFlag(Core::System& system)
{
  const Orca::Profile* profile = Orca::ActiveProfile();
  if (!profile || profile->game_id != Orca::UX::Lsw1::GAME_ID)
    return std::nullopt;
  const std::span<u8> span = system.GetMemory().GetSpanForAddress(kLsw1NewGameAddress);
  if (span.size() < 4)
    return std::nullopt;
  u32 be = 0;
  std::memcpy(&be, span.data(), sizeof(be));
  return Common::swap32(be);
}

std::optional<Lsw1Progress> ReadLsw1Progress(Core::System& system)
{
  const Orca::Profile* profile = Orca::ActiveProfile();
  if (!profile || profile->game_id != Orca::UX::Lsw1::GAME_ID)
    return std::nullopt;
  const auto read = [&](u32 address) -> std::optional<s32> {
    const std::span<u8> span = system.GetMemory().GetSpanForAddress(address);
    if (span.size() < 4)
      return std::nullopt;
    u32 be = 0;
    std::memcpy(&be, span.data(), sizeof(be));
    return static_cast<s32>(Common::swap32(be));
  };
  const auto level = read(kLsw1LevelAddress);
  const auto pending = read(kLsw1PendingLevelAddress);
  const auto paused = read(kLsw1PausedAddress);
  if (!level || !pending)
    return std::nullopt;
  return Lsw1Progress{*level, *pending, paused.value_or(0) != 0};
}

const char* Lsw1LevelName(s32 level)
{
  if (level >= 0 && level <= 6)
    return "Negotiations";
  if (level >= 7 && level <= 13)
    return "Invasion of Naboo";
  if (level >= 14 && level <= 22)
    return "Escape from Naboo";
  if (level >= 23 && level <= 32)
    return "Mos Espa Podrace";
  if (level >= 33 && level <= 43)
    return "Retake Theed Palace";
  if (level >= 44 && level <= 50)
    return "Darth Maul";
  if (level == 51)
    return "Episode I Ending";
  if (level >= 52 && level <= 61)
    return "Discovery on Kamino";
  if (level >= 62 && level <= 71)
    return "Droid Factory";
  if (level >= 72 && level <= 75)
    return "Jedi Battle";
  if (level >= 76 && level <= 78)
    return "Gunship Cavalry";
  if (level >= 79 && level <= 83)
    return "Count Dooku";
  if (level == 84 || level == 85)
    return "Episode II Ending";
  if (level >= 86 && level <= 87)
    return "Battle over Coruscant";
  if (level >= 88 && level <= 97)
    return "Chancellor in Peril";
  if (level >= 98 && level <= 99)
    return "General Grievous";
  if (level >= 100 && level <= 104)
    return "Defense of Kashyyyk";
  if (level >= 105 && level <= 110)
    return "Ruin of the Jedi";
  if (level >= 111 && level <= 115)
    return "Darth Vader";
  if (level >= 116 && level <= 118)
    return "Episode III Ending";
  if (level >= 119 && level <= 122)
    return "Bonus";
  if (level == 123)
    return "Dexter's Diner";
  if (level == 124)
    return "Title";
  if (level == 125)
    return "Credits";
  return nullptr;
}

bool CaptureState(Core::System& system, Rollback::MachineImage* image)
{
  if (system.IsDualCoreMode())
    system.GetFifo().SyncGPU(Fifo::SyncGPUReason::Other, true);
  return Rollback::SnapshotRing::Capture(system, image, false);
}

u64 NowUnix()
{
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now).count();
  return secs > 0 ? static_cast<u64>(secs) : 0;
}

Writer::~Writer()
{
  Close();
}

bool Writer::Open(const std::string& path)
{
  Close();
  const bool has_header = HasMagic(path);
  m_text_mode = !has_header && !HasPodraceExtension(path);
  if (has_header)
  {
    ReadHeaderMetadata(path, &m_meta_json, &m_codes);
  }
  else if (!m_text_mode)
  {
    m_meta_json.clear();
    m_codes.clear();
    File::IOFile init(path, "wb");
    if (!init.IsOpen() || !WriteHeader(init) || !init.Flush())
      return false;
  }
  else
  {
    m_meta_json.clear();
    m_codes.clear();
    File::IOFile init(path, "wb");
    if (!init.IsOpen())
      return false;
  }

  // Verify the file can be opened for append before starting the worker.
  {
    File::IOFile check(path, "ab");
    if (!check.IsOpen())
      return false;
  }

  const std::filesystem::path fs_path = StringToPath(path);
  m_dir = fs_path.has_parent_path() ? PathToString(fs_path.parent_path()) : ".";
  m_current_path = path;
  m_used_paths.clear();
  m_used_paths.insert(path);
  m_recorded = 0;
  m_block_start = 0;
  m_block.clear();
  m_block_checksums.clear();
  m_progress_started = false;
  m_progress_moved = false;
  m_progress_start_level = -1;
  m_furthest_level = -1;
  m_starts_at_new_game = false;
  m_marker_last_level = -1;
  m_marker_loading = false;
  m_marker_paused = false;
  m_pending_markers.clear();
  m_worker_ok = true;
  m_open = true;
  // The worker starts on this path. Split() moves m_current_path on, possibly before the worker
  // runs, so the worker mustn't read it.
  m_worker = std::thread([this, path] { WorkerLoop(path); });
  if (!m_text_mode)
    StartDiscIndex();
  return true;
}

void Writer::StartDiscIndex()
{
  if (m_disc_index.valid())
    return;
  const std::string disc = DiscRefs::BootDisc();
  if (disc.empty())
    return;
  m_disc_index = std::async(std::launch::async, [disc] {
                   return std::shared_ptr<const DiscRefs::Index>(DiscRefs::Index::Open(disc));
                 }).share();
}

void Writer::NoteProgress(const Lsw1Progress& progress)
{
  if (!m_open || m_text_mode)
    return;
  if (!m_progress_started)
  {
    m_progress_started = true;
    m_progress_start_level = progress.level;
  }
  if (progress.level != m_progress_start_level)
    m_progress_moved = true;
  if (m_progress_moved && progress.pending < 0 && progress.level >= 0 &&
      progress.level < kLsw1FirstHubLevel && progress.level > m_furthest_level)
  {
    m_furthest_level = progress.level;
    EnqueueProgress();
  }

  const u32 frame = static_cast<u32>(m_recorded);
  if (progress.level >= 0 && progress.level != m_marker_last_level)
  {
    m_marker_last_level = progress.level;
    m_pending_markers.push_back(Marker{frame, kMarkerLevel, 0, progress.level});
  }
  const bool loading = progress.pending >= 0;
  if (loading != m_marker_loading)
  {
    m_marker_loading = loading;
    if (loading)
      m_pending_markers.push_back(Marker{frame, kMarkerLoad, 1, progress.pending});
  }
  if (progress.paused != m_marker_paused)
  {
    m_marker_paused = progress.paused;
    if (progress.paused)
      m_pending_markers.push_back(Marker{frame, kMarkerPause, 1, 0});
  }
}

void Writer::EnqueueMarkers()
{
  if (m_pending_markers.empty() || m_text_mode)
    return;
  Op op;
  op.kind = Op::Kind::Markers;
  op.markers = std::move(m_pending_markers);
  m_pending_markers.clear();
  {
    std::lock_guard lock(m_mutex);
    m_queue.push_back(std::move(op));
  }
  m_cv.notify_one();
}

void Writer::NoteNewGame()
{
  if (!m_open || m_text_mode || m_starts_at_new_game)
    return;
  m_starts_at_new_game = true;
  EnqueueProgress();
}

void Writer::EnqueueProgress()
{
  // Frames before this point belong in the file first.
  EnqueueBlock();
  Op op;
  op.kind = Op::Kind::Progress;
  op.progress.push_back(m_starts_at_new_game ? 1 : 0);
  AppendU32(op.progress, static_cast<u32>(m_furthest_level));
  {
    std::lock_guard lock(m_mutex);
    m_queue.push_back(std::move(op));
  }
  m_cv.notify_one();
}

bool Writer::WriteFrame(int frame, const Orca::Net::Pads& pads, u64 checksum)
{
  if (!m_open || frame != m_recorded)
    return false;
  {
    std::lock_guard lock(m_mutex);
    if (!m_worker_ok)
    {
      m_open = false;
      return false;
    }
  }
  if (m_block.empty())
    m_block_start = frame;
  const u16 offset = static_cast<u16>(m_block.size());
  m_block.push_back(pads);
  if (checksum != 0)
    m_block_checksums.emplace_back(offset, checksum);
  ++m_recorded;
  if (static_cast<int>(m_block.size()) >= kBlockFrames)
  {
    EnqueueBlock();
    EnqueueMarkers();
  }
  return true;
}

void Writer::EnqueueBlock()
{
  if (m_block.empty())
    return;
  Op op;
  op.kind = Op::Kind::Frames;
  op.frames.first_frame = m_block_start;
  op.frames.pads = std::move(m_block);
  op.frames.checksums = std::move(m_block_checksums);
  m_block.clear();
  m_block_checksums.clear();
  {
    std::lock_guard lock(m_mutex);
    m_queue.push_back(std::move(op));
  }
  m_cv.notify_one();
}

std::string Writer::NextSplitPath(u64 started_unix) const
{
  const std::filesystem::path dir = StringToPath(m_dir);
  const std::string base = FormatUtcFilenameBase(started_unix);
  auto taken = [&](const std::string& stem, const std::string& file_path) {
    return m_used_paths.contains(file_path) || File::Exists(file_path) ||
           File::Exists(PathToString(dir / StringToPath(stem)));
  };
  std::string candidate = PathToString(dir / StringToPath(base + ".podrace"));
  if (!taken(base, candidate))
    return candidate;
  for (int n = 2;; ++n)
  {
    const std::string suffixed = fmt::format("{}-{}", base, n);
    candidate = PathToString(dir / StringToPath(suffixed + ".podrace"));
    if (!taken(suffixed, candidate))
      return candidate;
  }
}

std::string Writer::Split(u64 started_unix, Rollback::MachineImage state)
{
  if (!m_open || m_text_mode)
    return {};
  EnqueueBlock();
  EnqueueMarkers();
  std::string next_path = NextSplitPath(started_unix);
  Op op;
  op.kind = Op::Kind::Split;
  op.split.next_path = next_path;
  op.split.meta_json = WithStartedTimestamp(m_meta_json, started_unix);
  op.split.codes = m_codes;
  op.split.state = std::move(state);
  StartDiscIndex();
  op.split.disc_index = m_disc_index;
  {
    std::lock_guard lock(m_mutex);
    if (!m_worker_ok)
    {
      m_open = false;
      return {};
    }
    m_queue.push_back(std::move(op));
  }
  m_cv.notify_one();
  m_current_path = next_path;
  m_used_paths.insert(next_path);
  m_recorded = 0;
  m_block_start = 0;
  m_progress_started = false;
  m_progress_moved = false;
  m_progress_start_level = -1;
  m_furthest_level = -1;
  m_starts_at_new_game = true;
  m_marker_last_level = -1;
  m_marker_loading = false;
  m_marker_paused = false;
  m_pending_markers.clear();
  EnqueueProgress();
  return next_path;
}

bool Writer::Close()
{
  if (!m_worker.joinable())
  {
    m_open = false;
    return true;
  }
  EnqueueBlock();
  EnqueueMarkers();
  {
    std::lock_guard lock(m_mutex);
    Op op;
    op.kind = Op::Kind::Close;
    m_queue.push_back(std::move(op));
  }
  m_cv.notify_one();
  m_worker.join();
  m_open = false;
  m_block.clear();
  m_block_checksums.clear();
  return m_worker_ok;
}

bool Writer::WriteFramesChunk(File::IOFile& file, const FrameBlock& block)
{
  if (!file.IsOpen() || block.pads.empty())
    return true;

  if (m_text_mode)
  {
    std::string out;
    size_t cs_idx = 0;
    for (size_t f = 0; f < block.pads.size(); ++f)
    {
      u64 checksum = 0;
      if (cs_idx < block.checksums.size() && block.checksums[cs_idx].first == f)
      {
        checksum = block.checksums[cs_idx].second;
        ++cs_idx;
      }
      out += Loopback::FormatRecordedFrame(block.first_frame + static_cast<int>(f), block.pads[f],
                                           checksum);
    }
    return file.WriteString(out) && file.Flush();
  }

  const size_t count = block.pads.size();
  const u8 ports = HasActiveUpperPorts(block.pads) ? 4 : 2;
  const size_t lanes = static_cast<size_t>(ports) * kPadBytes;
  const size_t raw_size = count * lanes + block.checksums.size() * 10;

  std::vector<u8> raw;
  raw.resize(count * lanes);
  // XOR-delta each frame against the previous frame in this block, then transpose by byte lane so
  // held buttons, idle sticks and unplugged ports form long runs of zeroes for zstd.
  std::vector<u8> prev(lanes, 0);
  std::vector<u8> xored(count * lanes);
  for (size_t f = 0; f < count; ++f)
  {
    for (u8 p = 0; p < ports; ++p)
    {
      for (size_t b = 0; b < kPadBytes; ++b)
      {
        const size_t lane = static_cast<size_t>(p) * kPadBytes + b;
        const u8 cur = block.pads[f][p][b];
        xored[f * lanes + lane] = cur ^ prev[lane];
        prev[lane] = cur;
      }
    }
  }
  for (size_t lane = 0; lane < lanes; ++lane)
  {
    for (size_t f = 0; f < count; ++f)
      raw[lane * count + f] = xored[f * lanes + lane];
  }
  raw.reserve(raw_size);
  for (const auto& [offset, checksum] : block.checksums)
  {
    AppendU16(raw, offset);
    AppendU64(raw, checksum);
  }

  const size_t bound = ZSTD_compressBound(raw.size());
  std::vector<u8> chunk(kChunkHeaderSize + kFramesPrefixSize + bound);
  const size_t compressed = ZSTD_compress(chunk.data() + kChunkHeaderSize + kFramesPrefixSize,
                                          bound, raw.data(), raw.size(), kZstdLevel);
  if (ZSTD_isError(compressed))
  {
    ERROR_LOG_FMT(ROLLBACK, "Replay: zstd compression failed: {}", ZSTD_getErrorName(compressed));
    return false;
  }

  const u32 payload_len = static_cast<u32>(kFramesPrefixSize + compressed);
  chunk.resize(kChunkHeaderSize + payload_len);
  chunk[0] = kTagFrames;
  chunk[1] = static_cast<u8>(payload_len & 0xff);
  chunk[2] = static_cast<u8>((payload_len >> 8) & 0xff);
  chunk[3] = static_cast<u8>((payload_len >> 16) & 0xff);
  chunk[4] = static_cast<u8>((payload_len >> 24) & 0xff);

  const u32 first = static_cast<u32>(block.first_frame);
  const u16 frame_count = static_cast<u16>(count);
  chunk[5] = static_cast<u8>(first & 0xff);
  chunk[6] = static_cast<u8>((first >> 8) & 0xff);
  chunk[7] = static_cast<u8>((first >> 16) & 0xff);
  chunk[8] = static_cast<u8>((first >> 24) & 0xff);
  chunk[9] = static_cast<u8>(frame_count & 0xff);
  chunk[10] = static_cast<u8>((frame_count >> 8) & 0xff);
  chunk[11] = ports;
  chunk[12] = static_cast<u8>(block.checksums.size());

  return file.WriteBytes(chunk.data(), chunk.size()) && file.Flush();
}

bool Writer::WriteStateChunk(File::IOFile& file, const Rollback::MachineImage& state)
{
  const size_t raw_size =
      state.state.size() + state.mem1.size() + state.mem2.size() + state.l1_cache.size();
  if (raw_size == 0 || raw_size > kMaxStateRawBytes)
    return false;

  std::vector<u8> raw;
  raw.reserve(raw_size);
  raw.insert(raw.end(), state.state.begin(), state.state.end());
  raw.insert(raw.end(), state.mem1.begin(), state.mem1.end());
  raw.insert(raw.end(), state.mem2.begin(), state.mem2.end());
  raw.insert(raw.end(), state.l1_cache.begin(), state.l1_cache.end());

  const size_t bound = ZSTD_compressBound(raw.size());
  std::vector<u8> chunk(kChunkHeaderSize + kStatePrefixSize + bound);
  const size_t compressed = ZSTD_compress(chunk.data() + kChunkHeaderSize + kStatePrefixSize, bound,
                                          raw.data(), raw.size(), kZstdLevel);
  if (ZSTD_isError(compressed))
  {
    ERROR_LOG_FMT(ROLLBACK, "Replay: zstd state compression failed: {}",
                  ZSTD_getErrorName(compressed));
    return false;
  }

  const u32 payload_len = static_cast<u32>(kStatePrefixSize + compressed);
  chunk.resize(kChunkHeaderSize + payload_len);
  chunk[0] = kTagState;
  chunk[1] = static_cast<u8>(payload_len & 0xff);
  chunk[2] = static_cast<u8>((payload_len >> 8) & 0xff);
  chunk[3] = static_cast<u8>((payload_len >> 16) & 0xff);
  chunk[4] = static_cast<u8>((payload_len >> 24) & 0xff);

  const auto put_u32 = [&](size_t at, size_t val) {
    const u32 v = static_cast<u32>(val);
    chunk[at] = static_cast<u8>(v & 0xff);
    chunk[at + 1] = static_cast<u8>((v >> 8) & 0xff);
    chunk[at + 2] = static_cast<u8>((v >> 16) & 0xff);
    chunk[at + 3] = static_cast<u8>((v >> 24) & 0xff);
  };
  put_u32(5, state.state.size());
  put_u32(9, state.mem1.size());
  put_u32(13, state.mem2.size());
  put_u32(17, state.l1_cache.size());

  return file.WriteBytes(chunk.data(), chunk.size()) && file.Flush();
}

bool Writer::WriteDiscStateChunk(File::IOFile& file, const Rollback::MachineImage& state,
                                 const DiscRefs::Index& index)
{
  const size_t raw_size =
      state.state.size() + state.mem1.size() + state.mem2.size() + state.l1_cache.size();
  if (raw_size == 0 || raw_size > kMaxStateRawBytes)
    return false;

  // Each part is searched on its own: disc data sits at the same alignment within MEM1 or ARAM
  // as on the disc, not within the concatenated image.
  std::vector<DiscRefs::Ref> refs;
  u64 base = 0;
  for (const std::vector<u8>* part : {&state.state, &state.mem1, &state.mem2, &state.l1_cache})
  {
    std::vector<DiscRefs::Ref> found = index.Find(part->data(), part->size(), base);
    refs.insert(refs.end(), found.begin(), found.end());
    base += part->size();
  }

  std::vector<u8> raw;
  raw.reserve(refs.size() * 20 + raw_size);
  for (const DiscRefs::Ref& ref : refs)
  {
    AppendU64(raw, ref.image_offset);
    AppendU64(raw, ref.disc_offset);
    AppendU32(raw, ref.length);
  }
  const size_t image_at = raw.size();
  raw.insert(raw.end(), state.state.begin(), state.state.end());
  raw.insert(raw.end(), state.mem1.begin(), state.mem1.end());
  raw.insert(raw.end(), state.mem2.begin(), state.mem2.end());
  raw.insert(raw.end(), state.l1_cache.begin(), state.l1_cache.end());
  const u64 image_hash = XXH3_64bits(raw.data() + image_at, raw_size);
  u64 referenced = 0;
  for (const DiscRefs::Ref& ref : refs)
  {
    std::memset(raw.data() + image_at + ref.image_offset, 0, ref.length);
    referenced += ref.length;
  }

  const std::string& disc_id = index.DiscId();
  std::vector<u8> prefix;
  AppendU32(prefix, static_cast<u32>(state.state.size()));
  AppendU32(prefix, static_cast<u32>(state.mem1.size()));
  AppendU32(prefix, static_cast<u32>(state.mem2.size()));
  AppendU32(prefix, static_cast<u32>(state.l1_cache.size()));
  AppendU64(prefix, image_hash);
  AppendU32(prefix, static_cast<u32>(refs.size()));
  AppendU16(prefix, static_cast<u16>(disc_id.size()));
  prefix.insert(prefix.end(), disc_id.begin(), disc_id.end());

  const size_t bound = ZSTD_compressBound(raw.size());
  std::vector<u8> payload(prefix.size() + bound);
  std::memcpy(payload.data(), prefix.data(), prefix.size());
  const size_t compressed =
      ZSTD_compress(payload.data() + prefix.size(), bound, raw.data(), raw.size(), kZstdLevel);
  if (ZSTD_isError(compressed))
  {
    ERROR_LOG_FMT(ROLLBACK, "Replay: zstd state compression failed: {}",
                  ZSTD_getErrorName(compressed));
    return false;
  }
  payload.resize(prefix.size() + compressed);
  NOTICE_LOG_FMT(ROLLBACK, "Replay: starting state {} bytes, {} read from the disc in {} pieces",
                 payload.size(), referenced, refs.size());
  return WriteRawChunk(file, kTagDiscState, payload.data(), payload.size()) && file.Flush();
}

bool Writer::FinishFile(File::IOFile& file, const std::string& path, int total_frames)
{
  if (!file.IsOpen())
    return true;
  if (m_text_mode)
    return file.Flush() && file.Close();
  if (total_frames < kMinKeepFrames)
  {
    file.Close();
    File::Delete(path);
    return true;
  }
  std::vector<u8> footer;
  footer.reserve(8);
  AppendU32(footer, static_cast<u32>(total_frames));
  footer.insert(footer.end(), kFooterMagic, kFooterMagic + 4);
  const bool ok = WriteRawChunk(file, kTagFooter, footer.data(), footer.size()) && file.Flush();
  return file.Close() && ok;
}

void Writer::WorkerLoop(std::string path)
{
  File::IOFile file(path, "ab");
  int file_frames = 0;
  bool ok = file.IsOpen();

  for (;;)
  {
    Op op;
    {
      std::unique_lock lock(m_mutex);
      m_cv.wait(lock, [this] { return !m_queue.empty(); });
      op = std::move(m_queue.front());
      m_queue.pop_front();
    }
    if (op.kind == Op::Kind::Close)
    {
      if (ok && !FinishFile(file, path, file_frames))
        ok = false;
      else if (file.IsOpen())
        file.Close();
      break;
    }
    if (!ok)
      continue;
    if (op.kind == Op::Kind::Progress)
    {
      if (!m_text_mode && file.IsOpen() &&
          !(WriteRawChunk(file, kTagProgress, op.progress.data(), op.progress.size()) &&
            file.Flush()))
      {
        ok = false;
        file.Close();
        std::lock_guard lock(m_mutex);
        m_worker_ok = false;
      }
    }
    else if (op.kind == Op::Kind::Markers)
    {
      if (!m_text_mode && file.IsOpen() && !op.markers.empty())
      {
        std::vector<u8> payload;
        payload.reserve(op.markers.size() * 12);
        for (const Marker& m : op.markers)
        {
          AppendU32(payload, m.frame);
          payload.push_back(m.kind);
          payload.push_back(m.flags);
          AppendU16(payload, 0);
          AppendU32(payload, static_cast<u32>(m.value));
        }
        if (!(WriteRawChunk(file, kTagMarkers, payload.data(), payload.size()) && file.Flush()))
        {
          ok = false;
          file.Close();
          std::lock_guard lock(m_mutex);
          m_worker_ok = false;
        }
      }
    }
    else if (op.kind == Op::Kind::Frames)
    {
      if (!WriteFramesChunk(file, op.frames))
      {
        ok = false;
        file.Close();
        std::lock_guard lock(m_mutex);
        m_worker_ok = false;
      }
      else
      {
        file_frames = op.frames.first_frame + static_cast<int>(op.frames.pads.size());
      }
    }
    else if (op.kind == Op::Kind::Split)
    {
      if (!FinishFile(file, path, file_frames))
      {
        ok = false;
      }
      else
      {
        path = op.split.next_path;
        file_frames = 0;
        const std::shared_ptr<const DiscRefs::Index> index =
            op.split.disc_index.valid() ? op.split.disc_index.get() : nullptr;
        ok = file.Open(path, "wb") && WriteHeader(file, index ? kDiscStateVersion : kVersion) &&
             WriteRawChunk(file, kTagMeta, op.split.meta_json.data(), op.split.meta_json.size()) &&
             (op.split.codes.empty() ||
              WriteRawChunk(file, kTagCodes, op.split.codes.data(), op.split.codes.size())) &&
             (index ? WriteDiscStateChunk(file, op.split.state, *index) :
                      WriteStateChunk(file, op.split.state));
        if (ok)
          NOTICE_LOG_FMT(ROLLBACK, "Replay: started new run file {}", path);
      }
      if (!ok)
      {
        ERROR_LOG_FMT(ROLLBACK, "Replay: couldn't start new run file {}", path);
        file.Close();
        std::lock_guard lock(m_mutex);
        m_worker_ok = false;
      }
    }
  }

  std::lock_guard lock(m_mutex);
  if (!ok)
    m_worker_ok = false;
}

Loaded Load(const std::string& path)
{
  Loaded loaded;
  if (!HasMagic(path))
  {
    loaded.frames = Loopback::LoadRecording(path);
    return loaded;
  }

  File::IOFile file(path, "rb");
  if (!file.IsOpen())
    return loaded;

  u8 header[kHeaderSize]{};
  if (!file.ReadBytes(header, sizeof(header)))
    return loaded;
  if (std::memcmp(header, kMagic, 4) != 0 || !KnownVersion(ReadU16(header + 4)))
    return loaded;

  const u64 file_size = file.GetSize();
  u64 pos = kHeaderSize;
  std::vector<u8> payload;
  std::vector<u8> raw;

  while (pos + kChunkHeaderSize <= file_size)
  {
    u8 chunk_hdr[kChunkHeaderSize]{};
    if (!file.ReadBytes(chunk_hdr, sizeof(chunk_hdr)))
      break;
    const u8 tag = chunk_hdr[0];
    const u32 len = ReadU32(chunk_hdr + 1);
    pos += kChunkHeaderSize;
    if (len > file_size - pos)
      break;  // Truncated trailing chunk from a crash: keep all complete chunks before it.

    if (tag == kTagState)
    {
      if (len < kStatePrefixSize)
      {
        loaded.frames.clear();
        loaded.initial_state.reset();
        return loaded;
      }
      payload.resize(len);
      if (!file.ReadBytes(payload.data(), len))
      {
        loaded.frames.clear();
        loaded.initial_state.reset();
        return loaded;
      }
      pos += len;

      const u32 state_size = ReadU32(payload.data());
      const u32 mem1_size = ReadU32(payload.data() + 4);
      const u32 mem2_size = ReadU32(payload.data() + 8);
      const u32 l1_size = ReadU32(payload.data() + 12);
      const u64 total = static_cast<u64>(state_size) + mem1_size + mem2_size + l1_size;
      if (total == 0 || total > kMaxStateRawBytes)
      {
        loaded.frames.clear();
        loaded.initial_state.reset();
        return loaded;
      }
      raw.resize(static_cast<size_t>(total));
      const size_t decompressed =
          ZSTD_decompress(raw.data(), raw.size(), payload.data() + kStatePrefixSize,
                          len - kStatePrefixSize);
      if (ZSTD_isError(decompressed) || decompressed != raw.size())
      {
        ERROR_LOG_FMT(ROLLBACK, "Replay: corrupt state chunk in {}", path);
        loaded.frames.clear();
        loaded.initial_state.reset();
        return loaded;
      }
      Rollback::MachineImage image;
      const u8* cursor = raw.data();
      image.state.assign(cursor, cursor + state_size);
      cursor += state_size;
      image.mem1.assign(cursor, cursor + mem1_size);
      cursor += mem1_size;
      image.mem2.assign(cursor, cursor + mem2_size);
      cursor += mem2_size;
      image.l1_cache.assign(cursor, cursor + l1_size);
      loaded.initial_state = std::move(image);
      continue;
    }

    if (tag == kTagDiscState)
    {
      const auto fail = [&](std::string error) {
        ERROR_LOG_FMT(ROLLBACK, "Replay: {} ({})", error, path);
        loaded.frames.clear();
        loaded.initial_state.reset();
        loaded.error = std::move(error);
        return loaded;
      };
      constexpr size_t kFixed = 16 + 8 + 4 + 2;
      payload.resize(len);
      if (len < kFixed || !file.ReadBytes(payload.data(), len))
        return fail("its starting state is damaged");
      pos += len;
      const u32 state_size = ReadU32(payload.data());
      const u32 mem1_size = ReadU32(payload.data() + 4);
      const u32 mem2_size = ReadU32(payload.data() + 8);
      const u32 l1_size = ReadU32(payload.data() + 12);
      const u64 image_hash = ReadU64(payload.data() + 16);
      const u32 ref_count = ReadU32(payload.data() + 24);
      const u16 id_len = ReadU16(payload.data() + 28);
      const u64 total = static_cast<u64>(state_size) + mem1_size + mem2_size + l1_size;
      const u64 refs_size = static_cast<u64>(ref_count) * 20;
      if (total == 0 || total > kMaxStateRawBytes || refs_size > kMaxStateRawBytes ||
          len < kFixed + id_len)
      {
        return fail("its starting state is damaged");
      }
      const std::string disc_id(reinterpret_cast<const char*>(payload.data() + kFixed), id_len);
      raw.resize(static_cast<size_t>(refs_size + total));
      const size_t body = kFixed + id_len;
      const size_t decompressed =
          ZSTD_decompress(raw.data(), raw.size(), payload.data() + body, len - body);
      if (ZSTD_isError(decompressed) || decompressed != raw.size())
        return fail("its starting state is damaged");

      std::vector<DiscRefs::Ref> refs(ref_count);
      for (u32 i = 0; i < ref_count; ++i)
      {
        const u8* at = raw.data() + static_cast<size_t>(i) * 20;
        refs[i] = {ReadU64(at), ReadU64(at + 8), ReadU32(at + 16)};
      }
      u8* image_data = raw.data() + refs_size;
      if (!DiscRefs::Restore(DiscRefs::BootDisc(), refs, image_data, static_cast<size_t>(total)) ||
          XXH3_64bits(image_data, static_cast<size_t>(total)) != image_hash)
      {
        return fail(
            fmt::format("its starting state needs the disc it was recorded with ({})", disc_id));
      }

      Rollback::MachineImage image;
      const u8* cursor = image_data;
      image.state.assign(cursor, cursor + state_size);
      cursor += state_size;
      image.mem1.assign(cursor, cursor + mem1_size);
      cursor += mem1_size;
      image.mem2.assign(cursor, cursor + mem2_size);
      cursor += mem2_size;
      image.l1_cache.assign(cursor, cursor + l1_size);
      loaded.initial_state = std::move(image);
      continue;
    }

    if (tag == kTagMarkers)
    {
      payload.resize(len);
      if (len > 0 && !file.ReadBytes(payload.data(), len))
        break;
      pos += len;
      for (size_t off = 0; off + 12 <= payload.size(); off += 12)
      {
        Marker m;
        m.frame = ReadU32(payload.data() + off);
        m.kind = payload[off + 4];
        m.flags = payload[off + 5];
        m.value = static_cast<s32>(ReadU32(payload.data() + off + 8));
        loaded.markers.push_back(m);
      }
      continue;
    }

    if (tag != kTagFrames)
    {
      pos += len;
      if (!file.Seek(static_cast<s64>(pos), File::SeekOrigin::Begin))
        break;
      continue;
    }

    if (len < kFramesPrefixSize)
      break;
    payload.resize(len);
    if (!file.ReadBytes(payload.data(), len))
      break;
    pos += len;

    const u32 first_frame = ReadU32(payload.data());
    const u16 frame_count = ReadU16(payload.data() + 4);
    const u8 ports = payload[6];
    const u8 checksum_count = payload[7];
    if (frame_count == 0 || (ports != 2 && ports != 4))
      break;
    if (first_frame != loaded.frames.size())
      break;

    const size_t lanes = static_cast<size_t>(ports) * kPadBytes;
    const size_t expected_raw =
        static_cast<size_t>(frame_count) * lanes + static_cast<size_t>(checksum_count) * 10;
    raw.resize(expected_raw);
    const size_t decompressed =
        ZSTD_decompress(raw.data(), raw.size(), payload.data() + kFramesPrefixSize,
                        len - kFramesPrefixSize);
    if (ZSTD_isError(decompressed) || decompressed != expected_raw)
    {
      ERROR_LOG_FMT(ROLLBACK, "Replay: corrupt frames chunk at frame {} in {}", first_frame, path);
      break;
    }

    const size_t base = loaded.frames.size();
    loaded.frames.resize(base + frame_count);
    std::vector<u8> prev(lanes, 0);
    for (size_t f = 0; f < frame_count; ++f)
    {
      Loopback::RecordedFrame& dst = loaded.frames[base + f];
      for (u8 p = 0; p < Orca::Net::MAX_SEATS; ++p)
        dst.pads[p] = Orca::Net::UNPLUGGED_PAD;
      for (u8 p = 0; p < ports; ++p)
      {
        for (size_t b = 0; b < kPadBytes; ++b)
        {
          const size_t lane = static_cast<size_t>(p) * kPadBytes + b;
          const u8 val = raw[lane * frame_count + f] ^ prev[lane];
          prev[lane] = val;
          dst.pads[p][b] = val;
        }
      }
    }
    const u8* cs = raw.data() + static_cast<size_t>(frame_count) * lanes;
    for (u8 i = 0; i < checksum_count; ++i)
    {
      const u16 offset = ReadU16(cs + i * 10);
      const u64 checksum = ReadU64(cs + i * 10 + 2);
      if (offset < frame_count)
        loaded.frames[base + offset].checksum = checksum;
    }
  }
  return loaded;
}
}  // namespace Rollback::PodraceReplay
