#!/usr/bin/env python3
"""Verify that the NVS encryption build settings are present and consistent."""
from __future__ import annotations

import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
REQUIRED = {
    "CONFIG_NVS_ENCRYPTION": "y",
    "CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC": "y",
    "CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID": "0",
}


def parse_config(path: pathlib.Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        values[key] = value
    return values


def main() -> int:
    failed = False
    for name in ("sdkconfig.defaults", "sdkconfig"):
        path = ROOT / name
        if name == "sdkconfig" and not path.exists():
            continue
        config = parse_config(path)
        for key, expected in REQUIRED.items():
            actual = config.get(key)
            if actual != expected:
                print(f"{name}: expected {key}={expected}, got {actual!r}", file=sys.stderr)
                failed = True
        if config.get("CONFIG_NVS_SEC_KEY_PROTECT_USING_FLASH_ENC") == "y":
            print(f"{name}: NVS key protection must use HMAC, not flash encryption",
                  file=sys.stderr)
            failed = True
    if failed:
        return 1
    print("OK: HMAC-based NVS encryption enabled in sdkconfig.defaults and local sdkconfig")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
