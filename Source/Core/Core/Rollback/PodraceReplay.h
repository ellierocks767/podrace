// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Common/CommonTypes.h"
#include "Common/IOFile.h"
#include "Core/Orca/Session/Session.h"
#include "Core/Rollback/Loopback.h"
#include "Core/Rollback/Rollback.h"

namespace Core
{
class System;
}

// Single-file binary replay format (.podrace v2):
//   Header (8 bytes): "PODR" + u16 version (2) + u16 flags (0)
//   Chunk stream:     u8 tag + u32 len (little-endian) + payload[len]
//     0x01 META:   UTF-8 JSON metadata written by the launcher before the run starts
//     0x02 CODES:  optional UTF-8 Gecko codes INI written by the launcher
//     0x03 FRAMES: u32 first_frame + u16 frame_count + u8 ports + u8 checksum_count +
//                  zstd-compressed (XOR-delta transposed pads + (u16 offset, u64 checksum)[])
//     0x04 FOOTER: u32 total_frames + "ENDR" (written on clean close; optional on crash)
//     0x05 STATE:  optional starting MachineImage for runs split mid-session (u32 state_size +
//                  u32 mem1_size + u32 mem2_size + u32 l1_size + zstd-compressed image)
//
// Compression and file I/O run on a single worker thread so recording and run splits never stall
// emulation. Each FRAMES chunk is self-contained and flushed once per second so even an abrupt
// crash or kill leaves a playable single-file replay up to the last flushed chunk.
namespace Rollback::PodraceReplay
{
constexpr char kMagic[4] = {'P', 'O', 'D', 'R'};
constexpr u16 kVersion = 2;

constexpr u8 kTagMeta = 0x01;
constexpr u8 kTagCodes = 0x02;
constexpr u8 kTagFrames = 0x03;
constexpr u8 kTagFooter = 0x04;
constexpr u8 kTagState = 0x05;

// Flush a self-contained compressed block once per second (60 frames).
constexpr int kBlockFrames = 60;

// Recordings shorter than one second are dropped on clean close / split.
constexpr int kMinKeepFrames = 60;

// First New Game within a minute of boot stays in the initial pure-input file (no savestate).
constexpr int kFirstRunGraceFrames = 60 * 60;

struct Loaded
{
  std::vector<Loopback::RecordedFrame> frames;
  std::optional<Rollback::MachineImage> initial_state;
};

// Reads LSW1's New Game flag (0x80409118, matching ellierocks767/autosplitters) when playing
// GL5E4F; returns std::nullopt for other games or before MEM1 is available.
std::optional<u32> ReadLsw1NewGameFlag(Core::System& system);

// Captures a self-contained MachineImage at the current frame boundary, syncing the GPU thread
// when dual core is enabled.
bool CaptureState(Core::System& system, Rollback::MachineImage* image);

// Current UTC Unix timestamp in seconds.
u64 NowUnix();

class Writer
{
public:
  Writer() = default;
  ~Writer();

  Writer(const Writer&) = delete;
  Writer& operator=(const Writer&) = delete;

  // Opens `path` for recording. If the launcher already wrote a PODR header (with META/CODES),
  // caches that metadata/codes for future run splits and appends FRAMES chunks after it;
  // otherwise creates a fresh PODR v2 file.
  bool Open(const std::string& path);
  bool IsOpen() const { return m_open; }

  // Records `frame` (sequentially from 0 within the current replay file). Queues compressed
  // chunks every `kBlockFrames` frames to the worker thread.
  bool WriteFrame(int frame, const Orca::Net::Pads& pads, u64 checksum);

  // Finishes the current replay file and opens a fresh sibling `.podrace` file starting from
  // `state` (with frame numbering reset to 0 and metadata `started` updated to `started_unix`).
  // Returns the new file path, or empty string on failure.
  std::string Split(u64 started_unix, Rollback::MachineImage state);

  // Flushes any buffered frames, writes the FOOTER chunk (or deletes files shorter than one
  // second), joins the worker thread, and closes the file.
  bool Close();

  int RecordedFrames() const { return m_recorded; }
  const std::string& CurrentPath() const { return m_current_path; }

private:
  struct FrameBlock
  {
    int first_frame = 0;
    std::vector<Orca::Net::Pads> pads;
    std::vector<std::pair<u16, u64>> checksums;
  };

  struct SplitOp
  {
    std::string next_path;
    std::string meta_json;
    std::vector<u8> codes;
    Rollback::MachineImage state;
  };

  struct Op
  {
    enum class Kind
    {
      Frames,
      Split,
      Close,
    };
    Kind kind = Kind::Frames;
    FrameBlock frames;
    SplitOp split;
  };

  void EnqueueBlock();
  void WorkerLoop();
  bool WriteFramesChunk(File::IOFile& file, const FrameBlock& block);
  bool WriteStateChunk(File::IOFile& file, const Rollback::MachineImage& state);
  bool FinishFile(File::IOFile& file, const std::string& path, int total_frames);
  std::string NextSplitPath(u64 started_unix) const;

  bool m_open = false;
  bool m_text_mode = false;
  int m_recorded = 0;
  int m_block_start = 0;
  std::vector<Orca::Net::Pads> m_block;
  std::vector<std::pair<u16, u64>> m_block_checksums;

  std::string m_dir;
  std::string m_current_path;
  std::set<std::string> m_used_paths;
  std::string m_meta_json;
  std::vector<u8> m_codes;

  std::mutex m_mutex;
  std::condition_variable m_cv;
  std::deque<Op> m_queue;
  bool m_worker_ok = true;
  std::thread m_worker;
};

// Loads a replay for LinkReplay: reads PODR v2 binary files directly (including any starting
// STATE chunk), and falls back to Loopback::LoadRecording for legacy text `run.pads` files.
// Stops cleanly at the last complete chunk if the recording was cut off by a crash.
Loaded Load(const std::string& path);
}  // namespace Rollback::PodraceReplay
