#!/usr/bin/env bash
# Installs Ubuntu packages on a CI runner: Tools/podrace/ci-packages.sh PACKAGE...
#
# Blacksmith's apt mirror takes about 20 s to update and download what installs in 2, so the workflows
# cache the downloaded packages in ~/.cache/podrace-apt. When those don't install as they are (the
# runner's image moved on, or nothing is cached), this downloads the current ones and leaves them there.
set -euo pipefail

cache="$HOME/.cache/podrace-apt"
export DEBIAN_FRONTEND=noninteractive

if compgen -G "$cache/*.deb" >/dev/null; then
  if sudo --preserve-env=DEBIAN_FRONTEND apt-get install -y -qq --no-download "$cache"/*.deb; then
    dpkg-query -W -f '${binary:Package} ${db:Status-Abbrev}\n' "$@" >/dev/null && exit 0
  fi
  echo "The cached packages don't fit this image: downloading them again."
fi

rm -rf "$cache"
mkdir -p "$cache"
sudo apt-get update -qq
sudo --preserve-env=DEBIAN_FRONTEND apt-get install -y -qq \
  -o Dir::Cache::Archives="$cache" -o APT::Keep-Downloaded-Packages=true "$@"
# apt's own lock and partial folder are root's, which the cache can't read.
sudo rm -rf "$cache/partial" "$cache/lock"
