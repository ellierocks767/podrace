#!/bin/bash
# Builds Podrace for Linux (x86-64) and zips it:
#   podrace/podrace         the launcher (start this one)
#   podrace/podrace-emu     the emulator (Dolphin NoGUI with rollback), started by the launcher
#   podrace/podrace-server  the room server, for a group that hosts its own
#   podrace/Sys/            the emulator's data, read from beside it
#   podrace/README.md, COPYING, LICENSES/, THIRD_PARTY/, SOURCE.txt
#
#   Tools/podrace-package-linux.sh [build-dir] [out-dir]
#     build-dir  default <repo>/build-podrace-linux (configured for a release on every run)
#     out-dir    default <build-dir>/package
#
# The version comes from Launcher/Cargo.toml. PODRACE_GLIBC_MAX (say 2.35) refuses a build that needs
# a newer glibc; the release workflow builds on Ubuntu 22.04 and sets it. Needs cmake, ninja,
# pkg-config, zip, cargo, GCC 12 or newer and the X11, EGL/OpenGL, PulseAudio and ALSA headers (see
# .github/workflows/podrace-release.yml for the Debian/Ubuntu package list).
set -euo pipefail
export LC_ALL=C

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${1:-$ROOT/build-podrace-linux}"
OUT_DIR="${2:-$BUILD_DIR/package}"

fail() {
  echo "podrace-package: $*" >&2
  exit 1
}

[ "$(uname -s)" = Linux ] || fail "Linux only"
[ "$(uname -m)" = x86_64 ] || fail "x86-64 only"
for tool in git cmake ninja pkg-config zip cargo readelf objdump strip; do
  command -v "$tool" >/dev/null || fail "needs $tool"
done
mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"

VERSION="$(sed -n 's/^version = "\(.*\)"$/\1/p' "$ROOT/Launcher/Cargo.toml" | head -n 1)"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail "no X.Y.Z version in Launcher/Cargo.toml"
COMMIT="$(git -C "$ROOT" rev-parse HEAD)"
DIRTY=""
[ -z "$(git -C "$ROOT" status --porcelain --untracked-files=no)" ] || DIRTY=" (with local changes)"

# The emulator: the YouGame engine's release switches (no Qt, frame dumps or frontend extras, and
# only libraries every desktop Linux has, with speexdsp and zlib-ng bundled even when the build
# machine has them), without its bundle keys: Podrace loads no mod bundles.
cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_QT=OFF -DENABLE_NOGUI=ON -DORCA_VERSION="$VERSION" \
  -DORCA_BUILD_DISC_TOOLS=OFF \
  -DUSE_SYSTEM_LIBS=OFF -DENCODE_FRAMEDUMPS=OFF -DENABLE_LLVM=OFF \
  -DENABLE_ANALYTICS=OFF -DENABLE_AUTOUPDATE=OFF -DUSE_DISCORD_PRESENCE=OFF \
  -DUSE_RETRO_ACHIEVEMENTS=OFF -DUSE_MGBA=OFF -DUSE_UPNP=OFF -DENABLE_VULKAN=ON \
  -DENABLE_CLI_TOOL=OFF -DENABLE_TESTS=OFF -DUSE_SANITIZERS=OFF \
  -DORCA_BUNDLE_TRUST_TEST_KEY=OFF -DORCA_BUNDLE_PUBLIC_KEY= \
  -DENABLE_ALSA=OFF -DENABLE_PULSEAUDIO=OFF -DENABLE_BLUEZ=OFF -DENABLE_EVDEV=OFF \
  -DENABLE_HWDB=OFF -DCMAKE_DISABLE_FIND_PACKAGE_LIBUDEV=ON -DUSE_SYSTEM_ICONV=ON \
  -DBUNDLE_SPEEX=ON -DCMAKE_DISABLE_FIND_PACKAGE_ZLIBNG=ON \
  -DCMAKE_C_FLAGS="-ffile-prefix-map=$ROOT=." -DCMAKE_CXX_FLAGS="-ffile-prefix-map=$ROOT=." \
  -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc" >/dev/null
grep -q '^USE_PULSE:INTERNAL=1' "$BUILD_DIR/CMakeCache.txt" ||
  fail "Cubeb found no PulseAudio headers (libpulse-dev): the game would play no sound"
cmake --build "$BUILD_DIR" --target dolphin-nogui --parallel "$(nproc)"
BIN="$BUILD_DIR/Binaries/dolphin-emu-nogui"
[ -x "$BIN" ] || fail "no $BIN"

# The launcher and the room server.
cargo build --release --locked --manifest-path "$ROOT/Launcher/Cargo.toml" -p podrace -p podrace-server
TARGET="${CARGO_TARGET_DIR:-$ROOT/Launcher/target}/release"

# Self-contained: what the emulator loads ships with every desktop Linux.
NEEDED="$(readelf -d "$BIN" | sed -n 's/.*(NEEDED).*\[\(.*\)\]$/\1/p')"
ALLOWED='^(libc|libm|libdl|libpthread|librt|ld-linux-x86-64|libX11|libXi|libXrandr|libXext|libxcb|libEGL|libOpenGL|libGL|libGLX)\.so'
FOREIGN="$(printf '%s\n' "$NEEDED" | grep -Ev "$ALLOWED" | grep -v '^$' || true)"
[ -z "$FOREIGN" ] || fail "the emulator needs libraries a player may not have:
$FOREIGN"
GLIBC=0
for file in "$BIN" "$TARGET/podrace" "$TARGET/podrace-server"; do
  need="$(objdump -T "$file" | grep -o 'GLIBC_[0-9][0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -n 1)"
  GLIBC="$(printf '%s\n%s\n' "$GLIBC" "$need" | sort -V | tail -n 1)"
done
if [ -n "${PODRACE_GLIBC_MAX:-}" ]; then
  [ "$(printf '%s\n%s\n' "$GLIBC" "$PODRACE_GLIBC_MAX" | sort -V | tail -n 1)" = "$PODRACE_GLIBC_MAX" ] ||
    fail "Podrace needs glibc $GLIBC, newer than $PODRACE_GLIBC_MAX: build it on an older distribution"
fi

STAGE="$OUT_DIR/stage"
PKG="$STAGE/podrace"
rm -rf "$STAGE"
mkdir -p "$PKG"
install -m 755 "$BIN" "$PKG/podrace-emu"
strip --strip-unneeded "$PKG/podrace-emu"
install -m 755 "$TARGET/podrace" "$PKG/podrace"
install -m 755 "$TARGET/podrace-server" "$PKG/podrace-server"
cp -RL "$BUILD_DIR/Binaries/Sys" "$PKG/Sys"
rm -rf "$PKG/Sys/Themes"
[ -s "$PKG/Sys/Orca/GL5E4F.ini" ] || fail "no Sys/Orca/GL5E4F.ini: the game's profile is missing"
[ -z "$(find "$PKG" -type l)" ] || fail "a symbolic link is left in $PKG"

cp "$ROOT/Launcher/README.md" "$PKG/README.md"
cp "$ROOT/COPYING" "$PKG/COPYING"
cp -R "$ROOT/LICENSES" "$PKG/LICENSES"
mkdir -p "$PKG/THIRD_PARTY"
cp "$ROOT/Externals/licenses.md" "$PKG/THIRD_PARTY/"
for dir in "$ROOT"/Externals/*/; do
  name="$(basename "$dir")"
  case "$name" in
  Qt | MoltenVK | FFmpeg-bin | discord-rpc | gtest | mGBA | miniupnpc | rcheevos | libadrenotools | \
    wil | OpenAL | gettext | libiconv) continue ;;
  esac
  find "$dir" -maxdepth 2 -type f \
    \( -iname 'LICENSE*' -o -iname 'LICENCE*' -o -iname 'COPYING*' -o -iname 'COPYRIGHT*' \) |
    while read -r file; do
      mkdir -p "$PKG/THIRD_PARTY/$name"
      cp "$file" "$PKG/THIRD_PARTY/$name/"
    done
done
cat >"$PKG/SOURCE.txt" <<EOF
Podrace $VERSION is free software under the GNU GPL v2 or later.
Source: https://github.com/ellierocks/lsw1-rollback/tree/podrace-v$VERSION

Built for Linux (x86-64) from commit $COMMIT$DIRTY. Podrace's emulator is based on YG Dolphin (Orca)
and the Dolphin emulator (https://github.com/dolphin-emu/dolphin). Needs glibc $GLIBC or newer,
X11 or XWayland, and Vulkan or OpenGL.
EOF

ZIP="$OUT_DIR/podrace-$VERSION-linux-x64.zip"
rm -f "$ZIP"
(cd "$STAGE" && zip -q -r -X "$ZIP" podrace)
rm -rf "$STAGE"
echo "podrace-package: $ZIP (commit $COMMIT$DIRTY, glibc $GLIBC)"
sha256sum "$ZIP"
