#!/usr/bin/env python3
"""Validate the embedded setup portal markup, light theme, and display controls."""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
ASSETS = ROOT / "components/signet_web/assets"
HTML_PATH = ASSETS / "index.html"
CSS_PATH = ASSETS / "portal.css"
JS_PATH = ASSETS / "portal.js"

REQUIRED_HTML_IDS = (
    "mode-label",
    "version",
    "banner",
    "setup-notice",
    "node-panel",
    "node-fqdn",
    "wifi-mac",
    "cert-status",
    "https-link-row",
    "https-link",
    "form",
    "scan",
    "add-network",
    "scan-list",
    "wifi-networks",
    "hostname",
    "vpn_enabled",
    "vpn_type",
    "vpn_control_url",
    "vpn_auth_mode",
    "auth-key-row",
    "vpn_auth_key",
    "vpn_auth_hint",
    "vpn_control_public_key",
    "vpn_hostname",
    "web_https",
    "web_tailnet_only",
    "same_user_only",
    "save",
    "reboot",
    "console-panel",
    "console-output",
    "console-pause",
    "console-clear",
    "console-status",
    "login-panel",
    "login-status",
    "login-url-row",
    "login-link",
    "copy-login",
    "setup-ap-panel",
    "setup_ap_ssid",
    "setup_ap_security",
    "setup_ap_password",
    "setup_ap_password_hint",
    "reset-panel",
    "reset-normal",
    "factory-reset",
    "reset-setup",
)

SETUP_AP_SECURITY_MODES = [
    "wpa2-psk",
    "wpa2-wpa3-psk",
    "wpa3-psk",
]


def parse_attrs(tag: str) -> dict[str, str]:
    attrs: dict[str, str] = {}
    for match in re.finditer(
        r"([a-zA-Z_:][-a-zA-Z0-9_:.]*)\s*=\s*(?:\"([^\"]*)\"|'([^']*)')",
        tag,
    ):
        attrs[match.group(1).lower()] = (
            match.group(2) if match.group(2) is not None else match.group(3)
        )
    return attrs


def find_tag_by_id(html: str, element_id: str) -> tuple[str, str, dict[str, str]] | None:
    pattern = re.compile(
        rf"<([a-zA-Z][a-zA-Z0-9-]*)\b[^>]*\bid\s*=\s*[\"']{re.escape(element_id)}[\"'][^>]*>",
        re.IGNORECASE,
    )
    match = pattern.search(html)
    if not match:
        return None
    return match.group(1).lower(), match.group(0), parse_attrs(match.group(0))


def extract_element_block(html: str, tag: str, element_id: str) -> str | None:
    pattern = re.compile(
        rf"<{re.escape(tag)}\b[^>]*\bid\s*=\s*[\"']{re.escape(element_id)}[\"'][^>]*>"
        rf"(.*?)</{re.escape(tag)}>",
        re.IGNORECASE | re.DOTALL,
    )
    match = pattern.search(html)
    return match.group(1) if match else None


def extract_function(source: str, name: str) -> str | None:
    match = re.search(
        rf"\bfunction\s+{re.escape(name)}\s*\([^)]*\)\s*\{{", source
    )
    if not match:
        match = re.search(
            rf"\b(?:const|let|var)\s+{re.escape(name)}\s*=\s*(?:async\s*)?"
            rf"(?:function\s*)?\([^)]*\)\s*=>\s*\{{",
            source,
        )
    if not match:
        return None
    start = source.find("{", match.start())
    depth = 0
    in_str = ""
    escape = False
    for index in range(start, len(source)):
        char = source[index]
        if in_str:
            if escape:
                escape = False
            elif char == "\\":
                escape = True
            elif char == in_str:
                in_str = ""
            continue
        if char in ('"', "'", "`"):
            in_str = char
        elif char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[start : index + 1]
    return None


def extract_callback_body(source: str, pattern: str) -> str | None:
    match = re.search(pattern, source, flags=re.S)
    if not match:
        return None
    start = source.find("{", match.start())
    if start < 0:
        return None
    depth = 0
    in_str = ""
    escape = False
    for index in range(start, len(source)):
        char = source[index]
        if in_str:
            if escape:
                escape = False
            elif char == "\\":
                escape = True
            elif char == in_str:
                in_str = ""
            continue
        if char in ('"', "'", "`"):
            in_str = char
        elif char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[start : index + 1]
    return None


def check_html(html: str, errors: list[str]) -> None:
    if not re.search(r"<!doctype\s+html>", html, re.IGNORECASE):
        errors.append("index.html must start with <!doctype html>")
    if not re.search(r"<html\b[^>]*\blang\s*=\s*[\"']en[\"']", html, re.IGNORECASE):
        errors.append('index.html must set lang="en"')

    link_tags = re.findall(r"<link\b[^>]*>", html, re.IGNORECASE)
    stylesheet_hrefs: list[str] = []
    for tag in link_tags:
        attrs = parse_attrs(tag)
        href = attrs.get("href", "")
        rel = attrs.get("rel", "").lower().split()
        if "stylesheet" in rel:
            stylesheet_hrefs.append(href)
        elif href:
            errors.append(f"index.html contains unexpected <link> href {href!r}")
    if stylesheet_hrefs != ["/portal.css"]:
        errors.append(
            "index.html must load exactly one stylesheet at /portal.css "
            f"(found {stylesheet_hrefs!r})"
        )

    script_tags = re.findall(
        r"<script\b([^>]*)>(.*?)</script>", html, re.IGNORECASE | re.DOTALL
    )
    script_srcs: list[str] = []
    for attrs_text, body in script_tags:
        attrs = parse_attrs(attrs_text)
        src = attrs.get("src")
        if not src:
            errors.append("index.html contains a <script> tag without src")
        else:
            script_srcs.append(src)
        if body.strip():
            errors.append("index.html must not contain inline script content")
    if script_srcs != ["/portal.js"]:
        errors.append(
            "index.html must load exactly one script at /portal.js "
            f"(found {script_srcs!r})"
        )
    if re.search(r"<style\b", html, re.IGNORECASE):
        errors.append("index.html must not contain <style> blocks")
    if re.search(r"\sstyle\s*=", html, re.IGNORECASE):
        errors.append("index.html must not contain inline style= attributes")
    if re.search(r"\son[a-z][a-z0-9_-]*\s*=", html, re.IGNORECASE):
        errors.append("index.html must not contain inline event handlers")
    without_placeholders = re.sub(
        r"\bplaceholder\s*=\s*[\"'][^\"']*[\"']", "", html, flags=re.IGNORECASE
    )
    if re.search(r"https?://", without_placeholders, re.IGNORECASE):
        errors.append("index.html must not contain external http(s) URLs")
    for tag in re.findall(r"<[^>]+>", html):
        attrs = parse_attrs(tag)
        for key in ("href", "src", "action"):
            value = attrs.get(key, "")
            if value.startswith("//"):
                errors.append(
                    f"index.html must not reference protocol-relative URL {value!r}"
                )

    if not re.search(r"<h1\b[^>]*>\s*Signet One\s*</h1>", html, re.IGNORECASE):
        errors.append("index.html must use an <h1> for the Signet One brand")
    if not re.search(
        r"<a\b[^>]*\bhref\s*=\s*[\"']/api[\"'][^>]*>",
        html,
        re.IGNORECASE,
    ):
        errors.append("index.html must link to the API playground at /api")

    for element_id in REQUIRED_HTML_IDS:
        if not re.search(
            rf"\bid\s*=\s*[\"']{re.escape(element_id)}[\"']", html, re.IGNORECASE
        ):
            errors.append(f"index.html is missing required id {element_id!r}")

    if not re.search(r"Wi-Fi\s+client\s+MAC", html, re.IGNORECASE):
        errors.append("index.html must label the Wi-Fi client MAC")

    if not re.search(r"<h2[^>]*>\s*Device\s*&amp;\s*display\s*</h2>", html, re.IGNORECASE):
        errors.append("index.html must include a 'Device & display' section heading")

    controls = (
        ("led_brightness", "input"),
        ("led_brightness_value", "output"),
        ("quiet_enabled", "input"),
        ("quiet_grace_seconds", "input"),
    )
    found: dict[str, dict[str, str]] = {}
    for element_id, expected_tag in controls:
        hit = find_tag_by_id(html, element_id)
        if hit is None:
            errors.append(f"index.html is missing {element_id!r} control")
            continue
        tag_name, _tag, attrs = hit
        if tag_name != expected_tag:
            errors.append(
                f"index.html {element_id!r} must be a <{expected_tag}> element "
                f"(found <{tag_name}>)"
            )
        found[element_id] = attrs

    if "led_brightness" in found:
        attrs = found["led_brightness"]
        if attrs.get("type", "").lower() != "range":
            errors.append("led_brightness must be a range input")
        if attrs.get("min") != "0" or attrs.get("max") != "100":
            errors.append("led_brightness range must be min=0 max=100")
    if "quiet_enabled" in found:
        if found["quiet_enabled"].get("type", "").lower() != "checkbox":
            errors.append("quiet_enabled must be a checkbox input")
    vpn_url_hit = find_tag_by_id(html, "vpn_control_url")
    if vpn_url_hit is not None:
        placeholder = vpn_url_hit[2].get("placeholder", "")
        if not re.match(r"^https?://", placeholder, re.IGNORECASE):
            errors.append(
                "index.html vpn_control_url placeholder must include a URL scheme"
            )
    if "quiet_grace_seconds" in found:
        attrs = found["quiet_grace_seconds"]
        if attrs.get("type", "").lower() != "number":
            errors.append("quiet_grace_seconds must be a numeric input")
        if attrs.get("min") != "5" or attrs.get("max") != "86400":
            errors.append("quiet_grace_seconds input must be min=5 max=86400")
        if attrs.get("step") != "1":
            errors.append("quiet_grace_seconds input must be step=1")

    for element_id in ("led_brightness", "quiet_enabled", "quiet_grace_seconds"):
        if not re.search(
            rf"<label\b[^>]*\bfor\s*=\s*[\"']{re.escape(element_id)}[\"']",
            html,
            re.IGNORECASE,
        ):
            errors.append(f"index.html must label the {element_id!r} control")

    check_setup_ap_html(html, errors)
    check_reset_html(html, errors)
    check_live_setup_html(html, errors)


def check_setup_ap_html(html: str, errors: list[str]) -> None:
    if not re.search(
        r"<h2\b[^>]*>\s*Setup\s+access\s+point\s*</h2>", html, re.IGNORECASE
    ):
        errors.append("index.html must include a 'Setup access point' section")
    panel = extract_element_block(html, "section", "setup-ap-panel")
    if panel is None:
        errors.append("index.html is missing the setup-ap-panel section")
        panel = html

    ap_fields = (
        ("setup_ap_ssid", "input"),
        ("setup_ap_security", "select"),
        ("setup_ap_password", "input"),
    )
    for element_id, expected_tag in ap_fields:
        hit = find_tag_by_id(html, element_id)
        if hit is None:
            errors.append(f"index.html is missing {element_id!r} control")
            continue
        tag_name, _tag, attrs = hit
        if tag_name != expected_tag:
            errors.append(
                f"index.html {element_id!r} must be a <{expected_tag}> element "
                f"(found <{tag_name}>)"
            )
        if not re.search(
            rf"<label\b[^>]*\bfor\s*=\s*[\"']{re.escape(element_id)}[\"']",
            html,
            re.IGNORECASE,
        ):
            errors.append(f"index.html must label the {element_id!r} control")
        if element_id == "setup_ap_ssid":
            if attrs.get("maxlength") != "32":
                errors.append("setup_ap_ssid input must set maxlength=32")
        elif element_id == "setup_ap_password":
            if attrs.get("type", "").lower() != "password":
                errors.append("setup_ap_password must be a password input")
            if attrs.get("maxlength") != "63":
                errors.append("setup_ap_password input must set maxlength=63")
            if attrs.get("value", "") != "":
                errors.append("setup_ap_password must not prefill a value")
            if attrs.get("autocomplete", "").lower() != "new-password":
                errors.append(
                    "setup_ap_password must use autocomplete=new-password"
                )

    security_block = re.search(
        r"<select\b[^>]*\bid\s*=\s*[\"']setup_ap_security[\"'][^>]*>(.*?)</select>",
        html,
        re.IGNORECASE | re.DOTALL,
    )
    if security_block is None:
        errors.append("index.html is missing the setup_ap_security select body")
    else:
        options = re.findall(
            r"<option\b[^>]*\bvalue\s*=\s*[\"']([^\"']+)[\"'][^>]*>(.*?)</option>",
            security_block.group(1),
            re.IGNORECASE | re.DOTALL,
        )
        values = [value for value, _label in options]
        if values != SETUP_AP_SECURITY_MODES:
            errors.append(
                "setup_ap_security options must be exactly "
                f"{SETUP_AP_SECURITY_MODES!r} (found {values!r})"
            )
        joined_labels = " ".join(label for _value, label in options).lower()
        for term in ("wpa2", "wpa3"):
            if term not in joined_labels:
                errors.append(
                    f"setup_ap_security option labels must mention {term!r}"
                )

    panel_lower = panel.lower()
    if not re.search(r"\blive\b", panel_lower) or not re.search(
        r"without\s+(?:a\s+)?reboot", panel_lower
    ):
        errors.append(
            "setup AP panel hint must explain that changes apply live without rebooting"
        )
    if not re.search(r"briefly\s+disconnect", panel_lower) or not re.search(
        r"reconnect", panel_lower
    ):
        errors.append(
            "setup AP panel hint must warn that setup clients may briefly "
            "disconnect and must reconnect"
        )
    if "signet-one-xxxx" not in panel_lower:
        errors.append(
            "setup AP section must explain the automatic SIGNET-ONE-XXXX SSID"
        )
    if not re.search(r"blank[\s\S]{0,40}keep|keep[\s\S]{0,40}blank", panel_lower):
        errors.append(
            "setup AP password hint must explain that blank keeps the saved password"
        )
    if "open" not in panel_lower or not re.search(
        r"(?:not\s+allowed|no\s+open|password\s+required)", panel_lower
    ):
        errors.append(
            "setup AP section must state that open/unsecured setup AP mode is not allowed"
        )
    password_inputs = re.findall(
        r"<input\b[^>]*\bid\s*=\s*[\"']setup_ap_password[\"'][^>]*>",
        panel,
        re.IGNORECASE,
    )
    if len(password_inputs) != 1:
        errors.append("setup AP section must contain exactly one password input")


def check_live_setup_html(html: str, errors: list[str]) -> None:
    notice = extract_element_block(html, "p", "setup-notice")
    if notice is not None:
        plain_notice = re.sub(r"<[^>]+>", " ", notice).lower()
        if re.search(r"10[\s-]*minutes?|10-minute|timeout", plain_notice):
            errors.append(
                "setup-notice must not claim a 10-minute setup timeout closes the AP"
            )
        if not re.search(r"\blive\b", plain_notice) or not re.search(
            r"without\s+(?:a\s+)?reboot", plain_notice
        ):
            errors.append(
                "setup-notice must state that setup configuration applies live "
                "without rebooting"
            )
        if not re.search(
            r"(?:setup\s+(?:access\s+point|ap))[\s\S]{0,160}clos|"
            r"clos[\s\S]{0,160}(?:setup\s+(?:access\s+point|ap))",
            plain_notice,
        ):
            errors.append(
                "setup-notice must explain when the setup access point closes"
            )
        if re.search(r"does\s+not\s+by\s+itself\s+close", plain_notice):
            errors.append(
                "setup-notice must not claim browser login does not by itself "
                "close the setup access point"
            )
        if not re.search(
            r"login[\s\S]{0,80}(?:does\s+not|doesn't|doesn\u2019t)\s+reboot",
            plain_notice,
        ):
            errors.append(
                "setup-notice must say completing browser login does not "
                "reboot the device"
            )
        if not re.search(
            r"(?:closure|closing)[\s\S]{0,140}"
            r"(?:wi-fi[\s\S]{0,80}tailscale|tailscale[\s\S]{0,80}wi-fi)",
            plain_notice,
        ):
            errors.append(
                "setup-notice must say setup access point closure is governed "
                "only by Wi-Fi and Tailscale readiness"
            )

    login_panel = extract_element_block(html, "section", "login-panel")
    if login_panel is None:
        errors.append("index.html is missing the login-panel section")
        return
    login_text = re.sub(r"<[^>]+>", " ", login_panel).lower()
    if "reboot" in login_text:
        errors.append("login hint must not say browser login reboots Signet One")
    if not re.search(
        r"(?:closes?|closing)\s+the\s+setup\s+access\s+point", login_text
    ):
        errors.append(
            "login hint must say Signet One closes the setup access point"
        )
    if not re.search(r"normal\s+mode", login_text):
        errors.append("login hint must say Signet One switches to normal mode")
    if not re.search(
        r"wi-fi[\s\S]{0,120}tailscale[\s\S]{0,120}connect|"
        r"tailscale[\s\S]{0,120}wi-fi[\s\S]{0,120}connect",
        login_text,
    ):
        errors.append(
            "login hint must say the setup AP closes after Wi-Fi and Tailscale connect"
        )
    if "internet" not in login_text or "no internet route" not in login_text:
        errors.append(
            "login hint must tell users to open the AuthURL on an "
            "internet-connected device and note AP clients may have no internet route"
        )


def check_reset_html(html: str, errors: list[str]) -> None:
    notice = extract_element_block(html, "p", "setup-notice")
    if notice is None:
        errors.append("index.html is missing the setup-notice paragraph")
    else:
        plain_notice = re.sub(r"<[^>]+>", " ", notice)
        if not re.search(
            r"configured[\s\S]{0,80}(?:setup\s+(?:access\s+point|ap))|"
            r"(?:setup\s+(?:access\s+point|ap))[\s\S]{0,80}configured",
            plain_notice,
            re.IGNORECASE,
        ):
            errors.append(
                "setup-notice must mention the configured setup AP settings"
            )
        if not re.search(r"password", plain_notice, re.IGNORECASE):
            errors.append(
                "setup-notice must mention the setup AP password status without exposing it"
            )

    panel = extract_element_block(html, "section", "reset-panel")
    if panel is None:
        errors.append("index.html is missing the reset-panel section")
        return

    normal_open = re.search(
        r"<div\b[^>]*\bid\s*=\s*[\"']reset-normal[\"'][^>]*>",
        panel,
        re.IGNORECASE,
    )
    setup_open = re.search(
        r"<div\b[^>]*\bid\s*=\s*[\"']reset-setup[\"'][^>]*>",
        panel,
        re.IGNORECASE,
    )
    button = re.search(
        r"<button\b[^>]*\bid\s*=\s*[\"']factory-reset[\"'][^>]*>",
        panel,
        re.IGNORECASE,
    )
    if normal_open is None:
        errors.append("reset-panel is missing the normal-only reset-normal block")
    elif not re.search(r"\bhidden\b", normal_open.group(0), re.IGNORECASE):
        errors.append("reset-normal must default to hidden until normal mode")
    if setup_open is None:
        errors.append("reset-panel is missing the setup-only reset-setup block")
    if button is None:
        errors.append("reset-panel is missing the factory-reset button")
    else:
        if not re.search(
            r"\btype\s*=\s*[\"']button[\"']", button.group(0), re.IGNORECASE
        ):
            errors.append("factory-reset must be a type=button control")
        if normal_open is not None and setup_open is not None:
            if not (normal_open.end() <= button.start() < setup_open.start()):
                errors.append(
                    "factory-reset button must live inside the normal-only reset block"
                )

    if setup_open is not None:
        setup_block = panel[setup_open.end() :]
        if re.search(r"<button\b", setup_block, re.IGNORECASE):
            errors.append(
                "setup-only reset block must not contain a software reset button"
            )
        if "/api/factory-reset" in setup_block:
            errors.append(
                "setup-only reset block must not mention the reset API path"
            )
        if not re.search(r"\bBOOT\b", setup_block):
            errors.append("setup-only reset block must mention the physical BOOT button")
        if not re.search(r"\bhold\b", setup_block, re.IGNORECASE):
            errors.append("setup-only reset block must instruct holding BOOT")
        if not re.search(r"\b8[\s-]*(?:seconds?|second)\b", setup_block, re.IGNORECASE):
            errors.append("setup-only reset block must specify an 8-second BOOT hold")
        if not re.search(r"\bphysical\b", setup_block, re.IGNORECASE):
            errors.append("setup-only reset block must call the BOOT hold physical")
        if not re.search(r"\bNVS\b|all\s+settings|all\s+configuration", setup_block, re.IGNORECASE):
            errors.append(
                "setup-only reset block must explain that all settings are erased"
            )


def check_css(css: str, errors: list[str]) -> None:
    token_patterns = (
        ("--bg", r"#edf1f3"),
        ("--bg-2", r"#e4eaed"),
        ("--surface", r"#fbfdfd"),
        ("--surface-2", r"#f2f6f8"),
        ("--ink", r"#10191f"),
        ("--text", r"#17232b"),
        ("--muted", r"#485863"),
        ("--faint", r"#586973"),
        ("--accent", r"#17618f"),
        ("--accent-deep", r"#0d486c"),
        ("--ok", r"#1f6a55"),
        ("--warn", r"#7d5614"),
        ("--danger", r"#933c35"),
    )
    for name, value in token_patterns:
        if not re.search(
            rf"{re.escape(name)}\s*:\s*{value}\b", css, re.IGNORECASE
        ):
            errors.append(f"portal.css must define light token {name}: {value}")
    for name in (
        "--line",
        "--line-strong",
        "--grid",
        "--accent-soft",
        "--accent-line",
    ):
        if not re.search(rf"{re.escape(name)}\s*:", css):
            errors.append(f"portal.css must define token {name}")
    if not re.search(r"--radius\s*:\s*6px\b", css, re.IGNORECASE):
        errors.append("portal.css must use a 6px radius token")
    if not re.search(r"border-radius\s*:\s*(?:var\(--radius\)|6px)", css):
        errors.append("portal.css must apply 6px card radii")
    if re.search(r"color-scheme\s*:\s*dark", css, re.IGNORECASE):
        errors.append("portal.css must not force a dark color-scheme")

    font_checks = (
        ("--font", r"system-ui"),
        ("--font", r"-apple-system"),
        ("--font-display", r"Avenir Next|Segoe UI"),
        ("--mono", r"ui-monospace"),
    )
    for name, pattern in font_checks:
        match = re.search(rf"{re.escape(name)}\s*:\s*([^;]+);", css)
        if not match or not re.search(pattern, match.group(1), re.IGNORECASE):
            errors.append(
                f"portal.css {name} font stack must include {pattern}"
            )

    if not re.search(r"linear-gradient\s*\(\s*var\(--grid\)", css):
        errors.append("portal.css must use a subtle grid background from --grid")
    if not re.search(
        r"(?:site-header|header)[^{]*\{[^}]*"
        r"(?:box-shadow\s*:\s*inset\s+0\s+2px\s+0\s+var\(--accent\)|"
        r"border-(?:top|bottom)[^;]*var\(--accent\))",
        css,
        re.DOTALL | re.IGNORECASE,
    ):
        errors.append("portal.css must accent the header with the accent token")

    if re.search(r"@import\b", css, re.IGNORECASE):
        errors.append("portal.css must not contain @import")
    if re.search(r"url\s*\(\s*[\"']?\s*(?:https?:)?//", css, re.IGNORECASE):
        errors.append("portal.css must not contain external url(...) references")
    if re.search(r"https?://", css, re.IGNORECASE):
        errors.append("portal.css must not contain external URLs")

    if ".is-disabled" not in css or ":disabled" not in css:
        errors.append(
            "portal.css must style dimmed/disabled display-setting controls"
        )


def check_js(js: str, errors: list[str]) -> None:
    forbidden = (
        "innerHTML",
        "outerHTML",
        "insertAdjacentHTML",
        "document.write",
        "eval(",
        "new Function",
    )
    for token in forbidden:
        if token in js:
            errors.append(f"portal.js must not use {token}")
    if "textContent" not in js:
        errors.append("portal.js must render text with textContent")
    if "s.wifi_mac" not in js or "$('wifi-mac')" not in js:
        errors.append("portal.js must render status wifi_mac into #wifi-mac")

    if "X-MIRA-Request" in js:
        errors.append("portal.js must not send or mention X-MIRA-Request")
    if "X-Signet-Request" not in js:
        errors.append("portal.js must send the X-Signet-Request header")
    if not re.search(
        r"headers\s*\[\s*[\"']X-Signet-Request[\"']\s*\]\s*=\s*[\"']1[\"']", js
    ):
        errors.append("portal.js must send X-Signet-Request: 1")

    for field in (
        "led_brightness",
        "led_brightness_value",
        "quiet_enabled",
        "quiet_grace_seconds",
    ):
        if field not in js:
            errors.append(f"portal.js must reference {field!r}")

    for field in ("led_brightness", "quiet_enabled", "quiet_grace_seconds"):
        if not re.search(rf"\b{field}\s*:", js):
            errors.append(f"portal.js must submit {field!r} in the config payload")

    default_checks = (
        (
            "led_brightness",
            r"cfg\.led_brightness[^;\n]*\b15\b|\b15\b[^;\n]*cfg\.led_brightness",
            "default 15",
        ),
        (
            "quiet_enabled",
            r"cfg\.quiet_enabled\s*!==\s*false|quiet_enabled[^;\n]*\btrue\b",
            "default true",
        ),
        (
            "quiet_grace_seconds",
            r"cfg\.quiet_grace_seconds[^;\n]*\b60\b|\b60\b[^;\n]*cfg\.quiet_grace_seconds",
            "default 60",
        ),
    )
    for field, pattern, label in default_checks:
        if not re.search(pattern, js):
            errors.append(f"portal.js must load {field!r} with {label}")

    sync_fn = extract_function(js, "syncDisplaySettings")
    if sync_fn is None:
        errors.append("portal.js must define syncDisplaySettings()")
    else:
        for token in (
            "led_brightness_value",
            "textContent",
            "quiet_enabled",
            "quiet_grace_seconds",
            ".disabled",
        ):
            if token not in sync_fn:
                errors.append(
                    f"syncDisplaySettings() must manage {token!r}"
                )
        if not re.search(r"aria-disabled[\s\S]{0,120}busyState", sync_fn):
            errors.append(
                "syncDisplaySettings() must reflect busyState in aria-disabled"
            )

    busy_fn = extract_function(js, "busy")
    if busy_fn is None:
        errors.append("portal.js must define busy()")
    elif not re.search(
        r"if\s*\(\s*!on\s*\)[\s\S]{0,240}syncDisplaySettings\s*\(",
        busy_fn,
    ):
        errors.append(
            "busy(false) must re-apply syncDisplaySettings() after re-enabling fields"
        )

    for control, event in (
        ("led_brightness", "input"),
        ("quiet_enabled", "change"),
    ):
        pattern = (
            rf"\$\(\s*[\"']{control}[\"']\s*\)\.addEventListener\s*\(\s*"
            rf"[\"']{event}[\"']\s*,\s*syncDisplaySettings\s*\)"
        )
        if not re.search(pattern, js):
            errors.append(
                f"portal.js must call syncDisplaySettings on {control} {event}"
            )

    show_fn = extract_function(js, "showConfig")
    if show_fn is None:
        errors.append("portal.js must define showConfig()")
    else:
        if "syncDisplaySettings(" not in show_fn:
            errors.append("showConfig() must apply syncDisplaySettings()")

    check_setup_ap_js(js, errors)
    check_reset_js(js, errors)
    check_live_setup_messaging_js(js, errors)


def check_setup_ap_js(js: str, errors: list[str]) -> None:
    security_const = re.search(
        r"const\s+SETUP_AP_SECURITY\s*=\s*\[([^\]]*)\]", js
    )
    if security_const is None:
        errors.append("portal.js must define SETUP_AP_SECURITY allowed values")
    else:
        modes = re.findall(r"[\"']([^\"']+)[\"']", security_const.group(1))
        if modes != SETUP_AP_SECURITY_MODES:
            errors.append(
                "portal.js SETUP_AP_SECURITY values must be exactly "
                f"{SETUP_AP_SECURITY_MODES!r} (found {modes!r})"
            )

    show_fn = extract_function(js, "showConfig")
    if show_fn is not None:
        for token in (
            "setup_ap_ssid",
            "setup_ap_security",
            "setup_ap_password",
            "has_setup_ap_password",
        ):
            if token not in show_fn:
                errors.append(f"showConfig() must handle {token!r}")
        if not re.search(
            r"\$\(\s*[\"']setup_ap_password[\"']\s*\)\.value\s*=\s*[\"']{2}\s*;",
            show_fn,
        ):
            errors.append(
                "showConfig() must clear setup_ap_password instead of filling it"
            )

    for token in ("cfg.setup_ap_password", "saved.setup_ap_password"):
        if token in js:
            errors.append(
                f"portal.js must not read the write-only field via {token}"
            )

    for field in ("setup_ap_ssid", "setup_ap_security"):
        if not re.search(rf"\b{field}\s*:", js):
            errors.append(f"portal.js must submit {field!r} in the config payload")

    if not re.search(
        r"if\s*\(\s*apPassword\s*!==\s*[\"']{2}\s*\)\s*\{"
        r"[\s\S]{0,160}payload\.setup_ap_password\s*=\s*apPassword\s*;",
        js,
    ):
        errors.append(
            "portal.js must only include setup_ap_password when non-empty so "
            "blank preserves the stored password"
        )

    validate_fn = extract_function(js, "validateSetupApFields")
    if validate_fn is None:
        errors.append("portal.js must define validateSetupApFields()")
    else:
        for token in (
            "setup_ap_ssid",
            "setup_ap_security",
            "setup_ap_password",
            "SETUP_AP_SECURITY.includes",
            "32",
            "8",
            "63",
        ):
            if token not in validate_fn:
                errors.append(
                    f"validateSetupApFields() must validate {token!r}"
                )

    submit_body = extract_callback_body(
        js,
        r"\$\(\s*[\"']form[\"']\s*\)\.addEventListener\s*\(\s*"
        r"[\"']submit[\"']\s*,\s*async\s*\([^)]*\)\s*=>\s*\{",
    )
    if submit_body is None:
        errors.append("portal.js must define the form submit handler")
    else:
        validate_call = re.search(r"\bvalidateSetupApFields\s*\(\s*\)", submit_body)
        if validate_call is None:
            errors.append(
                "form submit handler must call validateSetupApFields()"
            )
        else:
            config_post = re.search(
                r"jsonRequest\s*\(\s*[\"']/api/config[\"']", submit_body
            )
            if config_post is not None and validate_call.start() > config_post.start():
                errors.append(
                    "form submit handler must validate setup AP fields before "
                    "posting /api/config"
                )


def check_reset_js(js: str, errors: list[str]) -> None:
    if js.count("/api/factory-reset") != 1:
        errors.append(
            "portal.js must reference /api/factory-reset exactly once in the "
            "normal-only reset handler"
        )

    render_fn = extract_function(js, "renderMode")
    if render_fn is None:
        errors.append("portal.js must define renderMode()")
    else:
        if not re.search(
            r"\$\(\s*[\"']reset-normal[\"']\s*\)\.hidden\s*=\s*!normalMode",
            render_fn,
        ):
            errors.append("renderMode() must hide reset-normal outside normal mode")
        if not re.search(
            r"\$\(\s*[\"']reset-setup[\"']\s*\)\.hidden\s*=\s*normalMode",
            render_fn,
        ):
            errors.append("renderMode() must hide reset-setup in normal mode")

    reset_fn = extract_function(js, "requestFactoryReset")
    if reset_fn is None:
        errors.append("portal.js must define requestFactoryReset()")
    else:
        if not re.search(
            r"if\s*\(\s*!normalMode\s*\)\s*return\s*;", reset_fn
        ):
            errors.append(
                "requestFactoryReset() must refuse to run when normalMode is false"
            )
        if "window.confirm(" not in reset_fn:
            errors.append("requestFactoryReset() must ask for window.confirm()")
        if "window.prompt(" not in reset_fn or "FACTORY-RESET" not in reset_fn:
            errors.append(
                "requestFactoryReset() must require typed FACTORY-RESET "
                "confirmation via window.prompt()"
            )
        if not re.search(
            r"jsonRequest\s*\(\s*[\"']/api/factory-reset[\"']\s*,", reset_fn
        ):
            errors.append("requestFactoryReset() must POST to /api/factory-reset")
        if not re.search(r"method\s*:\s*[\"']POST[\"']", reset_fn):
            errors.append("requestFactoryReset() must use POST")
        if not re.search(
            r"JSON\.stringify\s*\(\s*\{\s*confirm\s*:\s*[\"']factory-reset[\"']\s*\}\s*\)",
            reset_fn,
        ):
            errors.append(
                'requestFactoryReset() must post JSON {"confirm":"factory-reset"}'
            )
        if not re.search(r"reboot|erasing", reset_fn, re.IGNORECASE):
            errors.append(
                "requestFactoryReset() must show an erasing/rebooting state"
            )
        reset_flag = re.search(r"\bresetInProgress\s*=\s*true\b", reset_fn)
        reset_post = re.search(
            r"jsonRequest\s*\(\s*[\"']/api/factory-reset[\"']", reset_fn
        )
        if reset_flag is None:
            errors.append(
                "requestFactoryReset() must set resetInProgress before posting"
            )
        elif reset_post is not None and reset_flag.start() > reset_post.start():
            errors.append(
                "requestFactoryReset() must set resetInProgress before posting"
            )
        if not re.search(
            r"catch\s*\([^)]*\)\s*\{[\s\S]{0,200}resetInProgress\s*=\s*false",
            reset_fn,
        ):
            errors.append(
                "requestFactoryReset() must clear resetInProgress on failure"
            )

    can_poll_fn = extract_function(js, "consoleCanPoll")
    if can_poll_fn is None or "resetInProgress" not in can_poll_fn:
        errors.append(
            "consoleCanPoll() must block console polling while resetInProgress"
        )
    poll_fn = extract_function(js, "pollConsole")
    if poll_fn is None or not re.search(
        r"if\s*\(\s*consoleCanPoll\s*\(\s*\)\s*\)\s*scheduleConsolePoll\s*\(",
        poll_fn,
    ):
        errors.append(
            "pollConsole() finally must gate rescheduling through consoleCanPoll()"
        )

    if not re.search(
        r"\$\(\s*[\"']factory-reset[\"']\s*\)\.addEventListener\s*\(\s*"
        r"[\"']click[\"']\s*,\s*requestFactoryReset\s*\)",
        js,
    ):
        errors.append(
            "portal.js must wire the factory-reset button to requestFactoryReset"
        )


def check_live_setup_messaging_js(js: str, errors: list[str]) -> None:
    submit_body = extract_callback_body(
        js,
        r"\$\(\s*[\"']form[\"']\s*\)\.addEventListener\s*\(\s*"
        r"[\"']submit[\"']\s*,\s*async\s*\([^)]*\)\s*=>\s*\{",
    )
    if submit_body is None:
        errors.append("portal.js must define the form submit handler")
    else:
        if not re.search(
            r"normalMode\s*\?\s*[\"']Saved\. Signet One is rebooting\.[\"']",
            submit_body,
        ):
            errors.append(
                "portal.js must preserve the normal-mode reboot save message"
            )
        setup_save = re.search(
            r"normalMode\s*\?\s*[\"']Saved\. Signet One is rebooting\.[\"']\s*"
            r":\s*[\"']([^\"']+)[\"']",
            submit_body,
            re.S,
        )
        if setup_save is None:
            errors.append(
                "portal.js setup save path must pair the normal-mode reboot "
                "message with a live-apply setup message"
            )
        else:
            message = setup_save.group(1).lower()
            if "rebooting" in message or "closing" in message:
                errors.append(
                    "portal.js setup non-login save must not say it is "
                    "rebooting or closing the setup AP immediately"
                )
            if not re.search(r"stays\s+open\s+until", message):
                errors.append(
                    "portal.js setup save must say the setup AP stays open "
                    "until connectivity is ready"
                )
            for term in ("connecting", "wi-fi", "tailscale"):
                if term not in message:
                    errors.append(
                        f"portal.js setup save message must mention {term!r}"
                    )

        login_at = submit_body.find("if (data.login)")
        setup_login_at = submit_body.find("} else if (data.setup_login)")
        normal_else_at = submit_body.find("} else {", max(setup_login_at, 0))
        if login_at < 0 or setup_login_at <= login_at:
            errors.append(
                "portal.js form submit handler must keep data.login and "
                "data.setup_login branches"
            )
        else:
            login_block = submit_body[login_at:setup_login_at]
            login_lower = login_block.lower()
            if "reboot" in login_lower:
                errors.append(
                    "portal.js setup browser-login save must not mention rebooting"
                )
            for term in ("wi-fi", "tailscale", "login link", "stays open"):
                if term not in login_lower:
                    errors.append(
                        "portal.js setup browser-login save must mention "
                        f"{term!r} and that the setup AP stays open"
                    )
            if setup_login_at >= 0 and normal_else_at > setup_login_at:
                setup_login_block = submit_body[setup_login_at:normal_else_at]
                if "rebooting into the local setup access point" not in (
                    setup_login_block
                ):
                    errors.append(
                        "portal.js must keep the normal-mode setup_login "
                        "reboot messaging"
                    )

    if "rebooting and closing the setup access point" in js.lower():
        errors.append(
            "portal.js must not say a setup save is rebooting and closing the "
            "setup access point"
        )
    if re.search(r"10[\s-]*minutes?|10-minute", js, re.IGNORECASE):
        errors.append("portal.js must not mention a 10-minute setup timeout")

    render_fn = extract_function(js, "renderStatus")
    if render_fn is None:
        errors.append("portal.js must define renderStatus()")
    else:
        expected_completion = (
            "Login complete. Wi-Fi and Tailscale are connected; Signet One is "
            "closing the setup access point and switching to normal mode."
        )
        if expected_completion not in js:
            errors.append(
                "portal.js login completion message must be: "
                f"{expected_completion!r}"
            )
        completion = re.search(
            r"Login complete[\s\S]{0,200}", js
        )
        if completion and "reboot" in completion.group(0).lower():
            errors.append(
                "portal.js login completion must not say the device is rebooting"
            )

    poll_fn = extract_function(js, "pollStatus")
    if poll_fn is None:
        errors.append("portal.js must define pollStatus()")
    else:
        catch_match = re.search(
            r"catch\s*\([^)]*\)\s*\{([\s\S]*?)\}", poll_fn
        )
        if catch_match is None:
            errors.append("portal.js pollStatus() must handle status poll errors")
        else:
            catch_block = catch_match.group(1)
            if re.search(r"reboot", catch_block, re.IGNORECASE):
                errors.append(
                    "portal.js poll failure message must not claim setup AP "
                    "closure means reboot"
                )
            message_match = re.search(
                r"login-status[\"']\)\.textContent\s*=\s*[\"']([^\"']+)[\"']",
                catch_block,
            )
            if message_match is None:
                errors.append(
                    "portal.js poll failure must update the login status text"
                )
            else:
                message = message_match.group(1).lower()
                if not re.search(r"waiting\s+for", message):
                    errors.append(
                        "portal.js poll failure must say it is waiting for the device"
                    )
                if not re.search(
                    r"setup\s+access\s+point\s+(?:closes|will\s+close)\s+after"
                    r"[\s\S]{0,60}wi-fi[\s\S]{0,60}tailscale[\s\S]{0,40}connect",
                    message,
                ):
                    errors.append(
                        "portal.js poll failure must say the setup AP closes "
                        "after Wi-Fi and Tailscale connect"
                    )
                if not re.search(r"reconnect\s+to\s+wi-fi\s+if\s+it\s+closed", message):
                    errors.append(
                        "portal.js poll failure must tell users to reconnect to "
                        "Wi-Fi if the setup AP closed"
                    )


def main() -> int:
    errors: list[str] = []
    contents: dict[pathlib.Path, str] = {}
    for path in (HTML_PATH, CSS_PATH, JS_PATH):
        if not path.is_file():
            errors.append(f"missing portal asset: {path}")
            continue
        try:
            text = path.read_text(encoding="utf-8")
        except OSError as exc:
            errors.append(f"cannot read portal asset {path}: {exc}")
            continue
        if not text.strip():
            errors.append(f"portal asset is empty: {path}")
            continue
        contents[path] = text

    if HTML_PATH in contents:
        check_html(contents[HTML_PATH], errors)
    if CSS_PATH in contents:
        check_css(contents[CSS_PATH], errors)
    if JS_PATH in contents:
        check_js(contents[JS_PATH], errors)

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print("OK: portal markup")
    print("OK: portal light theme")
    print("OK: portal display controls")
    print("OK: portal fallback AP and factory-reset controls")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
