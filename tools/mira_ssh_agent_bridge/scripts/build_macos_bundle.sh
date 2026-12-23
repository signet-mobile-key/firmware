#!/usr/bin/env bash
# Build the macOS app bundle containing the bridge and askpass helper.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO_ROOT="$(cd "$ROOT/../.." && pwd)"

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "ERROR: the app bundle script is for macOS (Apple Silicon primary)." >&2
  exit 1
fi
if ! command -v cargo >/dev/null 2>&1; then
  echo "ERROR: cargo is not installed (install Rust with rustup; no Homebrew required)." >&2
  exit 1
fi

BUNDLE_OUT="${1:-$REPO_ROOT/dist/SignetOneAgent.app}"
APP_BUNDLE="$BUNDLE_OUT"

echo "==> building MiraAskpass.app"
ASKPASS_APP="$REPO_ROOT/dist/MiraAskpass.app"
bash "$REPO_ROOT/tools/mira_askpass/scripts/build_app.sh" "$ASKPASS_APP"

echo "==> building mira-ssh-agent-bridge (release)"
(cd "$ROOT" && cargo build --release)
BRIDGE_BIN="$ROOT/target/release/mira-ssh-agent-bridge"
if [[ ! -x "$BRIDGE_BIN" ]]; then
  echo "ERROR: release bridge binary not found: $BRIDGE_BIN" >&2
  exit 1
fi

rm -rf "$APP_BUNDLE"
mkdir -p "$APP_BUNDLE/Contents/MacOS" "$APP_BUNDLE/Contents/Resources"
cp "$BRIDGE_BIN" "$APP_BUNDLE/Contents/MacOS/mira-ssh-agent-bridge"
cp "$ROOT/macos/Info.plist" "$APP_BUNDLE/Contents/Info.plist"
cp -R "$ASKPASS_APP" "$APP_BUNDLE/Contents/Resources/MiraAskpass.app"
chmod 0755 "$APP_BUNDLE/Contents/MacOS/mira-ssh-agent-bridge"

if command -v codesign >/dev/null 2>&1; then
  codesign --force --sign - "$APP_BUNDLE" >/dev/null 2>&1 || true
fi

echo "OK: bridge app bundle: $APP_BUNDLE"
echo "Run: \"$APP_BUNDLE/Contents/MacOS/mira-ssh-agent-bridge\" serve --control-url <headscale-url> ..."
echo "Askpass helper is bundled at Resources/MiraAskpass.app and found automatically."
