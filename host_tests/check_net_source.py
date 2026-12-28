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
NET_SERVICE_SOURCE = ROOT / "components/signet_net/src/net_service.c"
NET_LOGIC_HEADER = ROOT / "components/signet_net/core/signet_net_logic.h"
NET_LOGIC_SOURCE = ROOT / "components/signet_net/core/signet_net_logic.c"
APP_MAIN_SOURCE = ROOT / "main/app_main.c"
PORTAL_SOURCE = ROOT / "components/signet_net/src/http_portal.c"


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


def function_body(text: str, name: str) -> str | None:
    match = re.search(
        rf"\b{re.escape(name)}\s*\([^;{{}}]*\)\s*\{{", text, flags=re.S
    )
    if match is None:
        return None
    depth = 0
    start = match.end() - 1
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start + 1 : i]
    return None


def check_factory_reset(
    logic_header: str,
    logic_source: str,
    net_service: str,
    app_main: str,
) -> list[str]:
    errors: list[str] = []

    for constant, value in (
        ("SIGNET_BOOT_SETUP_HOLD_MS", "3000u"),
        ("SIGNET_BOOT_RESET_HOLD_MS", "8000u"),
    ):
        if not re.search(
            rf"#\s*define\s+{constant}\s+{value}\b", logic_header
        ):
            errors.append(f"signet_net_logic.h must define {constant} as {value}")
    if not re.search(
        r"\bsignet_boot_button_update_hold\s*\(", logic_header
    ):
        errors.append(
            "signet_net_logic.h must declare signet_boot_button_update_hold"
        )
    update_body = function_body(logic_source, "signet_boot_button_update")
    if update_body is None or not re.search(
        r"\bsignet_boot_button_update_hold\s*\([^;]*SIGNET_BOOT_SETUP_HOLD_MS",
        update_body,
        flags=re.S,
    ):
        errors.append(
            "signet_boot_button_update must delegate to "
            "signet_boot_button_update_hold with SIGNET_BOOT_SETUP_HOLD_MS"
        )

    boot_body = function_body(net_service, "boot_watch_task")
    if boot_body is None:
        errors.append("net_service.c must define boot_watch_task")
    else:
        for call in (
            "signet_boot_button_update_hold",
            "signet_net_setup_active",
            "signet_net_request_factory_reset",
            "signet_boot_request_setup",
        ):
            if not re.search(rf"\b{call}\s*\(", boot_body):
                errors.append(f"boot_watch_task must call {call}")
        if "SIGNET_BOOT_SETUP_HOLD_MS" not in boot_body:
            errors.append("boot_watch_task must use the 3 s setup hold threshold")
        if "SIGNET_BOOT_RESET_HOLD_MS" not in boot_body:
            errors.append("boot_watch_task must use the 8 s reset hold threshold")
        if not re.search(
            r"\?\s*SIGNET_BOOT_RESET_HOLD_MS\s*:\s*SIGNET_BOOT_SETUP_HOLD_MS",
            boot_body,
        ):
            errors.append(
                "boot_watch_task must map setup-active to 8 s reset and "
                "inactive to 3 s setup"
            )
        if not re.search(
            r"if\s*\(\s*active\s*\)\s*\{[^{}]*"
            r"\bsignet_net_request_factory_reset\s*\(",
            boot_body,
            flags=re.S,
        ):
            errors.append(
                "boot_watch_task must request factory reset while setup is active"
            )
        if not re.search(
            r"else\s*\{[^{}]*\bsignet_boot_request_setup\s*\(",
            boot_body,
            flags=re.S,
        ):
            errors.append(
                "boot_watch_task must request setup only while setup is inactive"
            )

    if "nvs_erase_all" in net_service:
        errors.append(
            "net_service.c must not use namespace-only nvs_erase_all for "
            "factory reset"
        )

    timer_body = function_body(net_service, "factory_reset_timer_cb")
    if timer_body is None or not re.search(
        r"\bsignet_net_request_factory_reset\s*\(", timer_body
    ):
        errors.append(
            "factory_reset_timer_cb must only post the deferred factory reset "
            "request"
        )
    elif re.search(r"\b(nvs_flash_erase|esp_restart)\b", timer_body):
        errors.append(
            "factory reset timer must not erase NVS or restart directly"
        )

    schedule_body = function_body(
        net_service, "signet_net_schedule_factory_reset"
    )
    if schedule_body is None:
        errors.append(
            "net_service.c must define signet_net_schedule_factory_reset"
        )
    elif re.search(r"\b(nvs_flash_erase|esp_restart)\b", schedule_body):
        errors.append(
            "signet_net_schedule_factory_reset must defer erase/restart"
        )

    perform_body = function_body(
        net_service, "signet_net_perform_factory_reset"
    )
    if perform_body is None:
        errors.append(
            "net_service.c must define signet_net_perform_factory_reset"
        )
    else:
        for call in (
            "signet_net_stop_setup",
            "signet_net_stop_station",
            "signet_http_portal_stop",
            "signet_https_portal_stop",
        ):
            if not re.search(rf"\b{call}\s*\(", perform_body):
                errors.append(
                    f"signet_net_perform_factory_reset must call {call}"
                )
        erase = re.search(r"\bnvs_flash_erase\s*\(\s*\)", perform_body)
        if erase is None:
            errors.append(
                "signet_net_perform_factory_reset must call full "
                "nvs_flash_erase()"
            )
        restart = re.search(r"\besp_restart\s*\(\s*\)", perform_body)
        if restart is None:
            errors.append(
                "signet_net_perform_factory_reset must call esp_restart()"
            )
        if erase is not None and restart is not None:
            if erase.start() > restart.start():
                errors.append(
                    "signet_net_perform_factory_reset must erase NVS before "
                    "restart"
                )
            tail = perform_body[erase.end() :]
            if not re.search(r"\bvTaskDelay\s*\(", tail):
                errors.append(
                    "signet_net_perform_factory_reset must wait briefly after "
                    "NVS erase"
                )
            if re.search(
                r"\b(nvs_set_[a-z0-9_]+|nvs_commit|nvs_open|nvs_erase_key|"
                r"signet_config_nvs_save)\b",
                tail,
            ):
                errors.append(
                    "signet_net_perform_factory_reset must not save NVS after "
                    "erase"
                )

    factory_check = re.search(
        r"if\s*\(\s*signet_net_factory_reset_requested\s*\(\s*\)\s*\)\s*"
        r"\{([^{}]*)\}",
        app_main,
        flags=re.S,
    )
    if factory_check is None:
        errors.append(
            "app_main.c main loop must consume signet_net_factory_reset_requested"
        )
    else:
        body = factory_check.group(1)
        clear = re.search(
            r"\bsignet_net_clear_factory_reset_request\s*\(", body
        )
        perform = re.search(
            r"\bsignet_net_perform_factory_reset\s*\(", body
        )
        if clear is None or perform is None:
            errors.append(
                "app_main.c must clear the factory reset request and call "
                "signet_net_perform_factory_reset"
            )
        elif clear.start() > perform.start():
            errors.append(
                "app_main.c must clear the factory reset request before "
                "performing it"
            )
        setup_check = re.search(
            r"\bsignet_boot_setup_requested\s*\(", app_main
        )
        if setup_check is not None and factory_check.start() > setup_check.start():
            errors.append(
                "app_main.c must check factory reset request before setup request"
            )
    return errors


def check_portal_factory_reset(portal_text: str) -> list[str]:
    errors: list[str] = []

    route_matches = list(
        re.finditer(
            r'\{\s*"/api/factory-reset"\s*,\s*HTTP_POST\s*,\s*'
            r"factory_reset_post\s*,\s*(true|false)\s*\}",
            portal_text,
        )
    )
    if len(route_matches) != 1 or route_matches[0].group(1) != "true":
        errors.append(
            "register_portal_routes must define exactly one normal-only "
            "POST /api/factory-reset -> factory_reset_post"
        )
    else:
        wildcard = re.search(r'\{\s*"/api/\*"', portal_text)
        if wildcard and route_matches[0].start() >= wildcard.start():
            errors.append(
                "POST /api/factory-reset route must precede /api/*"
            )

    body = function_body(portal_text, "factory_reset_post")
    if body is None:
        errors.append("http_portal.c must define factory_reset_post")
        return errors

    if not re.search(
        r"if\s*\(\s*!guard_request\s*\(\s*req\s*\)\s*\)\s*"
        r"return\s+ESP_OK\s*;",
        body,
    ):
        errors.append("factory_reset_post must call guard_request(req)")
    if not re.search(
        r"if\s*\(\s*!require_post_protection\s*\(\s*req\s*\)\s*\)\s*"
        r"return\s+send_forbidden\s*\(\s*req\s*\)\s*;",
        body,
    ):
        errors.append(
            "factory_reset_post must call require_post_protection(req) and "
            "return 403"
        )
    if not re.search(
        r"if\s*\(\s*!is_normal_request\s*\(\s*req\s*\)\s*\)\s*\{?\s*"
        r"return\s+send_forbidden\s*\(\s*req\s*\)\s*;",
        body,
    ):
        errors.append(
            "factory_reset_post must reject setup-portal requests with 403"
        )
    tailnet = re.search(
        r"if\s*\(\s*!tailnet_peer_allowed\s*\(\s*"
        r"httpd_req_to_sockfd\s*\(\s*req\s*\)\s*\)\s*\)",
        body,
    )
    if tailnet is None:
        errors.append(
            "factory_reset_post must require tailnet_peer_allowed("
            "httpd_req_to_sockfd(req)) directly"
        )
    else:
        tailnet_window = body[tailnet.start() : tailnet.start() + 400]
        if not re.search(r"403 Forbidden", tailnet_window):
            errors.append(
                "factory_reset_post must return 403 for non-tailnet peers"
            )
    if "web_tailnet_only" in body:
        errors.append(
            "factory_reset_post tailnet check must be independent of "
            "web_tailnet_only"
        )
    if not re.search(r"\bsignet_portal_busy_active\s*\(", body):
        errors.append(
            "factory_reset_post must reject busy portal operations"
        )
    if "409 Conflict" not in body:
        errors.append(
            "factory_reset_post must return 409 Conflict when the portal is busy"
        )
    read_body = re.search(
        r"if\s*\(\s*!read_body\s*\(\s*req\s*,\s*&body\s*\)\s*\)", body
    )
    if read_body is None:
        errors.append("factory_reset_post must read the request body")
    confirm_decl = re.search(
        r'const\s+char\s+(\w+)\s*\[\s*\]\s*=\s*'
        r'"\{\\"confirm\\":\\"factory-reset\\"\}"\s*;',
        body,
    )
    if confirm_decl is None:
        errors.append(
            "factory_reset_post must define an expected body constant equal "
            'to {"confirm":"factory-reset"}'
        )
    else:
        confirm_var = re.escape(confirm_decl.group(1))
        size_expr = (
            rf"sizeof(?:\s*\(\s*)?\s*{confirm_var}(?:\s*\))?\s*-\s*1u?"
        )
        if not re.search(rf"req->content_len\s*==\s*{size_expr}", body):
            errors.append(
                "factory_reset_post must require req->content_len to equal "
                "the exact confirmation length"
            )
        if not re.search(
            rf"\bmemcmp\s*\(\s*body\s*,\s*{confirm_var}\s*,\s*{size_expr}\s*\)"
            r"\s*==\s*0",
            body,
        ):
            errors.append(
                "factory_reset_post must compare req->content_len bytes with "
                "memcmp() against the exact confirmation body"
            )
    if re.search(r"\b(strcmp|strstr|strncmp|strcasecmp)\s*\(", body):
        errors.append(
            "factory_reset_post confirmation must not use NUL-terminated "
            "string comparison"
        )
    if r'{\"ok\":true,\"factory_reset\":true,\"reboot\":true}' not in body:
        errors.append(
            "factory_reset_post must return "
            '{"ok":true,"factory_reset":true,"reboot":true}'
        )
    schedule = re.search(
        r"\bsignet_net_schedule_factory_reset\s*\(\s*500\s*\)\s*;", body
    )
    if schedule is None:
        errors.append(
            "factory_reset_post must call signet_net_schedule_factory_reset(500)"
        )
    if re.search(
        r"\b(nvs_flash_erase|nvs_erase_all|esp_restart|"
        r"signet_net_perform_factory_reset|signet_net_request_factory_reset|"
        r"signet_net_schedule_reboot)\b",
        body,
    ):
        errors.append(
            "factory_reset_post must schedule the deferred reset instead of "
            "erasing NVS or restarting directly"
        )
    success = body.find(r'{\"ok\":true,\"factory_reset\":true,\"reboot\":true}')
    if schedule is not None and success != -1 and success >= schedule.start():
        errors.append(
            "factory_reset_post must send the success response before "
            "scheduling the deferred factory reset"
        )
    if tailnet is not None and read_body is not None and tailnet.start() > read_body.start():
        errors.append(
            "factory_reset_post must enforce the tailnet peer check before "
            "reading the request body"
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
    errors.extend(
        check_factory_reset(
            strip_c_comments(NET_LOGIC_HEADER.read_text(encoding="utf-8")),
            strip_c_comments(NET_LOGIC_SOURCE.read_text(encoding="utf-8")),
            strip_c_comments(NET_SERVICE_SOURCE.read_text(encoding="utf-8")),
            strip_c_comments(APP_MAIN_SOURCE.read_text(encoding="utf-8")),
        )
    )
    errors.extend(
        check_portal_factory_reset(
            strip_c_comments(PORTAL_SOURCE.read_text(encoding="utf-8"))
        )
    )

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print(
        "OK: station Wi-Fi power save, setup SoftAP config, and BOOT/factory "
        "reset wiring guarded"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
