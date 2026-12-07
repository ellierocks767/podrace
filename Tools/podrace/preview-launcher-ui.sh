#!/usr/bin/env bash
# Renders headless PNG previews of key launcher views (network_settings.png, room_host.png,
# room_guest.png) without opening a window, for quick local and agent visual checks.
#
#   Tools/podrace/preview-launcher-ui.sh [OUT_DIR]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:-/tmp/podrace-ui-preview}"
PODRACE_UI_SNAPSHOT_DIR="$OUT" cargo test --manifest-path "$ROOT/Launcher/Cargo.toml" \
  ui::tests::render_ui_previews -- --ignored --nocapture
ls -lh "$OUT"/*.png
