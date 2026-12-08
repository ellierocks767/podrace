#!/usr/bin/env bash
# Checks out the submodules a build needs. A local checkout that already has them
# is linked with git worktree, so a new worktree does not clone Externals from
# GitHub. `submodule update --reference` does not do this: it points the clone
# at the superproject, and the submodule objects live in their own repos, so
# git still downloads every one.
#
# With no local checkout (CI), fetch shallow and in parallel. Paths given as
# arguments are skipped. If a shallow fetch can't reach one, each comes in on
# its own.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
here=$(pwd -P)

paths=()
for m in $(git config -f .gitmodules --get-regexp '\.path$' | awk '{print $2}'); do
  for skip in "$@"; do [ "$m" = "$skip" ] && continue 2; done
  paths+=("$m")
done

shallow() {
  git submodule update --init --recursive --depth 1 --jobs 8 -- "${paths[@]}" ||
    for m in "${paths[@]}"; do
      git submodule update --init --recursive --depth 1 -- "$m" ||
        git submodule update --init --recursive -- "$m"
    done
}

# The main checkout is listed first. Skip this worktree and any that never
# finished fmt, which every build has.
reference=""
while IFS= read -r wt; do
  [ "$(readlink -f "$wt")" = "$here" ] && continue
  if [ -f "$wt/Externals/fmt/fmt/CMakeLists.txt" ]; then
    reference=$wt
    break
  fi
done < <(git worktree list --porcelain | awk '/^worktree /{print substr($0, 10)}')

if [ -z "$reference" ]; then
  echo "No local submodule checkout; shallow fetch"
  shallow
  exit 0
fi

echo "Submodules from local checkout $reference"

# Registers urls in this worktree only. The linked checkouts below belong to
# the local submodule repos, and init there would write into that shared config.
git submodule init -- "${paths[@]}"

failed=()
attach() {
  local repo=$1 ref_repo=$2 rel=$3
  local wanted target ref_mod have
  wanted=$(git -C "$repo" rev-parse "HEAD:$rel")
  target="$repo/$rel"
  if [ -e "$target/.git" ] || [ -d "$target/.git" ]; then
    have=$(git -C "$target" rev-parse HEAD 2>/dev/null || true)
    if [ "$have" = "$wanted" ]; then
      attach_nested "$target" "$ref_repo/$rel"
      return 0
    fi
  fi
  ref_mod="$ref_repo/$rel"
  if [ ! -e "$ref_mod/.git" ] && [ ! -d "$ref_mod/.git" ]; then
    return 1
  fi
  if ! git -C "$ref_mod" cat-file -e "$wanted^{commit}" 2>/dev/null; then
    git -C "$ref_mod" fetch --depth 1 origin "$wanted" 2>/dev/null ||
      git -C "$ref_mod" fetch origin "$wanted" || return 1
  fi
  if [ -d "$target" ]; then
    rmdir "$target" 2>/dev/null || return 1
  fi
  # Pin the local checkout as the main worktree. Without that, worktree add
  # can retarget it at this new path and the local checkout stops working.
  local pinned
  pinned=$(git -C "$ref_mod" config --get core.worktree || true)
  if [ -z "$pinned" ]; then
    git -C "$ref_mod" config core.worktree "$(cd "$ref_mod" && pwd)"
    pinned=$(git -C "$ref_mod" config --get core.worktree)
  fi
  git -C "$ref_mod" worktree prune
  git -C "$ref_mod" worktree add --detach "$target" "$wanted"
  if [ "$(git -C "$ref_mod" config --get core.worktree || true)" != "$pinned" ]; then
    git -C "$ref_mod" config core.worktree "$pinned"
    echo "refused to retarget $ref_mod" >&2
    return 1
  fi
  [ "$(git -C "$target" rev-parse HEAD 2>/dev/null || true)" = "$wanted" ]
  attach_nested "$target" "$ref_mod"
}

attach_nested() {
  local repo=$1 ref_repo=$2
  [ -f "$repo/.gitmodules" ] || return 0
  local sha sub
  while read -r sha sub; do
    [ -n "${sub:-}" ] || continue
    # A nested repo is a worktree of the local checkout's submodule, so its
    # config is shared. Don't submodule-update it; that would write there.
    attach "$repo" "$ref_repo" "$sub" || echo "nested $sub not linked" >&2
  done < <(git -C "$repo" ls-tree -r HEAD | awk '$2=="commit" {print $3, $4}')
}

for m in "${paths[@]}"; do
  if attach "$here" "$reference" "$m"; then
    echo "local $m"
  else
    echo "shallow $m"
    failed+=("$m")
  fi
done

for m in "${failed[@]+"${failed[@]}"}"; do
  git submodule update --init --recursive --depth 1 -- "$m" ||
    git submodule update --init --recursive -- "$m"
done
