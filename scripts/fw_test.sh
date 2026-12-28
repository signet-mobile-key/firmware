#!/usr/bin/env bash
# Compile and run the portable host-side C tests under ASan/UBSan.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TESTS=("$ROOT"/host_tests/test_*.c)
if [ ! -e "${TESTS[0]}" ]; then
  echo "No host tests yet"
  exit 0
fi

BUILD_DIR="${TMPDIR:-/tmp}/signet_fw_host_tests"
mkdir -p "$BUILD_DIR"
INCLUDES=(-I"$ROOT/host_tests" -I"$ROOT/host_tests/stubs" -I"$ROOT/components/signet_ui/port")
SOURCES=()
for dir in "$ROOT"/components/*; do
  [ -d "$dir/include" ] && INCLUDES+=(-I"$dir/include")
  [ -d "$dir/core" ] && INCLUDES+=(-I"$dir/core")
  [ -d "$dir/glyphs" ] && INCLUDES+=(-I"$dir/glyphs")
  for src in "$dir"/*.c "$dir"/core/*.c "$dir"/glyphs/*.c; do
    [ -f "$src" ] && SOURCES+=("$src")
  done
done
# Portable config sources only; other components keep ESP-IDF code in src/.
for src in "$ROOT"/components/signet_config/src/*.c; do
  [ -f "$src" ] && SOURCES+=("$src")
done
# Config NVS port is host-tested against the in-memory nvs.h stub.
SOURCES+=("$ROOT/components/signet_config/port/signet_config_nvs.c")
SOURCES+=("$ROOT/host_tests/stubs/nvs_stub.c")
for src in "$ROOT"/components/microlink_v6/src/ml_v6_policy.c; do
  [ -f "$src" ] && SOURCES+=("$src")
done
SOURCES+=("$ROOT/components/signet_ui/port/signet_ui_api.c")
SOURCES+=("$ROOT/host_tests/stubs/signet_ui_port_stub.c")

for test_src in "${TESTS[@]}"; do
  name="$(basename "$test_src" .c)"
  exe="$BUILD_DIR/$name"
  echo "==> host test: $name"
  gcc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -fno-omit-frame-pointer "${INCLUDES[@]}" "$test_src" "${SOURCES[@]}" -o "$exe"
  "$exe"
done
python3 "$ROOT/host_tests/test_device_web.py"
python3 "$ROOT/host_tests/test_firmware_release.py"
python3 "$ROOT/host_tests/check_nvs_security.py"
python3 "$ROOT/host_tests/check_ui_stack.py"
python3 "$ROOT/host_tests/check_boot_ui_owner.py"
python3 "$ROOT/host_tests/check_net_source.py"
python3 "$ROOT/host_tests/check_settings_source.py"
python3 "$ROOT/host_tests/check_api_docs.py"
python3 "$ROOT/host_tests/check_portal_ui.py"
python3 "$ROOT/host_tests/check_identity_source.py"

echo "==> firmware glyph metadata check"
python3 "$ROOT/tools/gen_glyphs.py" --check

echo "Host tests passed."
