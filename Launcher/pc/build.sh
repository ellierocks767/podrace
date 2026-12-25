#!/usr/bin/env bash
set -euo pipefail
mkdir -p "${1:?pass the output directory}"
out=$(cd "$1" && pwd)
# Folders of mods are named from where this was started.
folders=
IFS=: read -ra named <<<"${PODRACE_PC_MOD_FOLDERS:-}"
for folder in "${named[@]}"; do
  folders+=":$(cd "$folder" && pwd)"
done
export PODRACE_PC_MOD_FOLDERS="${folders#:}"
cd "$(dirname "$0")"
ver="${PODRACE_VERSION:-}"
if [ -z "$ver" ] && [ -f ../Cargo.toml ]; then
  ver=$(sed -n 's/^version = "\(.*\)"$/\1/p' ../Cargo.toml | head -n 1)
fi
sha=$(git rev-parse --short HEAD 2>/dev/null || true)
if [ -n "$sha" ]; then
  dirty=""
  if ! git diff --quiet HEAD -- . 2>/dev/null; then
    dirty="-dirty"
  fi
  ver="${ver:+$ver-}$sha$dirty"
fi
: "${ver:=unknown}"
cc=i686-w64-mingw32-clang
# Each mod in mods/ on its own, so that mods.py can check what is in it.
objects=$(mktemp -d)
trap 'rm -rf "$objects"' EXIT
python3 mods.py build "$objects"
"$cc" -O2 -Wall -Wextra -Werror -municode runner.c game-start.c watch.c pads.c devices.c \
  -Wl,--large-address-aware -lbcrypt -lshell32 -lxinput9_1_0 -lhid -lsetupapi -lole32 -o "$out/podrace-pc.exe"
"$cc" -O2 -Wall -Wextra -Werror -shared -DPODRACE_BUILD_VERSION="\"$ver\"" \
  hooks.c link.c audit.c cost.c snapshot.c effects.c pacing.c present.c repair.c replay.c replay-ui.c replay-write.c replayed.c splits.c \
  stats.c smooth.c crash.c affinity.c devices.c tour.c code.c mods.c added.c textures.c shot.c -I. "$objects"/catalogue.c "$objects"/*.o \
  -lgdi32 -lws2_32 -liphlpapi -lbcrypt -lwinmm -lxinput9_1_0 \
  -lhid -lsetupapi -lole32 -o "$out/podrace-pc.dll"
# Not part of a release: the checks run these on Windows.
"$cc" -O2 -Wall -Wextra -Werror game-start-test.c -lbcrypt -lshell32 -o "$out/game-start-test.exe"
"$cc" -O2 -Wall -Wextra -Werror -Wl,--large-address-aware watch-test.c watch.c crash.c -o "$out/watch-test.exe"
"$cc" -O2 -Wall -Wextra -Werror -Wl,--large-address-aware snapshot-test.c audit.c cost.c -o "$out/snapshot-test.exe"
"$cc" -O2 -Wall -Wextra -Werror input-test.c \
  link.c audit.c cost.c snapshot.c effects.c pacing.c present.c repair.c replay.c replay-ui.c replay-write.c replayed.c splits.c \
  stats.c smooth.c crash.c affinity.c devices.c tour.c code.c mods.c added.c textures.c shot.c -I. "$objects"/catalogue.c "$objects"/*.o \
  -lgdi32 -lws2_32 -liphlpapi -lbcrypt -lwinmm -lxinput9_1_0 \
  -lhid -lsetupapi -lole32 -o "$out/input-test.exe"
