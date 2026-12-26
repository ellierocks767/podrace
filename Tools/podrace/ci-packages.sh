#!/usr/bin/env bash
# Installs Ubuntu packages on a CI runner: Tools/podrace/ci-packages.sh PACKAGE...
#
# Blacksmith's apt mirror takes about 20 s to update and download what installs in 2, so the workflows
# cache the downloaded packages in ~/.cache/podrace-apt. When those don't install as they are (the
# runner's image moved on, or nothing is cached), this downloads the current ones and leaves them there.
set -euo pipefail

cache="$HOME/.cache/podrace-apt"
export DEBIAN_FRONTEND=noninteractive

installed() {
  [ "$(dpkg-query -W -f '${db:Status-Status}\n' "$@" 2>/dev/null | grep -cx installed)" -ge $# ]
}

if compgen -G "$cache/*.deb" >/dev/null; then
  if sudo --preserve-env=DEBIAN_FRONTEND apt-get install -y -qq "$cache"/*.deb && installed "$@"; then
    exit 0
  fi
  echo "The cached packages don't fit this image: downloading them again."
fi

rm -rf "$cache"
mkdir -p "$cache"
sudo apt-get update -qq
# Finishes whatever a failed install above left half done.
sudo --preserve-env=DEBIAN_FRONTEND apt-get install -y -qq --fix-broken
sudo --preserve-env=DEBIAN_FRONTEND apt-get install -y -qq \
  -o Dir::Cache::Archives="$cache" -o APT::Keep-Downloaded-Packages=true "$@"
# apt's own lock and partial folder are root's, which the cache can't read.
sudo rm -rf "$cache/partial" "$cache/lock"
