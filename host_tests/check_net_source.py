#!/usr/bin/env python3
"""Guard station Wi-Fi latency settings and setup SoftAP config wiring."""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
WIFI_SOURCE = ROOT / "components/signet_net/src/wifi_sta.c"
SOFTAP_SOURCE = ROOT / "components/signet_net/src/softap.c"
NET_KCONFIG = ROOT / "components/signet_net/Kconfig"


def strip_c_comments(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def case_body(text: str, label: str) -> str | None:
    match = re.search(
        rf"\bcase\s+{re.escape(label)}\s*:(.*?)"
        rf"(?=\bcase\s+|\bdefault\s*:|\}})",
        text,
        flags=re.S,
    )
    return match.group(1) if match else None


def check_softap(softap_text: str, kconfig: str) -> list[str]:
    errors: list[str] = []
    for field_name in ("setup_ap_ssid", "setup_ap_password", "setup_ap_security"):
        if not re.search(rf"\b{field_name}\b", softap_text):
            errors.append(f"softap.c must apply config field {field_name}")
    if not re.search(r"\bsignet_net_resolve_setup_ssid\s*\(", softap_text):
        errors.append(
            "softap.c must resolve custom/auto setup SSID with "
            "signet_net_resolve_setup_ssid"
        )
    if not re.search(r"\bsignet_config_defaults\s*\(", softap_text):
        errors.append(
            "softap.c must fall back to signet_config_defaults for missing "
            "or invalid setup AP fields"
        )
    if "CONFIG_SIGNET_SETUP_AP_PASSPHRASE" in softap_text:
        errors.append(
            "softap.c must not use the hardcoded "
            "CONFIG_SIGNET_SETUP_AP_PASSPHRASE build setting"
        )
    if not re.search(r"<\s*8\s*\|\|[^;]*>\s*63", softap_text):
        errors.append("softap.c must validate setup AP password length 8-63")
    if "0x20" not in softap_text or "0x7e" not in softap_text:
        errors.append("softap.c must validate printable setup AP fields")
    if not re.search(r"\bSIGNET_AP_SECURITY_WPA3_PSK\b", softap_text):
        errors.append("softap.c must reject setup AP security modes above WPA3")
    modes = (
        ("SIGNET_AP_SECURITY_WPA2_PSK", "WIFI_AUTH_WPA2_PSK", "false"),
        ("SIGNET_AP_SECURITY_WPA2_WPA3_PSK", "WIFI_AUTH_WPA2_WPA3_PSK", "true"),
        ("SIGNET_AP_SECURITY_WPA3_PSK", "WIFI_AUTH_WPA3_PSK", "true"),
    )
    for label, authmode, pmf_required in modes:
        body = case_body(softap_text, label)
        if body is None:
            errors.append(f"softap.c must handle {label}")
            continue
        if not re.search(rf"\bauthmode\s*=\s*{re.escape(authmode)}\b", body):
            errors.append(f"softap.c must map {label} to {authmode}")
        if not re.search(r"\.pmf_cfg\.capable\s*=\s*true\b", body):
            errors.append(f"softap.c must set pmf capable=true for {label}")
        if not re.search(
            rf"\.pmf_cfg\.required\s*=\s*{re.escape(pmf_required)}\b", body
        ):
            errors.append(
                f"softap.c must set pmf required={pmf_required} for {label}"
            )
    kconfig_block = re.search(
        r"config\s+SIGNET_SETUP_AP_PASSPHRASE\b(.*?)(?=\n\s*config\s|\Z)",
        kconfig,
        flags=re.S,
    )
    if kconfig_block is None or not re.search(
        r'^\s*default\s+"signetone-setup"\s*$',
        kconfig_block.group(1),
        flags=re.M,
    ):
        errors.append(
            'signet_net/Kconfig SIGNET_SETUP_AP_PASSPHRASE default must remain '
            '"signetone-setup"'
        )
    return errors


def main() -> int:
    errors: list[str] = []
    text = strip_c_comments(WIFI_SOURCE.read_text(encoding="utf-8"))
    start = text.find("esp_wifi_start()")
    ps_none = text.find("esp_wifi_set_ps(WIFI_PS_NONE)")
    if start < 0:
        errors.append("wifi_sta.c does not start station Wi-Fi")
    if ps_none < 0:
        errors.append(
            "wifi_sta.c must disable station Wi-Fi power save "
            "(esp_wifi_set_ps(WIFI_PS_NONE)) so inbound TCP/UDP is not "
            "delayed until DTIM"
        )
    elif start >= 0 and ps_none < start:
        errors.append(
            "wifi_sta.c must disable Wi-Fi power save after esp_wifi_start()"
        )

    softap_text = strip_c_comments(SOFTAP_SOURCE.read_text(encoding="utf-8"))
    kconfig = NET_KCONFIG.read_text(encoding="utf-8")
    errors.extend(check_softap(softap_text, kconfig))

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print("OK: station Wi-Fi power save and setup SoftAP config guarded")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
