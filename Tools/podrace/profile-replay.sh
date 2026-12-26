#!/usr/bin/env bash
# Plays a .podrace replay at real speed (playback paces itself) with ORCA_PROFILE_OUT on, from a
# fresh user dir, and keeps what the run taught the caches. For tuning the shipped shader seed
# (Data/Sys/Orca/ShaderUIDs) and JIT warm-up (Data/Sys/Orca/GL5E4F.jitwarm) from a real full run.
# See Source/Core/Core/Orca/RunProfile.h.
#
#   Tools/podrace/profile-replay.sh REPLAY OUT_DIR
#
# OUT_DIR (new) gets:
#   frames.csv, frames.csv.blocks   the run profile
#   GL5E4F.uidcache, GL5E4F.efbcopy.uidcache, GL5E4F.jitwarm   the run's caches
#   run.log, inputs.txt
#
# Env:
#   DISC      the GL5E4F disc image (default: ~/roms/gc/LEGO Star Wars - The Video Game (USA).rvz)
#   DOLPHIN   dolphin-emu-nogui (default: build/Binaries/dolphin-emu-nogui)
#   BACKEND   video backend (Vulkan); PLATFORM (headless)
#   SEEDS=0   start without the shipped shader and JIT seeds, to see a first run's whole cost
#   TO        stop after this frame (default: the recording's end)
#   TIMEOUT   seconds (default 3600)
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
replay=$(realpath "${1:?replay required}")
out=${2:?new output directory required}
disc=${DISC:-"$HOME/roms/gc/LEGO Star Wars - The Video Game (USA).rvz"}
dolphin=${DOLPHIN:-"$PWD/build/Binaries/dolphin-emu-nogui"}
mkdir -- "$out"
out=$(realpath "$out")
mkdir "$out/user"

# META (tag 1, JSON) and CODES (tag 2, Gecko ini) chunks: tag u8, length u32 LE, payload.
eval "$(python3 -I - "$replay" "$out/codes.ini" <<'PY'
import json, struct, sys
data = open(sys.argv[1], "rb").read()
if data[:4] != b"PODR":
    sys.exit("not a .podrace replay")
p, meta, codes = 8, None, None  # "PODR", u32 version, then chunks
while p + 5 <= len(data) and (meta is None or codes is None):
    tag, n = data[p], struct.unpack_from("<I", data, p + 1)[0]
    if tag == 1:
        meta = json.loads(data[p + 5 : p + 5 + n])
    elif tag == 2:
        codes = data[p + 5 : p + 5 + n]
    elif tag == 3:
        break  # frames follow; META and CODES come first
    p += 5 + n
if meta is None:
    sys.exit("no META chunk")
if codes:
    open(sys.argv[2], "wb").write(codes)
# 1 is Fast loads as they were before LINK_COMPAT 112 (replays.rs, QUICK_LOADS_COMPAT).
quick = (meta.get("link_compat") or 0) >= 112
print(f"fast_loads={(2 if quick else 1) if meta.get('fast_loads') else 0}")
print(f"dual_core={1 if meta.get('dual_core') else 0}")
print(f"has_codes={1 if codes else 0}")
print(f"replay_version={meta.get('version', '?')!s}")
PY
)"

while IFS='=' read -r key _; do
  case "$key" in ORCA_*|YG_*|PODRACE_*) unset "$key" ;; esac
done < <(env)

settings=(ORCA_SESSION=1 ORCA_MUSIC=off ORCA_LINK_REPLAY="$replay" ORCA_PROFILE_OUT="$out/frames.csv")
[ "$has_codes" = 1 ] && settings+=(ORCA_LINK_GECKO="$out/codes.ini")
[ "$fast_loads" != 0 ] && settings+=(PODRACE_FAST_LOADS="$fast_loads")
[ "$dual_core" = 1 ] && settings+=(YG_DUAL_CORE=1)
[ -n "${TO:-}" ] && settings+=(ORCA_LINK_REPLAY_TO="$TO")
if [ "${SEEDS:-1}" = 0 ]; then
  settings+=(ORCA_JITWARM_SEED=0)
  # The shader seed is read from the Sys next to the binary, so run a copy beside a Sys without it.
  bare=$(mktemp -d)
  trap 'rm -rf "$bare"' EXIT
  cp "$dolphin" "$bare/"
  cp -RL "$(dirname "$dolphin")/Sys" "$bare/Sys"
  rm -f "$bare"/Sys/Orca/ShaderUIDs/*.uidcache
  dolphin="$bare/$(basename "$dolphin")"
fi
args=(-p "${PLATFORM:-headless}" -u "$out/user" -v "${BACKEND:-Vulkan}"
      -C "Dolphin.DSP.Backend=No Audio Output"
      -e "$disc")
{
  git rev-parse HEAD
  "$dolphin" --version || true
  echo "replay $replay (made by $replay_version)"
  printf '%q ' env "${settings[@]}" "$dolphin" "${args[@]}"
  printf '\n'
} >"$out/inputs.txt"

start=$(date +%s)
status=0
env "${settings[@]}" timeout "${TIMEOUT:-3600}" "$dolphin" "${args[@]}" >"$out/run.log" 2>&1 || status=$?
cp "$out"/user/Cache/GL5E4F.{uidcache,efbcopy.uidcache,jitwarm} "$out/" 2>/dev/null || true
echo "exit $status after $(( $(date +%s) - start )) s; $(($(wc -l <"$out/frames.csv") - 1)) frames profiled"
grep -E '"ended"|mismatch|drift' "$out/run.log" | tail -3 || true
exit "$status"
