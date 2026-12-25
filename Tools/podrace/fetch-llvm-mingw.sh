#!/bin/bash
# Puts the compiler for the PC game's hooks and mods in DIR, and prints the folder to add to PATH.
# It runs on 64-bit Linux. The release is pinned by SHA-256.
#   PATH="$(Tools/podrace/fetch-llvm-mingw.sh DIR):$PATH"
set -euo pipefail
OUT="${1:?usage: fetch-llvm-mingw.sh DIR}"
VERSION=20261117
NAME="llvm-mingw-$VERSION-msvcrt-ubuntu-22.04-x86_64"
SHA256=4966284839f53d1f11dfbb73f0c30f8a390e6114355b727d858043c1232b649c
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
if [ ! -d "$OUT/$NAME" ]; then
  echo "Getting llvm-mingw, once" >&2
  TMP="$(mktemp -d "$OUT/.fetch.XXXXXX")"
  trap 'rm -rf "$TMP"' EXIT
  curl -fsSL --retry 3 -o "$TMP/llvm.tar.xz" \
    "https://github.com/mstorsjo/llvm-mingw/releases/download/$VERSION/$NAME.tar.xz"
  echo "$SHA256  $TMP/llvm.tar.xz" | sha256sum -c - >/dev/null
  tar -xf "$TMP/llvm.tar.xz" -C "$TMP"
  mv "$TMP/$NAME" "$OUT/$NAME"
fi
echo "$OUT/$NAME/bin"
