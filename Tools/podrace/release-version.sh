#!/usr/bin/env bash
# Picks a release build's version and writes it into the launcher's Cargo.toml and Cargo.lock, which
# the packages take it from.
#
#   Tools/podrace/release-version.sh [VERSION]
#
# With no VERSION it takes the next one: the newest podrace-vX.Y.Z tag with its patch number up by
# one, or Launcher/Cargo.toml's version if that's newer (raise it there to start a new minor or major
# series). Prints the version.
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
toml="$root/Launcher/Cargo.toml"
lock="$root/Launcher/Cargo.lock"
semver='^[0-9]+\.[0-9]+\.[0-9]+$'

base=$(sed -n 's/^version = "\(.*\)"$/\1/p' "$toml" | head -n 1)
[[ "$base" =~ $semver ]] || { echo "no X.Y.Z version in $toml" >&2; exit 1; }

version=${1:-}
if [ -z "$version" ]; then
  last=$(git -C "$root" tag -l 'podrace-v*' | sed -n 's/^podrace-v\([0-9]*\.[0-9]*\.[0-9]*\)$/\1/p' |
    sort -V | tail -n 1)
  newest=$(printf '%s\n%s\n' "$last" "$base" | sort -V | tail -n 1)
  if [ -z "$last" ] || { [ "$newest" = "$base" ] && [ "$base" != "$last" ]; }; then
    version=$base
  else
    IFS=. read -r major minor patch <<<"$last"
    version="$major.$minor.$((patch + 1))"
  fi
fi
[[ "$version" =~ $semver ]] || { echo "$version isn't X.Y.Z" >&2; exit 1; }

# The workspace's version, and the workspace packages' entries in the lockfile.
sed -i "s/^version = \"$base\"$/version = \"$version\"/" "$toml"
awk -v v="$version" '
  /^name = "podrace(-proto|-server)?"$/ { ours = 1; print; next }
  ours && /^version = / { print "version = \"" v "\""; ours = 0; next }
  { ours = 0; print }
' "$lock" >"$lock.new"
mv "$lock.new" "$lock"
echo "$version"
