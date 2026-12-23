#!/usr/bin/env bash
# Development launcher for macOS: builds release bridge + askpass if needed and runs it.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO_ROOT="$(cd "$ROOT/../.." && pwd)"

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "ERROR: run_macos.sh is for macOS." >&2
  exit 1
fi
if ! command -v cargo >/dev/null 2>&1; then
  echo "ERROR: cargo is not installed." >&2
  exit 1
fi

(cd "$ROOT" && cargo build --release)
BRIDGE="$ROOT/target/release/mira-ssh-agent-bridge"
ASKPASS="${MIRA_ASKPASS_BIN:-$REPO_ROOT/tools/mira_askpass/.build/release/MiraAskpass}"
if [[ ! -x "$ASKPASS" ]]; then
  bash "$REPO_ROOT/tools/mira_askpass/scripts/build_app.sh" "$REPO_ROOT/dist/MiraAskpass.app"
  ASKPASS="$REPO_ROOT/dist/MiraAskpass.app/Contents/MacOS/MiraAskpass"
fi

ARGS=("$@")
HAS_ASKPASS=0
for arg in "$@"; do
  case "$arg" in
    --askpass|--askpass=*)
      HAS_ASKPASS=1
      break
      ;;
  esac
done
if [[ "$HAS_ASKPASS" -eq 0 && -x "$ASKPASS" ]]; then
  ARGS+=(--askpass "$ASKPASS")
fi
exec "$BRIDGE" "${ARGS[@]}"
