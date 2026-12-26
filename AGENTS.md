# Podrace: notes for agents

Podrace is a fork of YG Dolphin (Orca) for LEGO Star Wars co-op: the emulator in `Source/`, the
launcher and room server in `Launcher/`. [Launcher/README.md](Launcher/README.md) covers building
and releases; [ORCA.md](ORCA.md) and [LSW1.md](LSW1.md) cover the emulator side.
To make or change a mod, follow [docs/pc-modding.md](docs/pc-modding.md) for the PC game or
[docs/gc-modding.md](docs/gc-modding.md) for the GameCube game.

## Shipping changes

- **Work and merge:** work on your own branch and worktree (other agents run in parallel), open a
  pull request against `main`, and squash-merge it once it's done and checked.
- **Every merge to `main` builds.** When `Tools/podrace/release-gate.py` finds a releasable
  commit since the last tag, the workflow tags and publishes a beta. Merge only finished,
  checked work. Don't bump `Launcher/Cargo.toml`'s version or push tags for routine changes.
  Use a `chore(release):` commit to raise the version for a new minor or major series.
- **Bump `LINK_COMPAT` for co-op changes.** If your change alters what the games run in co-op (the
  emulator, `Data/Sys`, `Launcher/pc` or `Launcher/podrace/src/game.rs`), bump `LINK_COMPAT` in
  `Launcher/proto/src/lib.rs` in the same pull request, or the release build fails. Check with
  `Tools/podrace/check-link-compat.sh`.
- **Commit messages:** use Conventional Commits.

## Start on the change

Read the code first. A cold build compiles the whole core library, so make the edit before you
build anything.

- **Link the submodules, don't clone them.** T3 runs
  `Tools/podrace/fetch-submodules.sh Externals/Qt Externals/FFmpeg-bin Externals/mGBA/mgba`
  when it creates a worktree, linking this machine's checkouts and skipping what unit tests don't
  need. `t3.json` stops T3 from cloning them all first. Run it yourself only if
  `Externals/fmt/fmt` is missing.
- **Configure once, and only if `build/` is missing,** with `Tools/podrace/configure-build.sh`.
  Don't run cmake yourself: a bare `-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` misses the shared cache
  and recompiles Dolphin.
- **One build, one filter, after the edit.** `ninja -C build tests`, then
  `./build/Binaries/Tests/tests --gtest_filter='Suite.*'`. `tests` is the only test program; the
  `OrcaSessionTest` targets are object libraries. Don't build `dolphin-emu` for a core change,
  start a second ninja while one is running, or rerun a filter that just passed.
- **Benchmarks, loopbacks and sync tests** are for a finished change whose result is a number, not
  for deciding where to edit.
- **Launcher-only changes** stay in `Launcher/`: `cargo test -p podrace` once.
  Don't configure the emulator for those.
- **Long runs go in the background.** Start a build, pair, loopback or soak that may pass
  5 minutes in the background and wait on it; foreground commands stop at 10 minutes.
- **Look with `agent-computer`.** To see or drive the launcher or the emulator, use the
  computer-use skill's `agent-computer` on its hidden desktop. Don't build sway, grim,
  xdotool or Xvfb rigs.
- **One thread per pull request.** After a merge, launch one new thread from `main` for the
  next requested change, following "Threads and children" in the shared agent defaults, and
  stop. Hand over state in the PR and issues, not a long-running conversation.

## CI

- **Runners:** everything runs on GitHub's standard runners, free for a public repo, except the
  Windows release, which uses Star's VM when it's up. Windows needs `windows-2025`, for Visual
  Studio 2026 (`Source/PCH/pch.h`). Pull request code never runs on Star.
- **Linux glibc floor:** the Linux release builds on Ubuntu 22.04, so the zip runs on glibc 2.35.
  GitHub retires `ubuntu-22.04` on 2027-04-17; those jobs then need an `ubuntu:22.04` container.
- **Compiler caches:** builds reuse only caches saved on `main`.
