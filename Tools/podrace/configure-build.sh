#!/usr/bin/env bash
# Configures the one Ninja build a worktree needs for unit tests. Qt and mGBA
# stay off: the tests do not link them. Re-running this does nothing once
# build/ exists, so a thread cannot spend another configure on a build it has.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
if [ -f build/CMakeCache.txt ]; then
  echo "build/ is already configured. After the edit: ninja -C build tests"
  exit 0
fi
if ! command -v ccache >/dev/null; then
  echo "ccache is not installed, so this would compile Dolphin from scratch." >&2
  exit 1
fi
if ! command -v ninja >/dev/null; then
  echo "ninja is not installed." >&2
  exit 1
fi
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_QT=OFF \
  -DUSE_MGBA=OFF \
  -DCMAKE_C_COMPILER_LAUNCHER="$PWD/Tools/podrace/ccache-launch.sh" \
  -DCMAKE_CXX_COMPILER_LAUNCHER="$PWD/Tools/podrace/ccache-launch.sh"
echo "Configured. After the edit: ninja -C build tests"
echo "Then: ./build/Binaries/Tests/tests --gtest_filter='Suite.*'"
