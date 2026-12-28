#!/usr/bin/env python3
"""Guard station-mode Wi-Fi latency settings in signet_net."""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
WIFI_SOURCE = ROOT / "components/signet_net/src/wifi_sta.c"


def main() -> int:
    text = WIFI_SOURCE.read_text(encoding="utf-8")
    text = re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)
    start = text.find("esp_wifi_start()")
    ps_none = text.find("esp_wifi_set_ps(WIFI_PS_NONE)")
    if start < 0:
        print("ERROR: wifi_sta.c does not start station Wi-Fi", file=sys.stderr)
        return 1
    if ps_none < 0:
        print("ERROR: wifi_sta.c must disable station Wi-Fi power save "
              "(esp_wifi_set_ps(WIFI_PS_NONE)) so inbound TCP/UDP is not "
              "delayed until DTIM", file=sys.stderr)
        return 1
    if ps_none < start:
        print("ERROR: wifi_sta.c must disable Wi-Fi power save after "
              "esp_wifi_start()", file=sys.stderr)
        return 1
    print("OK: station Wi-Fi disables modem power save")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
