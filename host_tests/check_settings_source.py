#!/usr/bin/env python3
"""Guard runtime LED brightness and config-driven quiet duration wiring."""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
LED_HEADER = ROOT / "components/signet_led/include/signet_led.h"
LED_SOURCE = ROOT / "components/signet_led/src/signet_led_esp.c"
LED_KCONFIG = ROOT / "components/signet_led/Kconfig"
NET_KCONFIG = ROOT / "components/signet_net/Kconfig"
APP_MAIN = ROOT / "main/app_main.c"


def strip_c_comments(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def function_body(text: str, name: str) -> str | None:
    match = re.search(
        rf"\bvoid\s+{re.escape(name)}\s*\(\s*unsigned\s+percent\s*\)\s*\{{",
        text,
    )
    if match is None:
        return None
    depth = 0
    for index in range(match.end() - 1, len(text)):
        char = text[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return text[match.end():index]
    return None


def main() -> int:
    errors: list[str] = []

    led_header_raw = LED_HEADER.read_text(encoding="utf-8")
    led_header = strip_c_comments(led_header_raw)
    led_source = strip_c_comments(LED_SOURCE.read_text(encoding="utf-8"))
    led_kconfig = LED_KCONFIG.read_text(encoding="utf-8")
    net_kconfig = NET_KCONFIG.read_text(encoding="utf-8")
    app_main = strip_c_comments(APP_MAIN.read_text(encoding="utf-8"))

    if not re.search(
        r"\bvoid\s+signet_led_set_brightness_percent\s*\(\s*unsigned\s+percent\s*\)\s*;",
        led_header,
    ):
        errors.append(
            "signet_led.h must declare "
            "void signet_led_set_brightness_percent(unsigned percent)"
        )

    setter_body = function_body(led_source, "signet_led_set_brightness_percent")
    if setter_body is None:
        errors.append(
            "signet_led_esp.c must implement "
            "signet_led_set_brightness_percent(unsigned percent)"
        )
    else:
        if not re.search(
            r"__atomic_store_n\s*\(\s*&s_max_brightness\b|_Atomic\b", setter_body
        ):
            errors.append(
                "signet_led_set_brightness_percent must store brightness "
                "atomically"
            )
        if not re.search(r"\bif\s*\(\s*percent\s*>\s*100u?\s*\)", setter_body):
            errors.append(
                "signet_led_set_brightness_percent must clamp percent above 100"
            )
        if "signet_led_brightness_from_percent" not in setter_body:
            errors.append(
                "signet_led_set_brightness_percent must convert percent via "
                "signet_led_brightness_from_percent"
            )
        if not re.search(r"#\s*if\s+CONFIG_SIGNET_LED_ENABLED", setter_body):
            errors.append(
                "signet_led_set_brightness_percent must be a no-op in "
                "disabled LED builds"
            )

    if not re.search(
        r"__atomic_load_n\s*\(\s*&s_max_brightness\b|"
        r"(?:const\s+)?_Atomic\b[^;]*\bs_max_brightness\b",
        led_source,
    ):
        errors.append(
            "LED render task must load runtime brightness atomically"
        )
    if "signet_led_brightness_from_percent" not in led_source:
        errors.append(
            "signet_led_esp.c must convert brightness through "
            "signet_led_brightness_from_percent"
        )

    defaults_pos = app_main.find("signet_config_defaults(&cfg)")
    load_pos = app_main.find("signet_config_nvs_load(&cfg)")
    setter_match = re.search(
        r"signet_led_set_brightness_percent\s*\(\s*cfg\.led_brightness\s*\)",
        app_main,
    )
    if defaults_pos < 0 or load_pos < 0:
        errors.append("app_main.c must initialize and load signet_config_t")
    elif setter_match is None:
        errors.append(
            "app_main.c must call "
            "signet_led_set_brightness_percent(cfg.led_brightness)"
        )
    elif setter_match.start() < load_pos or setter_match.start() < defaults_pos:
        errors.append(
            "app_main.c must apply runtime LED brightness after config "
            "defaults and NVS load"
        )

    grace_call = re.search(
        r"signet_quiet_grace_ms\s*\(\s*cfg\.quiet_enabled\s*,\s*"
        r"cfg\.quiet_grace_seconds\s*\)",
        app_main,
    )
    if grace_call is None:
        errors.append(
            "app_main.c must compute quiet grace with "
            "signet_quiet_grace_ms(cfg.quiet_enabled, cfg.quiet_grace_seconds)"
        )
    if "CONFIG_SIGNET_QUIET_GRACE_MS" in app_main:
        errors.append(
            "app_main.c must not reference CONFIG_SIGNET_QUIET_GRACE_MS"
        )

    if re.search(r"\bSIGNET_QUIET_GRACE_MS\b", net_kconfig):
        errors.append(
            "components/signet_net/Kconfig must not define "
            "SIGNET_QUIET_GRACE_MS"
        )

    led_header_lower = led_header_raw.lower()
    if "network online" not in led_header_lower or "display off" not in led_header_lower:
        errors.append(
            "signet_led.h quiet wording must say display off/network online"
        )
    if re.search(
        r"station\s+(?:stopped|off|down)|stops?\s+station|stopping\s+station",
        led_header_lower,
    ):
        errors.append(
            "signet_led.h quiet wording must not claim station networking stops"
        )

    led_kconfig_norm = " ".join(led_kconfig.lower().split())
    for phrase in (
        "pre-config boot fallback",
        "overridden",
        "schema-v5",
        "led_brightness",
    ):
        if phrase not in led_kconfig_norm:
            errors.append(
                "components/signet_led/Kconfig help must state "
                "CONFIG_SIGNET_LED_MAX_BRIGHTNESS is the pre-config boot "
                "fallback overridden by schema-v5 led_brightness "
                f"(missing {phrase!r})"
            )

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print("OK: runtime settings wiring guarded")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
