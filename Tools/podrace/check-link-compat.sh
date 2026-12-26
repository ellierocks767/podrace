#!/usr/bin/env bash
# Checks that LINK_COMPAT (Launcher/proto/src/lib.rs) went up when what the games run in co-op
# changed since the last release. Launchers with the same LINK_COMPAT run together whatever their
# versions, so a release that changes co-op without a bump lets two different games link and
# desync.
#
#   Tools/podrace/check-link-compat.sh [PREVIOUS [REF]]
#
# REF defaults to HEAD, PREVIOUS to the last podrace-v* tag before it. Co-op is every path but the
# ones below: docs, art, T3 Code's settings, CI and release tools (the workflows and Tools/podrace-
# package-linux.sh, like the workflow that holds Windows' build switches), the Podrace Dolphin
# window, unit tests, the MSVC precompiled header (build speed only) and the launcher, except
# Launcher/podrace/src/game.rs, which sets up the emulator for a run, and Launcher/pc, which runs
# inside the PC game. Its tests and scripts are not co-op, and neither are its mods and examples: a
# room compares those one by one.
set -euo pipefail

ref=${2:-HEAD}
prev=${1:-$(git describe --tags --abbrev=0 --match 'podrace-v*' "$ref^")}

compat() {
  git show "$1:Launcher/proto/src/lib.rs" 2>/dev/null |
    sed -n 's/^pub const LINK_COMPAT: u32 = \([0-9][0-9]*\);$/\1/p'
}

not_co_op='(\.md$|^t3\.json$|^assets/|^\.github/|^Tools/podrace/|^Tools/podrace-package-linux\.sh$|^Source/UnitTests/|^Source/PCH/|^Source/Core/DolphinQt/|^Source/Android/|^Launcher/)'

now=$(compat "$ref")
before=$(compat "$prev")
if [ -z "$now" ]; then
  echo "No LINK_COMPAT in $ref's Launcher/proto/src/lib.rs." >&2
  exit 1
fi
if [ -z "$before" ]; then
  echo "LINK_COMPAT is $now, the first since $prev."
  exit 0
fi

game=Launcher/podrace/src/game.rs
game_source() {
  # This fixture runs a shell script. Ignore its platform annotation, keeping
  # the rest of the file in the co-op check.
  git show "$1:$game" | perl -0777 -pe '
    s/^    \/\/ The fake emulator is a shell script\.\n    #\[cfg\(unix\)\]\n(?=    #\[test\]\n    fn game_start_passes_ux_env_and_forwards_signalling_without_logging_it\(\))//m;
  '
}

changed=$(
  git diff --name-only "$prev" "$ref" | { grep -v -E "$not_co_op" || true; }
  git diff --name-only "$prev" "$ref" -- Launcher/pc |
    { grep -v -E '(-test\.c|\.py|\.md)$|^Launcher/pc/((test-)?mods|examples)/' || true; }
  if [ -n "$(git diff --name-only "$prev" "$ref" -- "$game")" ]; then
    if ! old_game=$(game_source "$prev") ||
       ! new_game=$(game_source "$ref") ||
       [ "$old_game" != "$new_game" ]; then
      echo "$game"
    fi
  fi
)

if [ "$now" -lt "$before" ]; then
  echo "LINK_COMPAT went down from $before ($prev) to $now ($ref)." >&2
  exit 1
fi
if [ -n "$changed" ] && [ "$now" -eq "$before" ]; then
  echo "Co-op changed since $prev, but LINK_COMPAT is still $now. Bump it in" >&2
  echo "Launcher/proto/src/lib.rs, or this release links with $prev's games and they can desync:" >&2
  echo "$changed" | sed 's/^/  /' >&2
  exit 1
fi
if [ -n "$changed" ]; then
  echo "Co-op changed since $prev; LINK_COMPAT went from $before to $now."
else
  echo "Co-op is as in $prev; LINK_COMPAT stays $now, so this release runs with $prev."
fi
