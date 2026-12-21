# Podrace: notes for agents

Podrace is a fork of YG Dolphin (Orca) for LEGO Star Wars co-op: the emulator in `Source/`, the
launcher and room server in `Launcher/`. [Launcher/README.md](Launcher/README.md) covers building
and releases; [ORCA.md](ORCA.md) and [LSW1.md](LSW1.md) cover the emulator side.

## Shipping changes

- **Work and merge:** work on a branch, open a pull request against `main`, and squash-merge it once
  it's done and checked. Ellie runs several agents in parallel threads, so stay on your own branch
  and worktree. Set that worktree up as in [Start on the change](#start-on-the-change). A new
  worktree is not a reason to clone Externals again or to compile Dolphin before the edit.
- **Every merge to `main` builds.** When `Tools/podrace/release-gate.py` finds a releasable
  commit since the last tag, the workflow tags and publishes a beta. Merge only finished,
  checked work. Don't bump `Launcher/Cargo.toml`'s version or push tags for routine changes.
  Use a `chore(release):` commit to raise the version for a new minor or major series.
- **Bump `LINK_COMPAT` for co-op changes.** If your change alters what the games run in co-op (the
  emulator, `Data/Sys` or `Launcher/podrace/src/game.rs`), bump `LINK_COMPAT` in
  `Launcher/proto/src/lib.rs` in the same pull request, or the release build fails. Check with
  `Tools/podrace/check-link-compat.sh`.
- **Commit messages:** use Conventional Commits.

## Start on the change

The submodules are already checked out on this machine. Link them instead of cloning them
again. Reading the code comes first. A cold `ninja tests` is the whole core library, and the
tests on `main` already pass, so it does not tell you what to change.

- **Link the submodules, don't clone them.** T3 runs
  `Tools/podrace/fetch-submodules.sh Externals/Qt Externals/FFmpeg-bin Externals/mGBA/mgba`
  when it creates a worktree. Run it yourself only if `Externals/fmt/fmt` is missing. It skips
  the GUI, the bundled ffmpeg, and mGBA, which unit tests do not link. Don't shallow-clone from
  GitHub when this script can link a local checkout.
- **Configure once, and only if `build/` is missing,** with `Tools/podrace/configure-build.sh`.
  Don't pass a bare `-DCMAKE_CXX_COMPILER_LAUNCHER=ccache`: a new absolute path is a cache
  miss, which is why this machine's ccache has been recompiling Dolphin. The first build
  with this script still compiles. The next worktree reuses those objects. Don't run cmake again.
- **One build, one filter, after the edit.** Unit tests are a single binary, `tests`. The
  `OrcaSessionTest` names are object libraries and do not produce a program.
  `ninja -C build tests`, then `./build/Binaries/Tests/tests --gtest_filter='Suite.*'`.
  Don't build `dolphin-emu` for a core change. Don't start a second ninja while one is
  running, don't rebuild between edits that are not saved, and don't rerun a filter that
  just passed.
- **A benchmark is for a change whose result is a number.** Don't run a loopback, a
  sync test, or a second full suite to decide where to edit, and don't rebuild the
  emulator for one until the edit is in.
- **Launcher-only changes** stay in `Launcher/`: `cargo test -p podrace --lib` once.
  Don't configure the emulator for those.
- **Long runs go in the background.** Start a build, pair, loopback or soak that may pass
  5 minutes in the background and wait on it; foreground commands stop at 10 minutes.
- **Look with `agent-computer`.** To see or drive the launcher or the emulator, use the
  computer-use skill's `agent-computer` on its hidden desktop. Don't build sway, grim,
  xdotool or Xvfb rigs.
- **One thread per pull request.** After a merge, start the next change in a new thread from
  `main`. Hand over state in the PR and issues, not a long-running conversation.

## CI

- **Runners:** Linux, macOS and the small jobs run on Blacksmith runners. Windows stays on GitHub's
  `windows-2025`, because the tree needs Visual Studio 2026 (`Source/PCH/pch.h`).
- **Linux glibc floor:** the Linux release builds on Ubuntu 22.04, so the zip runs on glibc 2.35.
- **Compiler caches:** builds reuse only caches saved on `main`.
