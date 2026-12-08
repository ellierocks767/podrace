#!/usr/bin/env bash
# Compiler launcher so worktrees of the same sources share one ccache.
# Ccache hashes the absolute path by default, and a new worktree is a new
# path, which is why a second Dolphin build compiles every file again.
# base_dir rewrites this worktree's paths before the hash. The build
# directory differs too, so hash_dir stays off.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
# CCACHE_HASHDIR rejects the value "false"; the off switch is NOHASHDIR.
export CCACHE_BASEDIR=$root
export CCACHE_NOHASHDIR=true
exec ccache "$@"
