#!/usr/bin/env bash
# Build the ESP32-S3 firmware with the pinned ESP-IDF environment and emit the
# merged browser-flash image + manifest into dist/ (ignored). The site repo
# consumes these as build artifacts; they are not committed.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ENV_FILE="$ROOT/scripts/idf_env.sh"
if [ ! -f "$ENV_FILE" ]; then
  echo "ERROR: $ENV_FILE is missing; run 'bash scripts/setup_esp_idf.sh' first" >&2
  exit 1
fi
# shellcheck disable=SC1090
source "$ENV_FILE"

if [ ! -f "$ROOT/sdkconfig" ]; then
  idf.py -C "$ROOT" set-target esp32s3
fi
idf.py -C "$ROOT" build

VERSION="$(tr -d '[:space:]' < "$ROOT/version.txt")"
DIST="$ROOT/dist"
mkdir -p "$DIST"

MERGED="$ROOT/build/signet_one_merged.bin"
idf.py -C "$ROOT" merge-bin -o "$MERGED"

BIN_NAME="signet_one-${VERSION}.bin"
cp "$MERGED" "$DIST/$BIN_NAME"

python3 - "$DIST" "$VERSION" "$BIN_NAME" <<'PY'
import json
import pathlib
import sys

out = pathlib.Path(sys.argv[1])
version, bin_name = sys.argv[2], sys.argv[3]
manifest = {
    "name": "Signet One",
    "version": version,
    "new_install_prompt_erase": True,
    "builds": [
        {
            "chipFamily": "ESP32-S3",
            "parts": [{"path": bin_name, "offset": 0}],
        }
    ],
}
(out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
PY

echo "Merged image: $DIST/$BIN_NAME ($(wc -c < "$DIST/$BIN_NAME") bytes)"
echo "Site manifest: $DIST/manifest.json"
