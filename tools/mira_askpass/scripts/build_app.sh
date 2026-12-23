#!/usr/bin/env bash
# Build the minimal native macOS askpass helper app bundle.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO_ROOT="$(cd "$ROOT/../.." && pwd)"

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "ERROR: MiraAskpass UI requires macOS with Swift/AppKit (SwiftUI)." >&2
  echo "       Linux still runs python3 tools/gen_glyphs.py --check for metadata sync." >&2
  exit 1
fi

if ! command -v swift >/dev/null 2>&1; then
  echo "ERROR: swift is not installed; install Xcode Command Line Tools." >&2
  exit 1
fi

APP_OUT="${1:-$REPO_ROOT/dist/MiraAskpass.app}"
echo "==> building MiraAskpass (release)"
(cd "$ROOT" && swift build -c release --product MiraAskpass)
BIN_DIR="$(cd "$ROOT" && swift build -c release --show-bin-path)"
HELPER_BIN="$BIN_DIR/MiraAskpass"
if [[ ! -x "$HELPER_BIN" ]]; then
  echo "ERROR: release helper binary not found: $HELPER_BIN" >&2
  exit 1
fi

rm -rf "$APP_OUT"
mkdir -p "$APP_OUT/Contents/MacOS" "$APP_OUT/Contents/Resources"
cp "$HELPER_BIN" "$APP_OUT/Contents/MacOS/MiraAskpass"
cp "$ROOT/Info.plist" "$APP_OUT/Contents/Info.plist"
chmod 0755 "$APP_OUT/Contents/MacOS/MiraAskpass"

if command -v codesign >/dev/null 2>&1; then
  codesign --force --sign - "$APP_OUT" >/dev/null 2>&1 || true
fi

echo "OK: askpass app bundle: $APP_OUT"
