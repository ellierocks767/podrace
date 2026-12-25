// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <future>
#include <memory>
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
#include "Core/Rollback/DiscRefs.h"
#include "Core/Rollback/Loopback.h"
#include "Core/Rollback/Rollback.h"

namespace Core
{
class System;
}

// Single-file binary replay format (.podrace v2, or v3 for files with a DISC_STATE chunk, which
// older readers can't play):
//   Header (8 bytes): "PODR" + u16 version (2 or 3) + u16 flags (0)
//   Chunk stream:     u8 tag + u32 len (little-endian) + payload[len]
//     0x01 META:   UTF-8 JSON metadata written by the launcher before the run starts
//     0x02 CODES:  optional UTF-8 Gecko codes INI written by the launcher
//     0x03 FRAMES: u32 first_frame + u16 frame_count + u8 ports + u8 checksum_count +
//                  zstd-compressed (XOR-delta transposed pads + (u16 offset, u64 checksum)[])
//     0x04 FOOTER: u32 total_frames + "ENDR" (written on clean close; optional on crash)
//     0x05 STATE:  optional starting MachineImage for runs split mid-session (u32 state_size +
//                  u32 mem1_size + u32 mem2_size + u32 l1_size + zstd-compressed image)
//     0x06 DISC_STATE: a STATE whose disc copies are stored as references (DiscRefs.h):
//                  u32 state_size + u32 mem1_size + u32 mem2_size + u32 l1_size +
//                  u64 XXH3 of the whole image + u32 ref_count + u16 disc_id_len + disc_id +
//                  zstd(ref_count * (u64 image_offset, u64 disc_offset, u32 length) + the image
//                  with those ranges zeroed). Playing it reads the ranges back from the disc.
//     0x07 PROGRESS: u8 flags (1: the file starts at a New Game) + s32 furthest LSW1 level index
//                  reached (-1: none yet). Appended whenever it changes; the last one counts.
//     0x08 MARKERS:  one or more 12-byte timeline markers (u32 frame + u8 kind + u8 flags +
//                  u16 reserved + s32 value) for level changes, loads, pauses and desyncs.
//                  Optional; older readers skip it.
//     0x09 ROOMS:    one or more variable-length room-split records (u32 start_frame +
//                  u32 end_frame + s32 level + u8 kind + u8 flags + u8 name_len + u8 reserved +
//                  char name[name_len]) for per-room times, New Game start, Continue and Run End.
//                  Optional; older readers skip it.
//
// Compression and file I/O run on a single worker thread so recording and run splits never stall
// emulation. Each FRAMES chunk is self-contained and flushed once per second so even an abrupt
// crash or kill leaves a playable single-file replay up to the last flushed chunk.
namespace Rollback::PodraceReplay
{
constexpr char kMagic[4] = {'P', 'O', 'D', 'R'};
constexpr u16 kVersion = 2;
constexpr u16 kDiscStateVersion = 3;

constexpr u8 kTagMeta = 0x01;
constexpr u8 kTagCodes = 0x02;
constexpr u8 kTagFrames = 0x03;
constexpr u8 kTagFooter = 0x04;
constexpr u8 kTagState = 0x05;
constexpr u8 kTagDiscState = 0x06;
constexpr u8 kTagProgress = 0x07;
constexpr u8 kTagMarkers = 0x08;
constexpr u8 kTagRooms = 0x09;

constexpr u8 kMarkerLevel = 1;
constexpr u8 kMarkerLoad = 2;
constexpr u8 kMarkerPause = 3;
constexpr u8 kMarkerDesync = 4;

constexpr u8 kRoomSplit = 1;
constexpr u8 kRoomChapterEnd = 2;
constexpr u8 kRoomNewGame = 3;
constexpr u8 kRoomRunEnd = 4;
constexpr u8 kRoomContinue = 5;

constexpr u8 kRoomFlagAnyPercent = 1;
constexpr u8 kRoomFlagMaulEnd = 2;

struct Marker
{
  u32 frame = 0;
  u8 kind = 0;
  u8 flags = 0;
  s32 value = 0;
};

struct RoomSplit
{
  u32 start_frame = 0;
  u32 end_frame = 0;
  s32 level = -1;
  u8 kind = kRoomSplit;
  u8 flags = 0;
  std::string name;
};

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
  std::vector<Marker> markers;
  std::vector<RoomSplit> rooms;
  // Why a starting state couldn't be loaded (e.g. it needs the disc), for the player.
  std::string error;
};

// LSW1's current level-table index, pending (loading) level, pause flag and room-split signals
// matching ellierocks767/autosplitters (lsw1).
struct Lsw1Progress
{
  s32 level = -1;
  s32 pending = -1;
  bool paused = false;
  s32 save_slot = -1;
  u32 free_play = 0;
  bool status_skip = false;
  u32 scene_playing = 0;
  u32 scene = 0;
  bool scene_music = false;
  std::string door;
};
std::optional<Lsw1Progress> ReadLsw1Progress(Core::System& system);
// Human-readable name for an LSW1 level index (story chapter, hub, title, ending, credits).
const char* Lsw1LevelName(s32 level);

// Tracks per-room splits, New Game start, Continue and Darth Maul / Vader / ANH run end across
// LSW1 frames using the exact autosplitters/lsw1 rules plus fallback on other level loads.
class Lsw1RoomTracker
{
public:
  void Reset();
  void Update(u32 frame, const Lsw1Progress& cur, std::vector<RoomSplit>* out);
  void Finish(u32 frame, std::vector<RoomSplit>* out);

private:
  bool m_has_prev = false;
  Lsw1Progress m_prev;
  u64 m_taken = 0;
  u8 m_laps = 0;
  std::optional<s32> m_chapter_ended;
  bool m_run_ended = false;
  bool m_active = false;
  u32 m_active_start = 0;
  s32 m_active_level = -1;
  u8 m_active_flags = 0;
  std::string m_active_name;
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

  // The game's progress at the start of the next frame to be written. The furthest level
  // reached since the file began (ignoring whatever level was current when it began, until that
  // changes) is stored in the file for the launcher to tell runs from resets.
  void NoteProgress(const Lsw1Progress& progress);
  // The current (first) file's run starts at a New Game, though it didn't split.
  void NoteNewGame();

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
    std::shared_future<std::shared_ptr<const DiscRefs::Index>> disc_index;
  };

  struct Op
  {
    enum class Kind
    {
      Frames,
      Split,
      Progress,
      Markers,
      Rooms,
      Close,
    };
    Kind kind = Kind::Frames;
    FrameBlock frames;
    SplitOp split;
    std::vector<u8> progress;
    std::vector<Marker> markers;
    std::vector<RoomSplit> rooms;
  };

  void EnqueueBlock();
  void WorkerLoop(std::string path);
  bool WriteFramesChunk(File::IOFile& file, const FrameBlock& block);
  bool WriteStateChunk(File::IOFile& file, const Rollback::MachineImage& state);
  bool WriteDiscStateChunk(File::IOFile& file, const Rollback::MachineImage& state,
                           const DiscRefs::Index& index);
  void StartDiscIndex();
  void EnqueueProgress();
  void EnqueueMarkers();
  void EnqueueRooms();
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

  // Progress of the current file (NoteProgress).
  bool m_progress_started = false;
  s32 m_progress_start_level = -1;
  bool m_progress_moved = false;
  s32 m_furthest_level = -1;
  bool m_starts_at_new_game = false;

  // Timeline markers and per-room splits accumulated for the current file.
  s32 m_marker_last_level = -1;
  bool m_marker_loading = false;
  bool m_marker_paused = false;
  std::vector<Marker> m_pending_markers;
  Lsw1RoomTracker m_room_tracker;
  std::vector<RoomSplit> m_pending_rooms;

  // The disc index for DISC_STATE chunks, built off-thread once the booted disc is known.
  std::shared_future<std::shared_ptr<const DiscRefs::Index>> m_disc_index;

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
