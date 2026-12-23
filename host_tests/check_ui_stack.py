#!/usr/bin/env python3
"""Check that the portable UI core keeps per-call stack usage bounded.

The signet_ui render task runs with a 4096-byte stack on the ESP32-S3, so the
portable core must not put large pixel buffers on the stack.
"""
from __future__ import annotations

import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / "components/signet_ui/core/signet_ui_core.c"
MAX_STACK_BYTES = 1024


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="signet_ui_stack_") as tmp:
        out = pathlib.Path(tmp) / "signet_ui_core.o"
        cmd = [
            "gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fstack-usage",
            f"-I{ROOT / 'host_tests/stubs'}",
            f"-I{ROOT / 'components/signet_ui/include'}",
            f"-I{ROOT / 'components/signet_ui/core'}",
            f"-I{ROOT / 'components/signet_ui/glyphs'}",
            "-c", str(SOURCE), "-o", str(out),
        ]
        subprocess.run(cmd, check=True)
        usage_files = list(pathlib.Path(tmp).glob("*.su"))
        if not usage_files:
            print("ERROR: gcc did not emit stack usage data", file=sys.stderr)
            return 1
        largest = (0, "unknown")
        for line in usage_files[0].read_text(encoding="utf-8").splitlines():
            parts = line.split("\t")
            if len(parts) < 2:
                continue
            func = parts[0].rsplit(":", 1)[-1]
            try:
                size = int(parts[1])
            except ValueError:
                continue
            if size > largest[0]:
                largest = (size, func)
        if largest[0] > MAX_STACK_BYTES:
            print(
                f"ERROR: {largest[1]} uses {largest[0]} bytes of stack "
                f"(limit {MAX_STACK_BYTES})",
                file=sys.stderr,
            )
            return 1
    print(f"OK: signet_ui_core max stack {largest[0]} bytes ({largest[1]})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
