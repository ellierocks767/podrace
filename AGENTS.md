# Podrace: notes for agents

Podrace is a fork of YG Dolphin (Orca) for LEGO Star Wars co-op: the emulator in `Source/`, the
launcher and room server in `Launcher/`. [Launcher/README.md](Launcher/README.md) covers building
and releases; [ORCA.md](ORCA.md) and [LSW1.md](LSW1.md) cover the emulator side.

## Shipping changes

- **Work and merge:** work on a branch, open a pull request against `main`, and squash-merge it once
  it's done and checked. Ellie runs several agents in parallel threads, so stay on your own branch
  and worktree.
- **Every merge to `main` is a pre-release.** The release workflow builds it, tags it with the next
  version and publishes it as a pre-release. Don't bump `Launcher/Cargo.toml`'s version for
  routine changes. Raise it only to start a new minor or major series.
- **Never make a release stable unless Ellie asks.** Stable means marked Latest, and launchers
  update to it. When she asks, run `gh workflow run podrace-promote.yml -R ellierocks767/podrace`,
  adding `-f version=X.Y.Z` for a specific build.
- **Bump `LINK_COMPAT` for co-op changes.** If your change alters what the games run in co-op (the
  emulator, `Data/Sys` or `Launcher/podrace/src/game.rs`), bump `LINK_COMPAT` in
  `Launcher/proto/src/lib.rs` in the same pull request, or the release build fails. Check with
  `Tools/podrace/check-link-compat.sh`.
- **Commit messages:** use Conventional Commits.

## CI

- **Runners:** Linux, macOS and the small jobs run on Blacksmith runners. Windows stays on GitHub's
  `windows-2025`, because the tree needs Visual Studio 2026 (`Source/PCH/pch.h`).
- **Linux glibc floor:** the Linux release builds on Ubuntu 22.04, so the zip runs on glibc 2.35.
- **Compiler caches:** builds reuse only caches saved on `main`.
