#!/bin/bash
# Puts DXVK's 32-bit d3d9.dll in OUTDIR as podrace-dxvk.dll, with its licence. On Linux the PC
# version draws through it (Launcher/pc/present.c). Windows never does. The release is pinned by SHA-256.
#   Tools/podrace/fetch-dxvk.sh OUTDIR
set -euo pipefail
OUT="${1:?usage: fetch-dxvk.sh OUTDIR}"
VERSION=3.2.1
SHA256=18798917339c189a6b310f7f72a52fb85bbffc3b2c947b7934b5d271e522405c
HERE="$(cd "$(dirname "$0")" && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
curl -fsSL --retry 3 -o "$TMP/dxvk.tar.gz" \
  "https://github.com/doitsujin/dxvk/releases/download/v$VERSION/dxvk-$VERSION.tar.gz"
echo "$SHA256  $TMP/dxvk.tar.gz" | sha256sum -c - >/dev/null
tar -xzf "$TMP/dxvk.tar.gz" -C "$TMP" "dxvk-$VERSION/x32/d3d9.dll"
mkdir -p "$OUT"
install -m 644 "$TMP/dxvk-$VERSION/x32/d3d9.dll" "$OUT/podrace-dxvk.dll"
install -m 644 "$HERE/../../Launcher/pc/DXVK-LICENSE.txt" "$OUT/podrace-dxvk-LICENSE.txt"
echo "DXVK $VERSION in $OUT"
