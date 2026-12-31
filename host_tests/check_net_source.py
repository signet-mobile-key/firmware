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
NET_INTERNAL_HEADER = ROOT / "components/signet_net/src/net_internal.h"
NET_PUBLIC_HEADER = ROOT / "components/signet_net/include/signet_net.h"
NET_CMAKE = ROOT / "components/signet_net/CMakeLists.txt"
NET_LOGIC_HEADER = ROOT / "components/signet_net/core/signet_net_logic.h"
NET_LOGIC_SOURCE = ROOT / "components/signet_net/core/signet_net_logic.c"
APP_MAIN_SOURCE = ROOT / "main/app_main.c"
PORTAL_SOURCE = ROOT / "components/signet_net/src/http_portal.c"
CERT_HEADER = ROOT / "components/signet_cert/include/signet_cert.h"
CERT_SOURCE = ROOT / "components/signet_cert/src/signet_cert.c"
CERT_STORE_SOURCE = ROOT / "components/signet_cert/core/signet_cert_store.c"


_C_COMMENT_RE = re.compile(
    r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|/\*.*?\*/|//[^\n]*',
    flags=re.S,
)


def strip_c_comments(text: str) -> str:
    return _C_COMMENT_RE.sub(
        lambda m: "" if m.group(0).startswith(("/*", "//")) else m.group(0),
        text,
    )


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


def balanced_block(text: str, open_pos: int) -> tuple[str, int] | None:
    if open_pos < 0 or open_pos >= len(text) or text[open_pos] != "{":
        return None
    depth = 0
    for i in range(open_pos, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[open_pos + 1 : i], i + 1
    return None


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


def check_softap_live_handoff(softap_text: str) -> list[str]:
    errors: list[str] = []

    disable = function_body(softap_text, "signet_softap_disable_ap")
    if disable is None:
        errors.append("softap.c must define signet_softap_disable_ap")
    else:
        if not re.search(
            r"\besp_wifi_set_mode\s*\(\s*WIFI_MODE_STA\s*\)", disable
        ):
            errors.append(
                "signet_softap_disable_ap must call "
                "esp_wifi_set_mode(WIFI_MODE_STA)"
            )
        if re.search(r"\b(esp_wifi_stop|esp_wifi_deinit)\s*\(", disable):
            errors.append(
                "signet_softap_disable_ap must not stop or deinit the Wi-Fi "
                "driver"
            )

    apply_ap = function_body(softap_text, "signet_softap_apply_ap_config")
    if apply_ap is None:
        errors.append("softap.c must define signet_softap_apply_ap_config")
    else:
        set_config = re.search(
            r"\besp_wifi_set_config\s*\(\s*WIFI_IF_AP\s*,", apply_ap
        )
        if set_config is None:
            errors.append(
                "signet_softap_apply_ap_config must call "
                "esp_wifi_set_config(WIFI_IF_AP, ...)"
            )
        else:
            before = apply_ap[: set_config.start()]
            for field_name in (
                "setup_ap_ssid",
                "setup_ap_password",
                "setup_ap_security",
            ):
                compared = re.search(
                    rf"\b(?:strcmp|strncmp|memcmp)\s*\([^)]*\b"
                    rf"{field_name}\b|\b{field_name}\b[^;{{}}]*!=",
                    before,
                )
                if compared is None:
                    errors.append(
                        "signet_softap_apply_ap_config must compare applied "
                        f"{field_name} before esp_wifi_set_config"
                    )
        if re.search(
            r"\b(esp_wifi_set_mode|esp_wifi_stop|esp_wifi_deinit)\s*\(",
            apply_ap,
        ):
            errors.append(
                "signet_softap_apply_ap_config must not disable the AP or "
                "stop the driver"
            )

    stop = function_body(softap_text, "signet_softap_stop")
    if stop is None:
        errors.append("softap.c must define signet_softap_stop")
    else:
        if re.search(
            r"if\s*\(\s*!\s*s_ap_started\s*\)\s*return\s+ESP_OK\s*;", stop
        ):
            errors.append(
                "signet_softap_stop must not skip cleanup when the AP was "
                "already disabled"
            )
        ready_block = re.search(
            r"if\s*\(\s*s_wifi_ready\s*\)\s*\{([^{}]*)\}",
            stop,
            flags=re.S,
        )
        if ready_block is None:
            errors.append(
                "signet_softap_stop must clean up the driver when "
                "s_wifi_ready is true"
            )
        else:
            for call in ("esp_wifi_stop", "esp_wifi_deinit"):
                if not re.search(rf"\b{call}\s*\(", ready_block.group(1)):
                    errors.append(
                        f"signet_softap_stop must call {call} when "
                        "s_wifi_ready is true"
                    )
        if not re.search(r"\bs_wifi_ready\s*=\s*false\s*;", stop):
            errors.append(
                "signet_softap_stop must clear s_wifi_ready"
            )
    return errors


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
        hold_var = re.search(
            r"\buint32_t\s+(\w+)\s*=\s*active\s*\?\s*"
            r"SIGNET_BOOT_RESET_HOLD_MS\s*:\s*SIGNET_BOOT_SETUP_HOLD_MS\s*;",
            boot_body,
        )
        if hold_var is None:
            errors.append(
                "boot_watch_task must compute active ? 8 s reset : 3 s setup "
                "hold_ms"
            )
        elif not re.search(
            rf"\bsignet_boot_button_update_hold\s*\(\s*&button\s*,\s*now\s*,"
            rf"\s*pressed\s*,\s*{re.escape(hold_var.group(1))}\s*\)",
            boot_body,
        ):
            errors.append(
                "boot_watch_task must pass the computed hold_ms to "
                "signet_boot_button_update_hold(&button, now, pressed, hold_ms)"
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
    else:
        if not re.search(r"\bs_factory_reset_priority\s*=\s*true\s*;", schedule_body):
            errors.append(
                "signet_net_schedule_factory_reset must latch factory-reset "
                "priority"
            )
        if not re.search(r"\bcancel_reboot_timer\s*\(\s*\)\s*;", schedule_body):
            errors.append(
                "signet_net_schedule_factory_reset must cancel the pending "
                "reboot timer"
            )

    request_body = function_body(net_service, "signet_net_request_factory_reset")
    if request_body is None:
        errors.append(
            "net_service.c must define signet_net_request_factory_reset"
        )
    elif not re.search(r"\bs_factory_reset_priority\s*=\s*true\s*;", request_body):
        errors.append(
            "signet_net_request_factory_reset must latch factory-reset priority"
        )

    cancel_body = function_body(net_service, "cancel_reboot_timer")
    if cancel_body is None:
        errors.append("net_service.c must define cancel_reboot_timer")
    else:
        if not re.search(r"\besp_timer_stop\s*\(\s*s_reboot_timer\s*\)", cancel_body):
            errors.append("cancel_reboot_timer must stop s_reboot_timer")
        if not re.search(r"\besp_timer_delete\s*\(\s*s_reboot_timer\s*\)", cancel_body):
            errors.append("cancel_reboot_timer must delete s_reboot_timer")

    priority_body = function_body(net_service, "factory_reset_takes_priority")
    if priority_body is None or "s_factory_reset_priority" not in priority_body:
        errors.append(
            "factory_reset_takes_priority must check s_factory_reset_priority"
        )

    reboot_cb_body = function_body(net_service, "reboot_timer_cb")
    if reboot_cb_body is None:
        errors.append("net_service.c must define reboot_timer_cb")
    elif not re.search(
        r"if\s*\(\s*factory_reset_takes_priority\s*\(\s*\)\s*\)\s*return\s*;",
        reboot_cb_body,
    ):
        errors.append(
            "reboot_timer_cb must not restart once factory reset takes priority"
        )

    reboot_sched_body = function_body(net_service, "signet_net_schedule_reboot")
    if reboot_sched_body is None or not re.search(
        r"if\s*\(\s*factory_reset_takes_priority\s*\(\s*\)\s*\)\s*return\s*;",
        reboot_sched_body,
    ):
        errors.append(
            "signet_net_schedule_reboot must refuse to schedule after "
            "factory reset takes priority"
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
        stop_station_call = re.search(
            r"\bsignet_net_stop_station\s*\(\s*\)", perform_body
        )
        stop_setup_call = re.search(
            r"\bsignet_net_stop_setup\s*\(\s*\)", perform_body
        )
        if (
            stop_station_call is not None
            and stop_setup_call is not None
            and stop_station_call.start() > stop_setup_call.start()
        ):
            errors.append(
                "signet_net_perform_factory_reset must stop the station task "
                "before signet_net_stop_setup tears down the overlapping AP/"
                "Wi-Fi driver"
            )
        if not re.search(r"\bcancel_reboot_timer\s*\(\s*\)\s*;", perform_body):
            errors.append(
                "signet_net_perform_factory_reset must cancel the pending "
                "reboot timer"
            )
        if not re.search(r"\bs_factory_reset_priority\s*=\s*true\s*;", perform_body):
            errors.append(
                "signet_net_perform_factory_reset must latch factory-reset "
                "priority"
            )
        quiesce = re.search(r"\bsignet_cert_quiesce_for_reset\s*\(\s*\)\s*;", perform_body)
        if quiesce is None:
            errors.append(
                "signet_net_perform_factory_reset must call "
                "signet_cert_quiesce_for_reset()"
            )
        erase = re.search(r"\bnvs_flash_erase\s*\(\s*\)", perform_body)
        if erase is None:
            errors.append(
                "signet_net_perform_factory_reset must call full "
                "nvs_flash_erase()"
            )
        elif quiesce is not None and quiesce.start() > erase.start():
            errors.append(
                "signet_net_perform_factory_reset must quiesce certificates "
                "before NVS erase"
            )
        restart = re.search(r"\besp_restart\s*\(\s*\)", perform_body)
        if restart is None:
            errors.append(
                "signet_net_perform_factory_reset must call esp_restart()"
            )
        ready = re.search(
            r"\bsignet_factory_reset_ready_to_restart\s*\(", perform_body
        )
        if ready is None:
            errors.append(
                "signet_net_perform_factory_reset must gate restart on "
                "signet_factory_reset_ready_to_restart()"
            )
        elif restart is not None and ready.start() > restart.start():
            errors.append(
                "signet_net_perform_factory_reset must check erase success "
                "before restart"
            )
        retry_delay = re.search(
            r"\bsignet_factory_reset_retry_delay_ms\s*\(", perform_body
        )
        if retry_delay is None:
            errors.append(
                "signet_net_perform_factory_reset must retry failed NVS "
                "erase with signet_factory_reset_retry_delay_ms()"
            )
        if not re.search(r"\berr\s*=\s*nvs_flash_erase\s*\(\s*\)", perform_body):
            errors.append(
                "signet_net_perform_factory_reset must inspect the "
                "nvs_flash_erase() result"
            )
        verify = re.search(r"\bnvs_partition_is_erased\s*\(\s*\)", perform_body)
        if verify is None:
            errors.append(
                "signet_net_perform_factory_reset must verify the NVS "
                "partition was erased before restart"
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

    verify_body = function_body(net_service, "nvs_partition_is_erased")
    if verify_body is None:
        errors.append("net_service.c must define nvs_partition_is_erased")
    else:
        for token in (
            "ESP_PARTITION_TYPE_DATA",
            "ESP_PARTITION_SUBTYPE_DATA_NVS",
            "esp_partition_read",
            "0xFF",
        ):
            if token not in verify_body:
                errors.append(
                    f"nvs_partition_is_erased must verify {token}"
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


def check_cert_quiesce(cert_header: str, cert_source: str,
                       cert_store: str) -> list[str]:
    errors: list[str] = []

    if not re.search(
        r"\bvoid\s+signet_cert_quiesce_for_reset\s*\(\s*void\s*\)\s*;",
        cert_header,
    ):
        errors.append(
            "signet_cert.h must declare signet_cert_quiesce_for_reset(void)"
        )

    helper = function_body(cert_source, "cert_stopping")
    if helper is None or "s_enabled" not in helper or "s_quiescing" not in helper:
        errors.append(
            "cert_stopping must check both s_enabled and s_quiescing"
        )

    for fn in ("http_do", "acme_obtain", "cert_run_acme"):
        body = function_body(cert_source, fn)
        if body is None or "cert_stopping" not in body:
            errors.append(f"{fn} must stop/cancel when cert_stopping() is set")

    task_body = function_body(cert_source, "cert_task")
    if task_body is None:
        errors.append("signet_cert.c must define cert_task")
    else:
        for token in ("s_quiescing", "s_task_started", "s_task_done"):
            if token not in task_body:
                errors.append(
                    f"cert_task must participate in quiesce via {token}"
                )
        post_acme = task_body[task_body.find("cert_run_acme(") :] if "cert_run_acme(" in task_body else ""
        stopping_pos = post_acme.find("cert_stopping(")
        save_pos = post_acme.find("save_certificate(")
        if stopping_pos < 0 or (save_pos >= 0 and stopping_pos > save_pos):
            errors.append(
                "cert_task must check cert_stopping() before saving a new "
                "certificate"
            )

    save_body = function_body(cert_source, "save_certificate")
    if save_body is None or "signet_cert_store_factory_reset_shutdown" not in save_body:
        errors.append(
            "save_certificate must refuse writes after factory-reset shutdown"
        )

    quiesce_body = function_body(cert_source, "signet_cert_quiesce_for_reset")
    if quiesce_body is None:
        errors.append(
            "signet_cert.c must define signet_cert_quiesce_for_reset"
        )
    else:
        if not re.search(
            r"\bsignet_cert_store_set_factory_reset_shutdown\s*\(\s*true\s*\)",
            quiesce_body,
        ):
            errors.append(
                "signet_cert_quiesce_for_reset must block certificate-store "
                "writes"
            )
        for token in ("s_quiescing = true", "s_enabled = false",
                      "s_task_started", "s_task_done"):
            if token not in quiesce_body:
                errors.append(
                    f"signet_cert_quiesce_for_reset must include {token!r}"
                )
        if re.search(r"\b(nvs_flash_erase|esp_restart)\b", quiesce_body):
            errors.append(
                "signet_cert_quiesce_for_reset must not erase NVS or restart"
            )

    start_body = function_body(cert_source, "signet_cert_start")
    if start_body is None or not re.search(r"\bif\s*\(\s*s_quiescing\s*\)", start_body):
        errors.append(
            "signet_cert_start must refuse to restart after quiesce/reset"
        )

    setter = function_body(
        cert_store, "signet_cert_store_set_factory_reset_shutdown"
    )
    if setter is None or "s_factory_reset_shutdown" not in setter:
        errors.append(
            "signet_cert_store must provide the factory-reset shutdown latch"
        )
    for fn in ("signet_cert_store_save_blob", "signet_cert_store_save_str",
               "signet_cert_store_erase"):
        body = function_body(cert_store, fn)
        if body is None:
            errors.append(f"signet_cert_store.c must define {fn}")
            continue
        flag_pos = body.find("s_factory_reset_shutdown")
        open_pos = body.find("nvs_open")
        if flag_pos < 0 or (open_pos >= 0 and flag_pos > open_pos):
            errors.append(
                f"{fn} must refuse mutating NVS after factory-reset shutdown "
                "before opening NVS"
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


def check_ota_success_timing(portal_text: str) -> list[str]:
    errors: list[str] = []
    body = function_body(portal_text, "ota_post")
    if body is None:
        return ["http_portal.c must define ota_post"]
    success = body.find("signet_ui_set_system_state(SIGNET_STATE_OTA_SUCCESS)")
    if success < 0:
        errors.append("ota_post must show SIGNET_STATE_OTA_SUCCESS before reboot")
    else:
        tail = body[success:]
        if "ota_ui_schedule_restore" in tail:
            errors.append(
                "OTA success must stay visible until reboot (no restore timer)"
            )
        if not re.search(r"\bsignet_ota_success_reboot_ms\s*\(", body):
            errors.append(
                "ota_post must derive reboot delay with "
                "signet_ota_success_reboot_ms()"
            )
        schedule = re.search(
            r"\bsignet_net_schedule_reboot\s*\(\s*([^;)]+?)\s*\)", tail
        )
        if schedule is None:
            errors.append("ota_post must schedule the post-OTA reboot")
        elif re.fullmatch(r"\d+u?", schedule.group(1).strip()):
            errors.append(
                "ota_post reboot delay must include the success animation "
                "duration, not a fixed constant"
            )
    restore = function_body(portal_text, "ota_ui_restore_cb")
    if restore is None:
        errors.append("http_portal.c must define ota_ui_restore_cb")
    elif "SIGNET_STATE_OTA_SUCCESS" in restore:
        errors.append(
            "ota_ui_restore_cb must not restore over OTA_SUCCESS before reboot"
        )
    return errors


def check_portal_live_setup(portal_text: str) -> list[str]:
    errors: list[str] = []

    portal_start = function_body(portal_text, "signet_http_portal_start")
    if portal_start is None:
        errors.append("http_portal.c must define signet_http_portal_start")
    else:
        if not re.search(r"\bcfg\.max_open_sockets\s*=\s*3\s*;", portal_start):
            errors.append(
                "signet_http_portal_start must cap setup HTTPD sockets with "
                "cfg.max_open_sockets = 3"
            )
        if not re.search(
            r"\bcfg\.lru_purge_enable\s*=\s*true\s*;", portal_start
        ):
            errors.append(
                "signet_http_portal_start must enable LRU socket purging with "
                "cfg.lru_purge_enable = true"
            )

    base_setter = function_body(portal_text, "signet_http_portal_set_base_config")
    if base_setter is None:
        errors.append(
            "http_portal.c must define signet_http_portal_set_base_config to "
            "publish the applied config snapshot"
        )

    https_start = function_body(portal_text, "signet_https_portal_start")
    if https_start is None:
        errors.append("http_portal.c must define signet_https_portal_start")
    elif not re.search(r"\bcfg\.httpd\.max_open_sockets\s*=\s*3\s*;", https_start):
        errors.append(
            "signet_https_portal_start must keep the HTTPS portal socket cap "
            "at 3"
        )

    config_post = function_body(portal_text, "config_post")
    if config_post is None:
        errors.append("http_portal.c must define config_post")
        return errors

    normal_open = re.search(
        r"if\s*\(\s*normal\s*\)\s*\{", config_post
    )
    normal = (
        balanced_block(config_post, normal_open.end() - 1)
        if normal_open is not None
        else None
    )
    if normal is None:
        errors.append(
            "config_post must keep the explicit normal-portal branch"
        )
        setup_body = config_post
    else:
        normal_body, normal_end = normal
        if not re.search(r"\bsignet_net_mark_setup_boot_flag\s*\(\s*\)\s*;",
                         normal_body):
            errors.append(
                "config_post normal portal must keep setup-boot flag for "
                "browser login mode"
            )
        if '\\"setup_login\\":true' not in normal_body:
            errors.append(
                "config_post normal portal must keep setup_login:true login "
                "response"
            )
        if '\\"reboot\\":true' not in normal_body:
            errors.append(
                "config_post normal portal must keep reboot:true response"
            )
        normal_reboot = re.search(
            r"\bsignet_net_schedule_reboot\s*\(\s*800\s*\)\s*;", normal_body
        )
        if normal_reboot is None:
            errors.append(
                "config_post normal portal must keep the delayed reboot"
            )
        setup_body = config_post[normal_end:]

    for call in (
        "signet_net_schedule_reboot",
        "signet_net_stop_station",
        "signet_net_start_station",
    ):
        if re.search(rf"\b{call}\s*\(", setup_body):
            errors.append(
                f"config_post setup branch must not call {call}"
            )
    request_apply = re.search(
        r"\bsignet_net_request_config_apply\s*\(\s*\)\s*;", setup_body
    )
    if request_apply is None:
        errors.append(
            "config_post setup branch must call "
            "signet_net_request_config_apply()"
        )
    if '\\"reboot\\":false' not in setup_body:
        errors.append(
            "config_post setup branch must return reboot:false"
        )
    if '\\"login\\":true' not in setup_body:
        errors.append(
            "config_post setup branch must return login:true in login mode"
        )
    response = re.search(r"\bsend_json\s*\(", setup_body)
    if request_apply is not None:
        if response is None:
            errors.append(
                "config_post setup branch must send the live JSON response"
            )
        elif response.start() < request_apply.start():
            errors.append(
                "config_post setup branch must queue the deferred config apply "
                "before sending the live response so auto-close cannot discard "
                "an accepted save"
            )
    save_call = re.search(r"\bsignet_config_nvs_save\s*\(", config_post)
    begin_call = re.search(
        r"\bsignet_net_begin_config_update\s*\(", config_post
    )
    end_call = re.search(r"\bsignet_net_end_config_update\s*\(", setup_body)
    if begin_call is None:
        errors.append(
            "config_post must guard setup config updates with "
            "signet_net_begin_config_update()"
        )
    elif save_call is not None and begin_call.start() > save_call.start():
        errors.append(
            "config_post must begin the setup config update guard before "
            "saving NVS"
        )
    if end_call is None:
        errors.append(
            "config_post setup branch must release the config update guard "
            "with signet_net_end_config_update()"
        )
    elif request_apply is not None and end_call.start() < request_apply.start():
        errors.append(
            "config_post setup branch must keep the config update guard held "
            "until after requesting the deferred apply"
        )
    if re.search(r"\bs_base\s*=\s*\*\s*cfg\s*;", setup_body):
        errors.append(
            "config_post setup branch must not replace the portal s_base "
            "snapshot before the deferred apply completes"
        )

    status_get = function_body(portal_text, "status_get")
    if status_get is None:
        errors.append("http_portal.c must define status_get")
    else:
        setup_decl = re.search(
            r"\bbool\s+setup\s*=\s*!\s*is_normal_request\s*\(\s*req\s*\)\s*;",
            status_get,
        )
        probe_decl = re.search(
            r"\bbool\s+probe\s*=\s*setup\s*&&\s*"
            r"signet_net_station_active\s*\(\s*\)\s*&&\s*"
            r"s_base\.vpn_enabled\s*&&\s*"
            r"s_base\.vpn_auth_key\s*\[\s*0\s*\]\s*==\s*'\\0'\s*;",
            status_get,
        )
        if setup_decl is None:
            errors.append(
                "status_get must compute setup from !is_normal_request(req)"
            )
        if probe_decl is None:
            errors.append(
                "status_get must gate login_probe on setup portal, active "
                "station, VPN enabled, and an empty saved auth key"
            )
        elif setup_decl is not None and probe_decl.start() < setup_decl.start():
            errors.append(
                "status_get must compute setup before the login probe"
            )
        for secret in ("password", "vpn_auth_key", "setup_ap_password"):
            if re.search(
                rf"\bsignet_jbuf_append\w*\s*\([^;]*\b{secret}\b",
                status_get,
                flags=re.S,
            ):
                errors.append(
                    f"status_get must not include raw secret {secret} in "
                    "the status response"
                )
        if not re.search(
            r"\besp_wifi_get_mac\s*\(\s*WIFI_IF_STA\s*,", status_get
        ):
            errors.append(
                "status_get must read the Wi-Fi station MAC with "
                "esp_wifi_get_mac(WIFI_IF_STA, ...)"
            )
        if not re.search(
            r"\besp_read_mac\s*\([^;]*\bESP_MAC_WIFI_STA\b", status_get
        ):
            errors.append(
                "status_get must fall back to esp_read_mac(...ESP_MAC_WIFI_STA)"
            )
        if not re.search(
            r"\bsignet_net_format_mac\s*\([^;]*\bwifi_mac", status_get
        ):
            errors.append(
                "status_get must format the station MAC with "
                "signet_net_format_mac"
            )
        if '\\"wifi_mac\\"' not in status_get:
            errors.append("status_get must include wifi_mac in the status JSON")
    return errors


def check_live_setup_lifecycle(
    net_service: str,
    net_header: str,
    net_public_header: str,
    net_cmake: str,
    app_main: str,
) -> list[str]:
    errors: list[str] = []

    if "setup_timeout_cb" in net_service:
        errors.append("net_service.c must not define setup_timeout_cb")
    if "s_timeout_timer" in net_service:
        errors.append("net_service.c must not keep s_timeout_timer")
    if "signet_setup_timeout" in net_service:
        errors.append("net_service.c must not create a setup timeout timer")

    start_setup = function_body(net_service, "signet_net_start_setup")
    if start_setup is None:
        errors.append("net_service.c must define signet_net_start_setup")
    else:
        if not re.search(
            r"\bsignet_net_start_setup\s*\([^;{]*\btimeout_ms\b", net_service
        ):
            errors.append(
                "signet_net_start_setup must keep the timeout_ms parameter"
            )
        if "(void)timeout_ms" not in start_setup:
            errors.append(
                "signet_net_start_setup must mark timeout_ms unused instead of "
                "arming a teardown timer"
            )
        if re.search(r"\besp_timer_(create|start_once|start_periodic)\s*\(", start_setup):
            errors.append(
                "signet_net_start_setup must not arm a setup teardown timer"
            )
        if "esp_restart" in start_setup:
            errors.append("signet_net_start_setup must not restart the device")
        if not re.search(r"\bsignet_net_start_station\s*\(", start_setup):
            errors.append(
                "signet_net_start_setup must start the station for a valid "
                "existing config"
            )
        if not re.search(r"\bsignet_config_validate\s*\(", start_setup):
            errors.append(
                "signet_net_start_setup must validate the existing config"
            )
        autoclose = re.search(
            r"\bs_setup_autoclose\s*=\s*[^;]+;", start_setup
        )
        if autoclose is None:
            errors.append(
                "signet_net_start_setup must set s_setup_autoclose"
            )
        else:
            expr = autoclose.group(0)
            if not re.search(
                r"!\s*existing_valid\b", expr
            ) or not re.search(
                r"\bvpn_enabled\b", expr
            ) or not re.search(
                r"\bvpn_auth_key\b", expr
            ):
                errors.append(
                    "signet_net_start_setup must latch autoclose for "
                    "fresh/invalid or browser-login configs and leave it "
                    "false for forced valid non-login setup"
                )
        if not re.search(
            r"if\s*\(\s*existing_valid\s*\)\s*\{[^{}]*"
            r"\bsignet_net_start_station\s*\(",
            start_setup,
            flags=re.S,
        ):
            errors.append(
                "signet_net_start_setup must start station when the existing "
                "config is valid, regardless of login mode"
            )
        if not re.search(r"\bs_setup_vpn_enabled\s*=", start_setup):
            errors.append(
                "signet_net_start_setup must record s_setup_vpn_enabled"
            )
        if not re.search(r"\bs_active\s*=\s*true\s*;", start_setup):
            errors.append("signet_net_start_setup must set s_active = true")

    if not re.search(
        r"\bvoid\s+signet_http_portal_set_base_config\s*\("
        r"\s*const\s+signet_config_t\s*\*\s*cfg\s*\)\s*;",
        net_header,
    ):
        errors.append(
            "net_internal.h must declare "
            "signet_http_portal_set_base_config(const signet_config_t *cfg)"
        )
    for name in ("signet_net_request_config_apply", "signet_net_service_step"):
        if function_body(net_service, name) is None:
            errors.append(f"net_service.c must define {name}")
        if not re.search(rf"\bvoid\s+{name}\s*\(\s*void\s*\)\s*;", net_header):
            errors.append(
                f"net_internal.h must declare void {name}(void)"
            )
    if not re.search(
        r"\bvoid\s+signet_net_service_step\s*\(\s*void\s*\)\s*;",
        net_public_header,
    ):
        errors.append(
            "signet_net.h must declare signet_net_service_step(void) for "
            "app_main"
        )

    request_apply = function_body(net_service, "signet_net_request_config_apply")
    if request_apply is not None:
        if not re.search(
            r"__atomic_store_n\s*\(\s*&\s*s_apply_not_before_ms\s*,"
            r"[^;]*(?:now_ms|esp_timer_get_time)[^;]*\b250\b",
            request_apply,
            flags=re.S,
        ):
            errors.append(
                "signet_net_request_config_apply must atomically store "
                "s_apply_not_before_ms with a 250 ms delay"
            )
        if not re.search(
            r"__atomic_(store_n|exchange_n)\s*\(\s*&\s*s_apply_requested\b",
            request_apply,
        ):
            errors.append(
                "signet_net_request_config_apply must atomically store "
                "s_apply_requested"
            )

    service = function_body(net_service, "signet_net_service_step")
    if service is not None:
        for token in (
            "s_apply_requested",
            "signet_config_nvs_load",
            "signet_config_validate",
            "signet_net_stop_station",
            "signet_softap_apply_ap_config",
            "signet_net_start_station",
            "s_setup_vpn_enabled",
            "s_setup_autoclose",
            "signet_led_set_brightness_percent",
            "signet_net_logic_setup_ready",
            "signet_softap_disable_ap",
            "signet_http_portal_stop",
            "signet_captive_dns_stop",
            "signet_net_publish_status",
        ):
            if token not in service:
                errors.append(
                    f"signet_net_service_step must use {token}"
                )
        not_due = re.search(
            r"if\s*\(\s*pending\s*&&[^{]*s_apply_not_before_ms[^{]*\)"
            r"\s*\{([^{}]*)\}",
            service,
            flags=re.S,
        )
        if not_due is None:
            errors.append(
                "signet_net_service_step must gate the pending apply on "
                "s_apply_not_before_ms"
            )
        else:
            if not re.search(
                r"__atomic_(store_n|exchange_n)\s*\(\s*&\s*s_apply_requested\b",
                not_due.group(1),
            ):
                errors.append(
                    "signet_net_service_step must re-latch s_apply_requested "
                    "when a pending apply is not yet due"
                )
            if not re.search(r"\breturn\s*;", not_due.group(1)):
                errors.append(
                    "signet_net_service_step must return immediately when a "
                    "pending apply is not yet due so auto-close cannot run in "
                    "that step"
                )
        if not re.search(
            r"__atomic_load_n\s*\(\s*&\s*s_apply_not_before_ms\b", service
        ):
            errors.append(
                "signet_net_service_step must atomically load "
                "s_apply_not_before_ms"
            )
        if not re.search(
            r"if\s*\(\s*s_setup_autoclose\s*&&[^{]*"
            r"s_apply_requested[^{]*\)\s*\{",
            service,
            flags=re.S,
        ):
            errors.append(
                "signet_net_service_step must suppress AP auto-close while "
                "s_apply_requested is set"
            )
        ready = re.search(r"\bsignet_net_logic_setup_ready\s*\(", service)
        disable = re.search(r"\bsignet_softap_disable_ap\s*\(", service)
        if ready is not None and disable is not None and disable.start() < ready.start():
            errors.append(
                "signet_net_service_step must gate signet_softap_disable_ap on "
                "signet_net_logic_setup_ready"
            )
        if not re.search(
            r"if\s*\(\s*signet_net_logic_setup_ready\s*\([^)]*\)\s*\)\s*\{[^{}]*"
            r"\bsignet_softap_disable_ap\s*\(",
            service,
            flags=re.S,
        ):
            errors.append(
                "signet_net_service_step must call signet_softap_disable_ap "
                "only when signet_net_logic_setup_ready is true"
            )
        active_clear = re.search(r"\bs_active\s*=\s*false\s*;", service)
        publish = re.search(r"\bsignet_net_publish_status\s*\(", service)
        if active_clear is None or publish is None or publish.start() < active_clear.start():
            errors.append(
                "signet_net_service_step must call signet_net_publish_status "
                "after clearing s_active"
            )
        portal_stop = re.search(r"\bsignet_http_portal_stop\s*\(", service)
        dns_stop = re.search(r"\bsignet_captive_dns_stop\s*\(", service)
        if (
            active_clear is not None
            and portal_stop is not None
            and portal_stop.start() < active_clear.start()
        ):
            errors.append(
                "signet_net_service_step must stop the setup HTTP portal after "
                "clearing s_active"
            )
        if active_clear is not None and dns_stop is not None and dns_stop.start() < active_clear.start():
            errors.append(
                "signet_net_service_step must stop captive DNS after clearing "
                "s_active"
            )
        if re.search(r"\bmemset\s*\(\s*&\s*cfg\b", service):
            errors.append(
                "signet_net_service_step must clear sensitive config copies "
                "with signet_portal_secure_zero, not memset"
            )
        if len(
            re.findall(
                r"\bsignet_portal_secure_zero\s*\(\s*&\s*cfg\b", service
            )
        ) < 2:
            errors.append(
                "signet_net_service_step must clear validate-failure and "
                "success config copies with signet_portal_secure_zero"
            )
        if not re.search(r'#\s*include\s+"signet_portal_logic\.h"', net_service):
            errors.append(
                "net_service.c must include signet_portal_logic.h for "
                "signet_portal_secure_zero"
            )
        start_station_call = re.search(
            r"\bsignet_net_start_station\s*\(", service
        )
        base_update = re.search(
            r"\bsignet_http_portal_set_base_config\s*\(\s*&\s*cfg\s*\)",
            service,
        )
        if base_update is None:
            errors.append(
                "signet_net_service_step must publish the applied config "
                "through signet_http_portal_set_base_config(&cfg)"
            )
        elif (
            start_station_call is not None
            and base_update.start() < start_station_call.start()
        ):
            errors.append(
                "signet_net_service_step must update the portal base snapshot "
                "after restarting the station with the applied config"
            )
        if re.search(r"\b(esp_restart|esp_wifi_stop|esp_wifi_deinit)\s*\(", service):
            errors.append(
                "signet_net_service_step must not restart or stop/deinit Wi-Fi "
                "on the successful setup handoff"
            )
        if re.search(r"\bsignet_softap_stop\s*\(", service):
            errors.append(
                "signet_net_service_step must use signet_softap_disable_ap, "
                "not signet_softap_stop, for the handoff"
            )

    stop_setup = function_body(net_service, "signet_net_stop_setup")
    if stop_setup is None:
        errors.append("net_service.c must define signet_net_stop_setup")
    else:
        for token in ("s_active", "s_setup_autoclose", "s_setup_vpn_enabled",
                      "s_apply_requested"):
            if token not in stop_setup:
                errors.append(
                    f"signet_net_stop_setup must clear {token}"
                )
        for call in ("signet_http_portal_stop", "signet_captive_dns_stop",
                     "signet_softap_stop"):
            if not re.search(rf"\b{call}\s*\(", stop_setup):
                errors.append(
                    f"signet_net_stop_setup must keep {call}"
                )

    perform = function_body(net_service, "signet_net_perform_factory_reset")
    if perform is None or not re.search(
        r"\bsignet_softap_stop\s*\(", perform
    ):
        errors.append(
            "signet_net_perform_factory_reset must keep full "
            "signet_softap_stop cleanup"
        )

    if not re.search(r"\bsignet_led\b", net_cmake):
        errors.append(
            "signet_net CMakeLists.txt must depend on signet_led for live "
            "brightness apply"
        )

    app_body = function_body(app_main, "app_main")
    if app_body is None:
        errors.append("app_main.c must define app_main")
    else:
        call = re.search(r"\bsignet_net_service_step\s*\(\s*\)\s*;", app_body)
        if call is None:
            errors.append(
                "app_main must call signet_net_service_step() once per loop"
            )
        else:
            if len(re.findall(r"\bsignet_net_service_step\s*\(\s*\)", app_body)) != 1:
                errors.append(
                    "app_main must call signet_net_service_step() exactly once"
                )
            loop = app_body.rfind("for (;;)", 0, call.start())
            delay = app_body.find("vTaskDelay", call.end())
            if loop < 0:
                errors.append(
                    "app_main must call signet_net_service_step() inside the "
                    "main loop"
                )
            if delay < 0:
                errors.append(
                    "app_main must call signet_net_service_step() in its 100 ms "
                    "loop before vTaskDelay"
                )
            restart = app_body.find("esp_restart")
            if restart >= 0 and call.start() > restart:
                errors.append(
                    "app_main must not call signet_net_service_step after a "
                    "factory-reset/boot-request restart path"
                )
    return errors


def check_wifi_sta_live_transitions(
    wifi_sta: str,
    net_service: str,
    net_header: str,
) -> list[str]:
    errors: list[str] = []

    vpn_cb = function_body(wifi_sta, "vpn_state_changed")
    if vpn_cb is None:
        errors.append("wifi_sta.c must define vpn_state_changed")
    else:
        connected_case = case_body(vpn_cb, "SIGNET_VPN_CONNECTED")
        if connected_case is None:
            errors.append("vpn_state_changed must handle SIGNET_VPN_CONNECTED")
        else:
            if not re.search(
                r"\bset_vpn_phase\s*\(\s*SIGNET_VPN_CONNECTED\s*\)",
                connected_case,
            ):
                errors.append(
                    "vpn_state_changed must set the CONNECTED VPN phase"
                )
            if re.search(
                r"\bsignet_net_schedule_reboot\s*\(", connected_case
            ):
                errors.append(
                    "vpn_state_changed must not schedule a setup reboot when "
                    "VPN connects while setup is active"
                )

    station = function_body(wifi_sta, "station_task")
    if station is None:
        errors.append("wifi_sta.c must define station_task")
    else:
        guarded_start_wait = re.search(
            r"if\s*\(\s*!\s*setup_coexist\s*\)\s*\{[^{}]*?"
            r"\bxEventGroupWaitBits\s*\([^;]*\bWIFI_BIT_START\b",
            station,
            flags=re.S,
        )
        start_waits = re.findall(
            r"xEventGroupWaitBits\s*\([^;]*\bWIFI_BIT_START\b",
            station,
            flags=re.S,
        )
        if guarded_start_wait is None or len(start_waits) != 1:
            errors.append(
                "station_task must skip the one-shot STA_START wait when "
                "setup coexistence owns the shared Wi-Fi driver"
            )

        cert_live = re.search(
            r"if\s*\(\s*!\s*cert_started\s*&&\s*"
            r"!\s*signet_net_setup_active\s*\(\s*\)\s*&&\s*"
            r"s_cfg\.vpn_enabled\s*&&\s*s_cfg\.web_https\s*\)\s*\{"
            r"[^{}]*?\bsignet_cert_start\s*\(\s*true\s*\)"
            r"[^{}]*?\bcert_started\s*=\s*true\s*;",
            station,
            flags=re.S,
        )
        if cert_live is None:
            errors.append(
                "station_task must start signet_cert_start(true) once after "
                "setup becomes inactive when VPN and web_https are enabled"
            )

    wrapper = function_body(wifi_sta, "signet_net_publish_status")
    if wrapper is None:
        errors.append("wifi_sta.c must define signet_net_publish_status")
    elif not re.search(r"\bpublish_status\s*\(\s*\)\s*;", wrapper):
        errors.append(
            "signet_net_publish_status must call publish_status()"
        )
    if not re.search(
        r"\bvoid\s+signet_net_publish_status\s*\(\s*void\s*\)\s*;",
        net_header,
    ):
        errors.append(
            "net_internal.h must declare void signet_net_publish_status(void)"
        )
    service = function_body(net_service, "signet_net_service_step")
    if service is None:
        errors.append("net_service.c must define signet_net_service_step")
    else:
        active_clear = re.search(r"\bs_active\s*=\s*false\s*;", service)
        publish = re.search(r"\bsignet_net_publish_status\s*\(\s*\)", service)
        if (
            active_clear is None
            or publish is None
            or publish.start() < active_clear.start()
        ):
            errors.append(
                "signet_net_service_step must call signet_net_publish_status "
                "after clearing s_active for setup handoff UI/state refresh"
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
    errors.extend(check_softap_live_handoff(softap_text))
    errors.extend(
        check_factory_reset(
            strip_c_comments(NET_LOGIC_HEADER.read_text(encoding="utf-8")),
            strip_c_comments(NET_LOGIC_SOURCE.read_text(encoding="utf-8")),
            strip_c_comments(NET_SERVICE_SOURCE.read_text(encoding="utf-8")),
            strip_c_comments(APP_MAIN_SOURCE.read_text(encoding="utf-8")),
        )
    )
    errors.extend(
        check_cert_quiesce(
            strip_c_comments(CERT_HEADER.read_text(encoding="utf-8")),
            strip_c_comments(CERT_SOURCE.read_text(encoding="utf-8")),
            strip_c_comments(CERT_STORE_SOURCE.read_text(encoding="utf-8")),
        )
    )
    errors.extend(
        check_live_setup_lifecycle(
            strip_c_comments(NET_SERVICE_SOURCE.read_text(encoding="utf-8")),
            strip_c_comments(NET_INTERNAL_HEADER.read_text(encoding="utf-8")),
            strip_c_comments(NET_PUBLIC_HEADER.read_text(encoding="utf-8")),
            strip_c_comments(NET_CMAKE.read_text(encoding="utf-8")),
            strip_c_comments(APP_MAIN_SOURCE.read_text(encoding="utf-8")),
        )
    )
    errors.extend(
        check_wifi_sta_live_transitions(
            text,
            strip_c_comments(NET_SERVICE_SOURCE.read_text(encoding="utf-8")),
            strip_c_comments(NET_INTERNAL_HEADER.read_text(encoding="utf-8")),
        )
    )
    portal_text = strip_c_comments(PORTAL_SOURCE.read_text(encoding="utf-8"))
    errors.extend(check_portal_factory_reset(portal_text))
    errors.extend(check_ota_success_timing(portal_text))
    errors.extend(check_portal_live_setup(portal_text))

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print(
        "OK: station Wi-Fi power save, setup SoftAP config, OTA success timing, "
        "cert quiesce, and BOOT/factory-reset wiring guarded"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
