#!/usr/bin/env bash
# Compile and run the portable host-side C tests under ASan/UBSan.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TESTS=("$ROOT"/host_tests/test_*.c)
if [ ! -e "${TESTS[0]}" ]; then
  echo "No host tests yet"
  exit 0
fi

BUILD_DIR="${TMPDIR:-/tmp}/mira_fw_host_tests"
mkdir -p "$BUILD_DIR"
INCLUDES=(-I"$ROOT/host_tests" -I"$ROOT/host_tests/stubs" -I"$ROOT/components/mira_ui/port")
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
for src in "$ROOT"/components/mira_config/src/*.c; do
  [ -f "$src" ] && SOURCES+=("$src")
done
for src in "$ROOT"/components/microlink_v6/src/ml_v6_policy.c; do
  [ -f "$src" ] && SOURCES+=("$src")
done
SOURCES+=("$ROOT/components/mira_ui/port/mira_ui_api.c")
SOURCES+=("$ROOT/host_tests/stubs/mira_ui_port_stub.c")

for test_src in "${TESTS[@]}"; do
  name="$(basename "$test_src" .c)"
  exe="$BUILD_DIR/$name"
  echo "==> host test: $name"
  gcc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -fno-omit-frame-pointer "${INCLUDES[@]}" "$test_src" "${SOURCES[@]}" -o "$exe"
  "$exe"
done
python3 "$ROOT/host_tests/check_nvs_security.py"
python3 "$ROOT/host_tests/check_ui_stack.py"
python3 "$ROOT/host_tests/check_boot_ui_owner.py"

echo "==> askpass particle metadata sync check"
python3 "$ROOT/tools/gen_glyphs.py" --check

echo "==> Rust SSH-agent bridge tests"
if ! command -v cargo >/dev/null 2>&1; then
  echo "ERROR: cargo is required for tools/mira_ssh_agent_bridge tests" >&2
  exit 1
fi
cargo test --quiet --manifest-path "$ROOT/tools/mira_ssh_agent_bridge/Cargo.toml"
echo "Host tests passed."
