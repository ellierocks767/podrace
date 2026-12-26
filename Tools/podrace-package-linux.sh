#!/bin/bash
# Builds Podrace for Linux (x86-64) and zips it:
#   podrace/podrace         the launcher (start this one)
#   podrace/podrace-emu     the emulator (Dolphin NoGUI with rollback), started by the launcher
#   podrace/podrace-dolphin the same emulator with Dolphin's window, for its options (Settings)
#   podrace/lib/, plugins/  the Qt libraries and plugins that window needs (qt.conf points at them)
#   podrace/podrace-server  the room server, for a group that hosts its own
#   podrace/podrace-pc.exe  the 32-bit PC game runner (runs natively on Windows, via Wine on Linux)
#   podrace/podrace-pc.dll  the 32-bit PC hooks and link DLL loaded by podrace-pc.exe
#   podrace/podrace-dxvk.dll the Direct3D the PC game draws through (DXVK), with its licence
#   podrace/Sys/            the emulator's data, read from beside it
#   podrace/README.md, COPYING, LICENSES/, THIRD_PARTY/, SOURCE.txt
#   podrace/emulator.sha256 the emulator part's files and their SHA-256s (below)
#
# The emulator part (podrace-emu, podrace-dolphin, qt.conf, lib/, plugins/, THIRD_PARTY/) only
# changes when the emulator's source does. Two zips come out: podrace-X.Y.Z-linux-x64.zip, all of
# it, and podrace-X.Y.Z-linux-x64-update.zip, all but the emulator part. A launcher whose emulator
# part matches emulator.sha256 updates from the small one (Launcher/podrace/src/update.rs).
#
# PODRACE_EMULATOR_FROM=<an earlier release's unpacked podrace folder> takes the emulator part from
# that release instead of building it: no cmake, submodules or Qt needed, only the launcher builds.
# Only for an emulator whose source hasn't changed since (the release workflow checks).
#
#   Tools/podrace-package-linux.sh [build-dir] [out-dir]
#     build-dir  default <repo>/build-podrace-linux (configured for a release on every run)
#     out-dir    default <build-dir>/package
#
# The version comes from Launcher/Cargo.toml. PODRACE_GLIBC_MAX (say 2.35) refuses a build that needs
# a newer glibc; the release workflow builds on Ubuntu 22.04 and sets it. Needs cmake, ninja,
# pkg-config, zip, cargo, patchelf, GCC 12 or newer, Qt 6 (Core, Gui, Widgets, Svg; found through
# CMAKE_PREFIX_PATH or the system) and the X11, EGL/OpenGL, PulseAudio and ALSA headers (see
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
FROM="${PODRACE_EMULATOR_FROM:-}"
if [ -n "$FROM" ]; then
  FROM="$(cd "$FROM" && pwd)" || fail "no $PODRACE_EMULATOR_FROM"
  TOOLS="git zip cargo objdump sha256sum"
else
  TOOLS="git cmake ninja pkg-config zip cargo readelf objdump strip patchelf ldd sha256sum"
fi
for tool in $TOOLS; do
  command -v "$tool" >/dev/null || fail "needs $tool"
done
# The emulator part, as paths in the package (also in the release workflow's Windows list).
EMULATOR_PART=(podrace-emu podrace-dolphin qt.conf lib plugins THIRD_PARTY)
# ccache, when there is one, makes rebuilds after small changes take minutes.
if [ -z "${CMAKE_CXX_COMPILER_LAUNCHER:-}" ] && command -v ccache >/dev/null; then
  export CMAKE_C_COMPILER_LAUNCHER=ccache CMAKE_CXX_COMPILER_LAUNCHER=ccache
fi
mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"

VERSION="$(sed -n 's/^version = "\(.*\)"$/\1/p' "$ROOT/Launcher/Cargo.toml" | head -n 1)"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail "no X.Y.Z version in Launcher/Cargo.toml"
COMMIT="$(git -C "$ROOT" rev-parse HEAD)"
DIRTY=""
[ -z "$(git -C "$ROOT" status --porcelain --untracked-files=no)" ] || DIRTY=" (with local changes)"

# The launcher and the room server build while cmake configures, which leaves most cores idle.
CARGO_LOG="$OUT_DIR/cargo.log"
cargo build --release --locked --manifest-path "$ROOT/Launcher/Cargo.toml" -p podrace -p podrace-server >"$CARGO_LOG" 2>&1 &
CARGO_PID=$!
trap 'kill "$CARGO_PID" 2>/dev/null || true' EXIT

if [ -z "$FROM" ]; then
  pkg-config --exists 'wayland-client >= 1.20' wayland-egl xkbcommon ||
    fail "needs Wayland client, Wayland EGL and xkbcommon development libraries"
  command -v wayland-scanner >/dev/null || fail "needs wayland-scanner"
  # The emulator: the YouGame engine's release switches (no frame dumps or frontend extras, and
  # only libraries every desktop Linux has, with speexdsp and zlib-ng bundled even when the build
  # machine has them), without its bundle keys: Podrace loads no mod bundles.
  cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_QT=ON -DENABLE_NOGUI=ON -DORCA_VERSION="$VERSION" \
    -DENABLE_WAYLAND=ON \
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
  cmake --build "$BUILD_DIR" --target dolphin-nogui dolphin-emu --parallel "$(nproc)"
  BIN="$BUILD_DIR/Binaries/dolphin-emu-nogui"
  [ -x "$BIN" ] || fail "no $BIN"
  GUI="$BUILD_DIR/Binaries/dolphin-emu"
  [ -x "$GUI" ] || fail "no $GUI"
fi

wait "$CARGO_PID" && CARGO_STATUS=0 || CARGO_STATUS=$?
trap - EXIT
cat "$CARGO_LOG"
rm -f "$CARGO_LOG"
[ "$CARGO_STATUS" = 0 ] || fail "the launcher build failed"
TARGET="${CARGO_TARGET_DIR:-$ROOT/Launcher/target}/release"

GLIBC=0
# Raises GLIBC to the newest glibc any of the files needs, and refuses one past PODRACE_GLIBC_MAX.
glibc_check() {
  for file in "$@"; do
    need="$(objdump -T "$file" | { grep -o 'GLIBC_[0-9][0-9.]*' || true; } | sed 's/GLIBC_//' | sort -uV | tail -n 1)"
    GLIBC="$(printf '%s\n%s\n' "$GLIBC" "${need:-0}" | sort -V | tail -n 1)"
  done
  if [ -n "${PODRACE_GLIBC_MAX:-}" ]; then
    [ "$(printf '%s\n%s\n' "$GLIBC" "$PODRACE_GLIBC_MAX" | sort -V | tail -n 1)" = "$PODRACE_GLIBC_MAX" ] ||
      fail "Podrace needs glibc $GLIBC, newer than $PODRACE_GLIBC_MAX: build it on an older distribution"
  fi
}
glibc_check "$TARGET/podrace" "$TARGET/podrace-server"

STAGE="$OUT_DIR/stage"
PKG="$STAGE/podrace"
rm -rf "$STAGE"
mkdir -p "$PKG"
install -m 755 "$TARGET/podrace" "$PKG/podrace"
if [[ -n "${PODRACE_PC_DIR:-}" ]]; then
  install -m 644 "$PODRACE_PC_DIR"/podrace-{pc.exe,pc.dll,dxvk.dll,dxvk-LICENSE.txt} "$PKG/"
else
  "$ROOT/Launcher/pc/build.sh" "$PKG"
  "$ROOT/Tools/podrace/fetch-dxvk.sh" "$PKG"
fi
for name in podrace-pc.exe podrace-pc.dll podrace-dxvk.dll podrace-dxvk-LICENSE.txt; do
  [ -s "$PKG/$name" ] || fail "missing $name in $PKG"
done
install -m 755 "$TARGET/podrace-server" "$PKG/podrace-server"
# Source Sys, as on Windows: no build output, and the same whether the emulator built or not.
cp -R "$ROOT/Data/Sys" "$PKG/Sys"
[ -s "$PKG/Sys/Orca/GL5E4F.ini" ] || fail "no Sys/Orca/GL5E4F.ini: the game's profile is missing"
# Podrace only runs LSW1 (GL5): leave out Brawl's and Project+'s Orca data and other games'
# GameSettings, as on Windows. The unit tests read them from Data/Sys, not from the package.
rm -rf "$PKG"/Sys/Orca/{RSBE01,PPLUS32,PPLUS321}.* "$PKG/Sys/Orca/Textures/RSBE01" \
  "$PKG/Sys/Orca/disc-layouts"
find "$PKG/Sys/GameSettings" -maxdepth 1 -type f ! -name 'GL5*' -delete
cp "$ROOT/Launcher/README.md" "$PKG/README.md"
cp "$ROOT/COPYING" "$PKG/COPYING"
cp -R "$ROOT/LICENSES" "$PKG/LICENSES"
cp "$ROOT"/Launcher/licenses/*.txt "$PKG/LICENSES/"

if [ -n "$FROM" ]; then
  # The earlier release's emulator part, as it shipped.
  for path in "${EMULATOR_PART[@]}"; do
    [ -e "$FROM/$path" ] || fail "$FROM has no $path"
    cp -a "$FROM/$path" "$PKG/$path"
  done
  QT_VERSION="$(sed -n 's/^.*window uses Qt \(6\.[0-9.]*\) .*$/\1/p' "$FROM/SOURCE.txt")"
  [ -n "$QT_VERSION" ] || fail "$FROM/SOURCE.txt doesn't name its Qt version"
  glibc_check "$PKG/podrace-emu" "$PKG/podrace-dolphin" "$PKG"/lib/*.so* "$PKG"/plugins/*/*.so
else
  # Self-contained: what the emulator loads ships with every desktop Linux, or with Podrace (its Qt
  # Core and D-Bus, for keeping the screensaver off during a run, come in lib/ below).
  NEEDED="$(readelf -d "$BIN" | sed -n 's/.*(NEEDED).*\[\(.*\)\]$/\1/p')"
  ALLOWED='^(libc|libm|libdl|libpthread|librt|ld-linux-x86-64|libX11|libXi|libXrandr|libXext|libxcb|libEGL|libOpenGL|libGL|libGLX|libwayland-client|libwayland-egl|libxkbcommon|libQt6Core|libQt6DBus)\.so'
  FOREIGN="$(printf '%s\n' "$NEEDED" | grep -Ev "$ALLOWED" | grep -v '^$' || true)"
  [ -z "$FOREIGN" ] || fail "the emulator needs libraries a player may not have:
$FOREIGN"
  glibc_check "$BIN" "$GUI"

  install -m 755 "$BIN" "$PKG/podrace-emu"
  strip --strip-unneeded "$PKG/podrace-emu"

  # Podrace Dolphin needs Qt Wayland and XCB platform plugins and SVG for the icons. Their
  # dependencies come along in lib/, except the base libraries every desktop Linux has (glibc, the C++ runtime, Mesa/GL, X11
  # and libxcb with the extensions Mesa itself loads, fonts, GLib, D-Bus, sound): bundling those
  # would fight the system's own copies.
  install -m 755 "$GUI" "$PKG/podrace-dolphin"
  strip --strip-unneeded "$PKG/podrace-dolphin"
  QT_LIB="$(ldd "$GUI" | sed -n 's/^.*libQt6Core\.so\.6 => \(.*\)\/libQt6Core\.so\.6 .*$/\1/p')"
  [ -n "$QT_LIB" ] || fail "podrace-dolphin doesn't load libQt6Core"
  QT_VERSION="$(sed -n 's/^.*libQt6Core\.so\.\(6\.[0-9.]*\)$/\1/p' <<<"$(readlink -f "$QT_LIB/libQt6Core.so.6")")"
  QT_PLUGINS=""
  for dir in "$QT_LIB/../plugins" "$QT_LIB/qt6/plugins"; do
    [ -e "$dir/platforms/libqxcb.so" ] && QT_PLUGINS="$(cd "$dir" && pwd)" && break
  done
  [ -n "$QT_PLUGINS" ] || fail "no Qt xcb plugin beside $QT_LIB"
  wayland_plugins=()
  for path in "$QT_PLUGINS"/platforms/libqwayland*.so \
    "$QT_PLUGINS"/wayland-{decoration,graphics-integration}-client/*.so \
    "$QT_PLUGINS"/wayland-shell-integration/*.so; do
    [ -f "$path" ] && wayland_plugins+=("${path#"$QT_PLUGINS/"}")
  done
  compgen -G "$QT_PLUGINS/platforms/libqwayland*.so" >/dev/null ||
    fail "no Qt Wayland platform plugin beside $QT_LIB"
  for plugin in platforms/libqxcb.so xcbglintegrations/libqxcb-glx-integration.so \
    imageformats/libqsvg.so iconengines/libqsvgicon.so "${wayland_plugins[@]}"; do
    [ -e "$QT_PLUGINS/$plugin" ] || fail "no Qt plugin $plugin in $QT_PLUGINS"
    mkdir -p "$PKG/plugins/$(dirname "$plugin")"
    install -m 755 "$QT_PLUGINS/$plugin" "$PKG/plugins/$plugin"
  done
  printf '[Paths]\nPrefix=.\nLibraries=lib\nPlugins=plugins\n' >"$PKG/qt.conf"
  SYSTEM='^(ld-linux-x86-64|libc|libm|libmvec|libdl|libpthread|librt|libresolv|libutil|libstdc\+\+|libgcc_s|libGL|libGLX|libGLdispatch|libEGL|libOpenGL|libgbm|libdrm|libX11|libX11-xcb|libXau|libXdmcp|libXext|libXi|libXrandr|libXrender|libXfixes|libXcursor|libxcb|libxcb-(dri2|dri3|glx|present|sync|xfixes|shm|randr|render)|libwayland-[a-z]+|libfontconfig|libfreetype|libexpat|libz|libbz2|libpng16|libharfbuzz|libgraphite2|libbrotli[a-z]*|libglib-2\.0|libgthread-2\.0|libgobject-2\.0|libgio-2\.0|libgmodule-2\.0|libpcre2-8|libffi|libdbus-1|libsystemd|libudev|libcap|libgcrypt|libgpg-error|liblzma|libzstd|liblz4|libmount|libblkid|libselinux|libuuid|libbsd|libmd|libasound|libpulse[a-z-]*)\.so'
  mkdir -p "$PKG/lib"
  bundle_deps() {
    ldd "$1" | sed -n 's/^\s*\(\S*\) => \(\/\S*\) .*$/\1 \2/p' | while read -r name path; do
      name="${name##*/}"
      printf '%s\n' "$name" | grep -Eq "$SYSTEM" && continue
      [ -e "$PKG/lib/$name" ] && continue
      install -m 755 "$(readlink -f "$path")" "$PKG/lib/$name"
    done
  }
  # Read the dependencies from the build's own files: a copied plugin's relative RUNPATH (aqt's Qt
  # has $ORIGIN/../../lib) no longer reaches Qt's lib dir.
  bundle_deps "$BIN"
  bundle_deps "$GUI"
  for plugin in "$PKG"/plugins/*/*.so; do bundle_deps "$QT_PLUGINS/${plugin#"$PKG"/plugins/}"; done
  # Each bundled file finds the rest in lib/, whatever its own RUNPATH said.
  patchelf --set-rpath '$ORIGIN/lib' "$PKG/podrace-emu"
  patchelf --set-rpath '$ORIGIN/lib' "$PKG/podrace-dolphin"
  for lib in "$PKG"/lib/*.so*; do
    strip --strip-unneeded "$lib"
    patchelf --set-rpath '$ORIGIN' "$lib"
  done
  for plugin in "$PKG"/plugins/*/*.so; do
    strip --strip-unneeded "$plugin"
    patchelf --set-rpath '$ORIGIN/../../lib' "$plugin"
  done
  # Nothing may be left that only the build machine has.
  MISSING="$(for file in "$PKG/podrace-emu" "$PKG/podrace-dolphin" "$PKG"/lib/*.so* "$PKG"/plugins/*/*.so; do
    env -u LD_LIBRARY_PATH ldd "$file" | grep 'not found' || true
  done)"
  [ -z "$MISSING" ] || fail "the emulators' libraries don't resolve inside the package:
$MISSING"
  glibc_check "$PKG"/lib/*.so* "$PKG"/plugins/*/*.so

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
fi
[ -z "$(find "$PKG" -type l)" ] || fail "a symbolic link is left in $PKG"

cat >"$PKG/SOURCE.txt" <<EOF
Podrace $VERSION is free software under the GNU GPL v2 or later.
Source: https://github.com/ellierocks767/podrace/tree/podrace-v$VERSION

Built for Linux (x86-64) from commit $COMMIT$DIRTY. Podrace's emulator is based on YG Dolphin (Orca)
and the Dolphin emulator (https://github.com/dolphin-emu/dolphin). Needs glibc $GLIBC or newer,
Wayland or X11, and Vulkan or OpenGL.

Podrace Dolphin's window uses Qt $QT_VERSION (https://www.qt.io), unmodified, under the GNU LGPL v3
(LICENSES/LGPL-3.0-only.txt). Its libraries in lib/ and plugins/ can be replaced with any compatible
Qt 6 build; Qt's source is at https://download.qt.io/official_releases/qt/.

podrace-dxvk.dll is DXVK's 32-bit d3d9.dll, unmodified, under the zlib licence
(podrace-dxvk-LICENSE.txt). Source: https://github.com/doitsujin/dxvk.
EOF

# What the small update zip leaves out, for the launcher to check its own copy against, and
# LINK_COMPAT so compatible launcher-only hotfixes can apply silently on close without nagging.
(cd "$PKG" && find "${EMULATOR_PART[@]}" -type f | sort | xargs -d '\n' sha256sum) >"$PKG/emulator.sha256"
LINK_COMPAT="$(sed -n 's/^pub const LINK_COMPAT: u32 = \([0-9][0-9]*\);$/\1/p' "$ROOT/Launcher/proto/src/lib.rs" | head -n 1)"
[ -n "$LINK_COMPAT" ] || fail "no LINK_COMPAT in Launcher/proto/src/lib.rs"
printf '%s\n' "$LINK_COMPAT" >"$PKG/link-compat.txt"

ZIP="$OUT_DIR/podrace-$VERSION-linux-x64.zip"
UPDATE="$OUT_DIR/podrace-$VERSION-linux-x64-update.zip"
rm -f "$ZIP" "$UPDATE"
(cd "$STAGE" && zip -q -r -X "$ZIP" podrace)
EXCLUDE=()
for path in "${EMULATOR_PART[@]}"; do EXCLUDE+=("podrace/$path" "podrace/$path/*"); done
(cd "$STAGE" && zip -q -r -X "$UPDATE" podrace -x "${EXCLUDE[@]}")
rm -rf "$STAGE"
echo "podrace-package: $ZIP and $UPDATE (commit $COMMIT$DIRTY, glibc $GLIBC)"
sha256sum "$ZIP" "$UPDATE"
