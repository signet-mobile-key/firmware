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
)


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
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
