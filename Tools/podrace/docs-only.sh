#!/usr/bin/env bash
# Print 1 if everything changed between BASE and REF (default HEAD) is documentation that no build
# or package reads, and nothing otherwise, including when BASE is missing or nothing changed. The
# Markdown under Launcher, Externals, Data and LICENSES ships in the packages, and the mod kits read
# the .tsv function lists in docs, so those don't count.
#
#   Tools/podrace/docs-only.sh BASE [REF]
set -euo pipefail

base=${1:-}
ref=${2:-HEAD}

if [ -z "$base" ] || ! git cat-file -e "$base^{commit}" 2>/dev/null; then
  exit 0
fi
# Without rename detection, a source file moved into docs/ still shows as removed.
changed=$(git diff --no-renames --name-only "$base" "$ref")
if [ -z "$changed" ] ||
  grep -qE '^(Launcher|Externals|Data|LICENSES)/' <<<"$changed" ||
  grep -qE '\.tsv$' <<<"$changed" ||
  grep -qvE '(\.md$|^docs/)' <<<"$changed"; then
  exit 0
fi
echo 1
