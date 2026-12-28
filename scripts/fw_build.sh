#!/usr/bin/env bash
# Build the ESP32-S3 firmware with the pinned ESP-IDF environment and emit the
# merged browser-flash image, app-only OTA image, and manifest into dist/
# (ignored). The site and companion consume these build artifacts; they are not
# committed.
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
APP_IMAGE="$ROOT/build/signet_one.bin"
idf.py -C "$ROOT" merge-bin -o "$MERGED"

BIN_NAME="signet_one-${VERSION}.bin"
OTA_NAME="signet_one-${VERSION}-ota.bin"
cp "$MERGED" "$DIST/$BIN_NAME"
cp "$APP_IMAGE" "$DIST/$OTA_NAME"

python3 "$ROOT/scripts/firmware_release.py" write-manifest \
  "$DIST" "$VERSION" "$BIN_NAME" "$OTA_NAME"
python3 "$ROOT/scripts/firmware_release.py" verify \
  "$DIST" "$VERSION" "$BIN_NAME" "$OTA_NAME"

echo "Merged image: $DIST/$BIN_NAME ($(wc -c < "$DIST/$BIN_NAME") bytes)"
echo "OTA app image: $DIST/$OTA_NAME ($(wc -c < "$DIST/$OTA_NAME") bytes)"
echo "Site/OTA manifest: $DIST/manifest.json"
