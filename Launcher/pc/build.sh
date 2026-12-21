#!/usr/bin/env bash
set -euo pipefail
mkdir -p "${1:?pass the output directory}"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")"
cc=i686-w64-mingw32-clang
"$cc" -O2 -Wall -Wextra -Werror -municode runner.c -o "$out/podrace-pc.exe"
"$cc" -O2 -Wall -Wextra -Werror -shared hooks.c link.c snapshot.c effects.c pacing.c present.c replay.c -lgdi32 -lws2_32 -liphlpapi -lbcrypt -lwinmm -lxinput9_1_0 -o "$out/podrace-pc.dll"
