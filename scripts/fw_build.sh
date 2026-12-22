#!/usr/bin/env bash
# Build the ESP32-S3 firmware with the pinned ESP-IDF environment and emit the
# merged browser-flash image + manifest consumed by the static site.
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
SITE_FW="$ROOT/../site/firmware"
mkdir -p "$SITE_FW"

MERGED="$ROOT/build/mira_one_merged.bin"
idf.py -C "$ROOT" merge-bin -o "$MERGED"

BIN_NAME="mira_one-${VERSION}.bin"
cp "$MERGED" "$SITE_FW/$BIN_NAME"

python3 - "$SITE_FW" "$VERSION" "$BIN_NAME" <<'PY'
import json
import pathlib
import sys

out = pathlib.Path(sys.argv[1])
version, bin_name = sys.argv[2], sys.argv[3]
manifest = {
    "name": "MIRA ONE",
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

echo "Merged image: $SITE_FW/$BIN_NAME ($(wc -c < "$SITE_FW/$BIN_NAME") bytes)"
