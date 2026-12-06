#!/usr/bin/env bash
# Fetches the submodules a release build needs, shallow and in parallel, skipping the paths given
# as arguments. If a shallow fetch can't reach one, each comes in on its own.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
paths=()
for m in $(git config -f .gitmodules --get-regexp '\.path$' | awk '{print $2}'); do
  for skip in "$@"; do [ "$m" = "$skip" ] && continue 2; done
  paths+=("$m")
done
git submodule update --init --recursive --depth 1 --jobs 8 -- "${paths[@]}" ||
  for m in "${paths[@]}"; do
    git submodule update --init --recursive --depth 1 -- "$m" || git submodule update --init --recursive -- "$m"
  done
