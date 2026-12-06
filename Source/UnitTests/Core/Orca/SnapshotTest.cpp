// Copyright 2026 YouGame
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "AudioCommon/NullSoundStream.h"
#include "Common/Config/Config.h"
#include "Common/FileUtil.h"
#include "Common/IOFile.h"
#include "Common/ScopeGuard.h"
#include "Core/Config/MainSettings.h"
#include "Core/ConfigManager.h"
#include "Core/Core.h"
#include "Core/HW/DSP.h"
#include "Core/HW/HW.h"
#include "Core/HW/Memmap.h"
#include "Core/MemTools.h"
#include "Core/Orca/Engine/GuestMemory.h"
#include "Core/Orca/Games/Brawl/BrawlModule.h"
#include "Core/Orca/Profile.h"
#include "Core/Orca/Session/Keyframe.h"
#include "Core/Orca/Session/Online.h"
#include "Core/Orca/Session/PadCodec.h"
#include "Core/Orca/Status.h"
#include "Core/Orca/UX/UX.h"
#include "Core/PowerPC/PowerPC.h"
#include "Core/Rollback/OnlineMatch.h"
#include "Core/Rollback/ReplayStream.h"
#include "Core/Rollback/Rollback.h"
#include "Core/System.h"
#include "UICommon/UICommon.h"
#include "VideoBackends/Null/VideoBackend.h"
#include "VideoCommon/BPMemory.h"
#include "VideoCommon/BPStructs.h"
#include "VideoCommon/TextureDecoder.h"
#include "VideoCommon/VideoConfig.h"

namespace
{
void SetSession(const std::string& value)
{
#ifdef _WIN32
  _putenv_s("ORCA_SESSION", value.c_str());
#else
  if (value.empty())
    unsetenv("ORCA_SESSION");
  else
    setenv("ORCA_SESSION", value.c_str(), 1);
#endif
  Orca::InvalidateSessionEnvironmentCache();
}

// Real GC device state with null graphics and a temporary user root. No disc, IOS, audio device,
// controller backend, or room server is needed to exercise the local snapshot and boundary paths.
class OrcaSnapshot : public testing::Test
{
protected:
  void SetUp() override
  {
    m_dir = File::CreateTempDir();
    ASSERT_FALSE(m_dir.empty());
    m_session = Orca::GetEnv("ORCA_SESSION");
    SetSession("0");
    UICommon::SetUserDirectory(m_dir);
    Config::Init();
    SConfig::Init();
    Orca::Profile profile;
    profile.game_id = "GALE01";
    Config::AddLayer(Orca::GenerateConfigLoader(profile));
    Config::Set(Config::LayerType::Netplay, Config::MAIN_CPU_CORE, PowerPC::CPUCore::Interpreter);
    Core::DeclareAsCPUThread();
    m_cpu_thread = true;
    m_system.Initialize();
    m_wii = m_system.IsWii();
    m_system.SetIsWii(false);
    ASSERT_EQ(m_system.GetIOS(), nullptr);
    m_system.SetSoundStream(std::make_unique<NullSound>());
    HW::Init(m_system, Orca::SessionSram());
    m_hw = true;
    g_video_backend = &m_backend;
    m_backend.InitBackendInfo({});
    g_Config.Refresh();
    ASSERT_TRUE(m_backend.Initialize({}));
    m_video = true;
    m_out = std::tmpfile();
    ASSERT_NE(m_out, nullptr);
    Orca::Status::SetOutput(m_out);
  }

  void TearDown() override
  {
    Core::NotifyStateChanged(Core::State::Uninitialized);
    Orca::Status::SetOutput(nullptr);
    Orca::Status::SetAppCaps("");
    Orca::SetActiveProfile(std::nullopt);
    Orca::Engine::SetModule(nullptr);
    if (m_out)
      std::fclose(m_out);
    if (m_video)
      m_backend.Shutdown();
    g_video_backend = nullptr;
    if (m_hw)
      HW::Shutdown(m_system);
    m_system.SetSoundStream(nullptr);
    m_system.SetIsWii(m_wii);
    if (m_cpu_thread)
      Core::UndeclareAsCPUThread();
    SConfig::Shutdown();
    Config::Shutdown();
    SetSession(m_session);
    File::DeleteDirRecursively(m_dir);
  }

  std::string Lines()
  {
    std::rewind(m_out);
    char buffer[512];
    std::string lines;
    while (std::fgets(buffer, sizeof(buffer), m_out))
      lines += buffer;
    return lines;
  }

  void Boot(Orca::Profile profile)
  {
    SetSession("1");
    Orca::SetActiveProfile(std::move(profile));
    Orca::Engine::SetModule(&Orca::UX::Builtin());
    Orca::Status::SetAppCaps("join leave host direct");
  }

  Core::System& m_system = Core::System::GetInstance();
  Null::VideoBackend m_backend;
  std::string m_dir, m_session;
  std::FILE* m_out = nullptr;
  bool m_wii = false, m_hw = false, m_video = false, m_cpu_thread = false;
};
}  // namespace

TEST_F(OrcaSnapshot, GameCubeCaptureRestoreAndKeyframeLoadWithoutIos)
{
  auto& memory = m_system.GetMemory();
  auto& cpu = m_system.GetPPCState();
  ASSERT_NE(memory.GetRAM(), nullptr);
  ASSERT_EQ(memory.GetEXRAM(), nullptr);
  memory.GetRAM()[123] = 42;
  memory.GetL1Cache()[456] = 17;
  cpu.gpr[3] = 0x12345678;
  Rollback::MachineImage origin;
  ASSERT_TRUE(Rollback::SnapshotRing::Capture(m_system, &origin, true));
  ASSERT_FALSE(origin.state.empty());
  EXPECT_TRUE(origin.mem2.empty());
  const u64 hash = Rollback::RamChecksum(origin.mem1, origin.mem2);
  Rollback::SnapshotRing ring(3);
  ring.Save(m_system, 100);
  memory.GetRAM()[123] = 9;
  memory.GetL1Cache()[456] = 8;
  cpu.gpr[3] = 7;
  ASSERT_TRUE(ring.Load(m_system, 100));
  EXPECT_EQ(memory.GetRAM()[123], 42);
  EXPECT_EQ(memory.GetL1Cache()[456], 17);
  EXPECT_EQ(cpu.gpr[3], 0x12345678u);

  // The wire keyframe contains a replay; rebuilding starts from this process's own GC image.
  Orca::Net::ReplayArchive replay;
  replay.first_frame = 100;
  replay.origin_hash = hash;
  replay.frames.resize(2);
  const auto ports = std::make_shared<const std::vector<Orca::Events::PortInfo>>(
      std::vector<Orca::Events::PortInfo>{{0, "host", false, {}, {}}});
  for (auto& record : replay.frames)
  {
    record.ports = ports;
    record.pads = Rollback::OnlineMatch::CanonicalBootPads();
  }
  replay.boundary.ports = ports;
  replay.boundary.pads = Rollback::OnlineMatch::CanonicalBootPads();
  const auto wire = Orca::Net::PackKeyframe(102, replay);
  ASSERT_FALSE(wire.empty());
  int frame = -1;
  Orca::Net::ReplayArchive loaded;
  ASSERT_TRUE(Orca::Net::UnpackKeyframe(wire, &frame, &loaded));
  EXPECT_EQ(frame, 102);
  EXPECT_EQ(loaded.first_frame, 100);
  EXPECT_EQ(loaded.origin_hash, hash);
  memory.GetRAM()[123] = 0;
  cpu.gpr[3] = 0;
  ASSERT_TRUE(ring.LoadMachineImage(m_system, std::move(origin), loaded.first_frame));
  EXPECT_EQ(memory.GetRAM()[123], 42);
  EXPECT_EQ(cpu.gpr[3], 0x12345678u);
  EXPECT_EQ(ring.RamChecksum(100), hash);
  EXPECT_EQ(m_system.GetIOS(), nullptr);
  ring.Reset(m_system);
}

TEST_F(OrcaSnapshot, BoundarySwitchesRuleBeforeTheFirstKeyframeHook)
{
  Orca::Profile profile;
  profile.game_id = "RSBE01";
  profile.revision = 2;
  profile.mod.emplace();
  profile.mod->manifest.builtin = Orca::Mod::Builtin::BrawlRev2;
  profile.mod->manifest.first_keyframe_frame = 3;
  profile.mod->manifest.origin = Orca::Mod::OriginDecl{3, {}, 30};
  Boot(profile);
  GCPadStatus pressed;
  pressed.button = PAD_BUTTON_A;
  for (int boundary = 0; boundary <= 4; ++boundary)
  {
    Rollback::OnlineMatch::OnBoundary(m_system,
        [&](int) { return Orca::Net::EncodePad(pressed); },
        [&](int frame, bool, const auto&, bool) {
          EXPECT_EQ(frame, boundary);
          // These checks run before the module hook has refreshed any guard verdict.
          EXPECT_EQ(Orca::Mod::GuardsFailed(), frame >= 3);
          EXPECT_EQ(Orca::Mod::GuardsDecided(), frame >= 3);
        });
    const auto pad = Rollback::RawInputOverride(0);
    ASSERT_TRUE(pad);
    EXPECT_EQ(pad->button, boundary >= 3 ? PAD_BUTTON_A : 0);
  }
  EXPECT_TRUE(Orca::Status::Cap("join"));
  EXPECT_EQ(Lines().find("no_origin"), std::string::npos);
}

TEST_F(OrcaSnapshot, LegacyMenuDeadlineDoesNotPrintAPackReport)
{
  Orca::Profile profile;
  profile.game_id = "RSBE01";
  profile.revision = 2;
  Boot(profile);
  for (int boundary = 0; boundary <= Rollback::OnlineMatch::ORIGIN_DEADLINE; ++boundary)
    Rollback::OnlineMatch::OnBoundary(m_system, [](int) { return Orca::Net::Pad{}; },
                                    [](int, bool, const auto&, bool) {});
  EXPECT_FALSE(Orca::Status::Cap("join"));
  EXPECT_EQ(Lines().find("no_origin"), std::string::npos);
  EXPECT_EQ(Lines().find("This pack's game"), std::string::npos);
  EXPECT_EQ(Orca::Status::ExitCode(), 0);
}

TEST_F(OrcaSnapshot, LabeledReplaySkipsHashesWithAndWithoutViewNames)
{
  SetSession("1");
  m_system.GetPPCState().msr.DR = 0;
  const std::string source_before = Orca::GetEnv("ORCA_REPLAY_SOURCE");
  const std::string names_before = Orca::GetEnv("ORCA_REPLAY_NAMES");
  const auto set = [](const char* key, const std::string& value) {
#ifdef _WIN32
    _putenv_s(key, value.c_str());
#else
    if (value.empty())
      unsetenv(key);
    else
      setenv(key, value.c_str(), 1);
#endif
  };
  const Common::ScopeGuard restore([&] {
    set("ORCA_REPLAY_SOURCE", source_before);
    set("ORCA_REPLAY_NAMES", names_before);
  });
  auto& ram = m_system.GetMemory();
  const std::vector<u8> origin(ram.GetRAM(), ram.GetRAM() + ram.GetRamSize());
  const u64 origin_hash = Rollback::RamChecksum(origin, {});
  const Core::CPUThreadGuard guard(m_system);
  Orca::UX::GuardMemory memory(guard);
  ASSERT_TRUE(memory.Valid(0x1000));
  std::string shown;
  const Rollback::OnlineMatch::FrameHook hook = [&](int frame, bool, const auto& ports, bool) {
    shown = ports.empty() ? "" : ports.at(0).name;
    for (size_t i = 0; i <= shown.size(); ++i)
      memory.Write8(0x1000 + static_cast<u32>(i),
                                   i < shown.size() ? static_cast<u8>(shown[i]) : 0);
    // Model game-owned copies/glyph data beyond the name writer's destination.
    memory.Write8(0x3000, shown.empty() ? 0 : static_cast<u8>(shown.back()));
    memory.Write32(0x2000, static_cast<u32>(frame));
  };
  Orca::Net::ReplayArchive replay;
  replay.first_frame = 0;
  replay.origin_hash = origin_hash;
  auto ports = std::make_shared<const std::vector<Orca::Events::PortInfo>>(
      std::vector<Orca::Events::PortInfo>{{0, "Alice", false}});
  for (int frame = 0; frame < 121; ++frame)
  {
    Orca::Net::ReplayFrame record;
    record.ports = frame < 30 ?
                       std::make_shared<const std::vector<Orca::Events::PortInfo>>() : ports;
    replay.frames.push_back(record);
    hook(frame, false, *record.ports, false);
    if (frame % 60 == 0)
      replay.checksums[frame] = Rollback::RamChecksum({ram.GetRAM(), ram.GetRamSize()}, {});
  }
  EXPECT_EQ(shown, "Alice");
  const std::string base = m_dir + "/own";
  {
    Rollback::ReplayStream::Writer writer(base);
    ASSERT_TRUE(writer.Pump(replay, 121, 121, &replay.checksums));
  }
  const std::string marked = base + "-1.ygr";
  File::IOFile recorded(marked, "rb");
  std::vector<u8> data(recorded.GetSize());
  ASSERT_TRUE(recorded.ReadBytes(data.data(), data.size()));
  Orca::Net::ReplayStreamReader reader;
  std::string error;
  ASSERT_TRUE(reader.Feed(data.data(), data.size(), &error)) << error;
  auto legacy_info = *reader.Info();
  legacy_info.seat_labels = false;
  const auto legacy_data = Orca::Net::PackReplayStream(legacy_info, reader.Archive(), reader.Checksums());
  const std::string legacy = base + "-legacy.ygr";
  File::IOFile legacy_file(legacy, "wb");
  ASSERT_TRUE(legacy_file.WriteBytes(legacy_data.data(), legacy_data.size()));
  legacy_file.Close();
  for (const auto [marked_labels, view_names] :
       {std::pair{true, false}, {true, true}, {false, false}, {false, true}})
  {
    SCOPED_TRACE(marked_labels);
    SCOPED_TRACE(view_names);
    set("ORCA_REPLAY_SOURCE", marked_labels ? marked : legacy);
    set("ORCA_REPLAY_NAMES", view_names ? "0 Viewer%20Name" : "");
    auto player = Rollback::ReplayStream::Player::FromEnv();
    ASSERT_NE(player, nullptr);
    Rollback::ReplayStream::PlayerHost host;
    host.restore_origin = [&] {
      std::copy(origin.begin(), origin.end(), ram.GetRAM());
      return true;
    };
    host.set_catching_up = [](bool) {};
    host.set_pads = [](int, const auto&) {};
    host.stopping = [] { return false; };
    std::string stopped;
    host.stop = [&](const std::string& message) { stopped = message; };
    int running = -1;
    for (int tick = 0; tick < 123 && !player->Over(); ++tick)
      player->Step(m_system, host, &running, origin_hash, 0, hook);
    EXPECT_TRUE(player->Over());
    EXPECT_EQ(stopped, "The replay is over; checksums not compared (labeled recording)");
    EXPECT_EQ(shown, view_names ? "Viewer Name" : "P1");
  }
  const std::string lines = Lines();
  const std::string verdict = "orca replay done ok frames=121 checked=0 mismatched=0";
  EXPECT_NE(lines.find("checksums not compared (labeled recording)"), std::string::npos);
  const size_t first = lines.find(verdict);
  ASSERT_NE(first, std::string::npos) << lines;
  EXPECT_NE(lines.find(verdict, first + verdict.size()), std::string::npos) << lines;
}

TEST_F(OrcaSnapshot, UnlabeledReplayComparesFullRamUnlessViewNamesAreUsed)
{
  SetSession("1");
  const std::string source_before = Orca::GetEnv("ORCA_REPLAY_SOURCE");
  const std::string names_before = Orca::GetEnv("ORCA_REPLAY_NAMES");
  const auto set = [](const char* key, const std::string& value) {
#ifdef _WIN32
    _putenv_s(key, value.c_str());
#else
    if (value.empty())
      unsetenv(key);
    else
      setenv(key, value.c_str(), 1);
#endif
  };
  const Common::ScopeGuard restore([&] {
    set("ORCA_REPLAY_SOURCE", source_before);
    set("ORCA_REPLAY_NAMES", names_before);
  });
  auto& ram = m_system.GetMemory();
  const std::vector<u8> origin(ram.GetRAM(), ram.GetRAM() + ram.GetRamSize());
  const u64 hash = Rollback::RamChecksum(origin, {});
  Orca::Net::ReplayArchive replay;
  replay.first_frame = 0;
  replay.origin_hash = hash;
  replay.frames.resize(2);
  for (auto& frame : replay.frames)
    frame.ports = std::make_shared<const std::vector<Orca::Events::PortInfo>>(
        std::vector<Orca::Events::PortInfo>{{0, "Alice", false}});
  Orca::Net::ReplayStreamInfo info;
  info.compat = Orca::Online::CompatibilityKey();
  info.origin_hash = hash;
  info.first_frame = 0;
  const auto bytes = Orca::Net::PackReplayStream(info, replay, {{1, hash}});
  const std::string path = m_dir + "/unlabeled.ygr";
  File::IOFile file(path, "wb");
  ASSERT_TRUE(file.WriteBytes(bytes.data(), bytes.size()));
  file.Close();
  set("ORCA_REPLAY_SOURCE", path);
  for (int mode = 0; mode < 3; ++mode)
  {
    SCOPED_TRACE(mode);
    set("ORCA_REPLAY_NAMES", mode == 2 ? "0 Viewer" : "");
    auto player = Rollback::ReplayStream::Player::FromEnv();
    Rollback::ReplayStream::PlayerHost host;
    host.restore_origin = [&] {
      std::copy(origin.begin(), origin.end(), ram.GetRAM());
      return true;
    };
    host.set_catching_up = [](bool) {};
    host.set_pads = [](int, const auto&) {};
    host.stopping = [] { return false; };
    host.stop = [](const auto&) {};
    int running = -1;
    for (int tick = 0; tick < 4 && !player->Over(); ++tick)
      player->Step(m_system, host, &running, hash, 0, [&](int, bool, const auto&, bool) {
        if (mode != 0)
          ram.GetRAM()[0x3000] = origin[0x3000] ^ 1;
      });
    EXPECT_TRUE(player->Over());
  }
  const std::string lines = Lines();
  EXPECT_NE(lines.find("done ok frames=2 checked=1 mismatched=0"), std::string::npos) << lines;
  EXPECT_NE(lines.find("done fail frames=2 checked=1 mismatched=1"), std::string::npos) << lines;
  EXPECT_NE(lines.find("done ok frames=2 checked=0 mismatched=0"), std::string::npos) << lines;
  EXPECT_NE(lines.find("checksums not compared (view names)"), std::string::npos) << lines;
}

TEST_F(OrcaSnapshot, GameCubeRingSnapshotsStaySlimAndRestoreAramAndFakeVMem)
{
  EMM::InstallExceptionHandler();
  Common::ScopeGuard uninstall_handler([] { EMM::UninstallExceptionHandler(); });
  SetSession("1");
  auto& memory = m_system.GetMemory();
  auto& dsp = m_system.GetDSP();
  ASSERT_NE(memory.GetRAM(), nullptr);
  ASSERT_NE(memory.GetFakeVMEM(), nullptr);
  ASSERT_TRUE(dsp.CanSnapshotARAM());

  dsp.WriteARAM(0x11, 0x0010);
  dsp.WriteARAM(0x22, 0x5000);
  memory.GetFakeVMEM()[0x2000] = 0x33;

  Rollback::SnapshotRing ring(4);
  ring.Save(m_system, 10);
  // FakeVMEM, ARAM, the empty FIFO and texture decoder TMEM stay out of the ring state buffer.
  EXPECT_LT(ring.LastState().size(), 256u * 1024u);

  dsp.WriteARAM(0xAA, 0x0010);
  dsp.WriteARAM(0xBB, 0x5000);
  memory.GetFakeVMEM()[0x2000] = 0xCC;
  ring.Save(m_system, 11);

  ASSERT_TRUE(ring.Load(m_system, 10));
  EXPECT_EQ(dsp.ReadARAM(0x0010), 0x11);
  EXPECT_EQ(dsp.ReadARAM(0x5000), 0x22);
  EXPECT_EQ(memory.GetFakeVMEM()[0x2000], 0x33);

  // Subsequent writes after a rewind are still tracked cleanly.
  dsp.WriteARAM(0xDD, 0x0010);
  ASSERT_TRUE(ring.Load(m_system, 10));
  EXPECT_EQ(dsp.ReadARAM(0x0010), 0x11);
  ring.Reset(m_system);
}

TEST_F(OrcaSnapshot, RingSnapshotsRestoreTmemAcrossDroppedFramesAndRewinds)
{
  constexpr u32 TLUT_DEST = 7 * 512;
  constexpr u32 PRELOAD_EVEN = 0x8000;
  constexpr u32 PRELOAD_ODD = 0xC000;
  constexpr u32 SOURCE = 0x1000;
  constexpr u32 TLUT_LINES = 17;

  auto* const source = m_system.GetMemory().GetRAM() + SOURCE;
  const auto load_tlut = [&](u8 value) {
    std::fill_n(source, TLUT_LINES * TMEM_LINE_SIZE, value);
    BPU_LoadTlutInfo tlut{};
    tlut.tmem_addr = TLUT_DEST / 512;
    tlut.tmem_line_count = TLUT_LINES;
    LoadBPReg(BPMEM_LOADTLUT0, SOURCE / 32, 0);
    LoadBPReg(BPMEM_LOADTLUT1, tlut.hex, 0);
  };
  const auto preload = [&](u8 even, u8 odd) {
    std::fill_n(source, TMEM_LINE_SIZE, even);
    std::fill_n(source + TMEM_LINE_SIZE, TMEM_LINE_SIZE, odd);
    BPU_PreloadTileInfo tile{};
    tile.count = 1;
    tile.type = 3;
    LoadBPReg(BPMEM_PRELOAD_ADDR, SOURCE / 32, 0);
    LoadBPReg(BPMEM_PRELOAD_TMEMEVEN, PRELOAD_EVEN / TMEM_LINE_SIZE, 0);
    LoadBPReg(BPMEM_PRELOAD_TMEMODD, PRELOAD_ODD / TMEM_LINE_SIZE, 0);
    LoadBPReg(BPMEM_PRELOAD_MODE, tile.hex, 0);
  };

  load_tlut(0x11);
  Rollback::SnapshotRing ring(4);
  ring.Save(m_system, 10);
  load_tlut(0x22);
  ring.Save(m_system, 11);
  preload(0x33, 0x44);
  ring.Save(m_system, 12);
  ring.Save(m_system, 11);  // Drop the original frame 11 and merge its pre-images into frame 10.
  EXPECT_EQ(s_tex_mem[TLUT_DEST], 0x22);
  EXPECT_EQ(s_tex_mem[4096], 0x22);
  EXPECT_EQ(s_tex_mem[PRELOAD_EVEN], 0x33);
  EXPECT_EQ(s_tex_mem[PRELOAD_ODD], 0x44);

  ASSERT_TRUE(ring.Load(m_system, 10));
  EXPECT_FALSE(ring.Has(11));
  EXPECT_FALSE(ring.Has(12));
  EXPECT_EQ(s_tex_mem[TLUT_DEST], 0x11);
  EXPECT_EQ(s_tex_mem[4096], 0x11);
  EXPECT_EQ(s_tex_mem[PRELOAD_EVEN], 0x00);
  EXPECT_EQ(s_tex_mem[PRELOAD_ODD], 0x00);

  preload(0x55, 0x66);
  ASSERT_TRUE(ring.Load(m_system, 10));
  EXPECT_EQ(s_tex_mem[PRELOAD_EVEN], 0x00);
  EXPECT_EQ(s_tex_mem[PRELOAD_ODD], 0x00);
  ring.Reset(m_system);
}
