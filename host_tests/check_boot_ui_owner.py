#!/usr/bin/env python3
"""Guard the boot display state in main/app_main.c.

Boot must use the system-state API (network owner) rather than the app-owned
setter, which would stay active and mask network/OTA system states.
"""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / "main/app_main.c"

APP_BOOT = re.compile(r"\bsignet_ui_set_state\s*\(\s*SIGNET_STATE_BOOT\s*\)")
SYS_BOOT = re.compile(
    r"\bsignet_ui_set_system_state\s*\(\s*SIGNET_STATE_BOOT\s*\)"
)


def main() -> int:
    text = SOURCE.read_text(encoding="utf-8")
    text = re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)
    if APP_BOOT.search(text):
        print("ERROR: app_main.c uses app-owned signet_ui_set_state(SIGNET_STATE_BOOT)",
              file=sys.stderr)
        return 1
    if not SYS_BOOT.search(text):
        print("ERROR: app_main.c must call signet_ui_set_system_state(SIGNET_STATE_BOOT)",
              file=sys.stderr)
        return 1
    print("OK: app_main boots with system-state API (network owner)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
