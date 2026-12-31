#!/usr/bin/env python3
"""Validate the checked-in OpenAPI document and integration guide."""
from __future__ import annotations

import json
import pathlib
import re
import sys
from typing import Any

ROOT = pathlib.Path(__file__).resolve().parents[1]
SPEC_PATH = ROOT / "components/signet_web/assets/openapi.json"
ASSETS_DIR = ROOT / "components/signet_web/assets"
UI_ASSET_NAMES = ("api.html", "api.css", "api.js")
REQUIRED_HTML_IDS = (
    "api-app",
    "api-sidebar",
    "api-main",
    "api-error",
    "api-operation",
    "api-guide",
    "api-base",
)

REQUIRED_OPERATIONS = {
    ("get", "/api/status"),
    ("get", "/api/console"),
    ("get", "/api/config"),
    ("post", "/api/config"),
    ("post", "/api/scan"),
    ("post", "/api/reboot"),
    ("post", "/api/ota"),
    ("post", "/api/agent/request"),
    ("post", "/api/factory-reset"),
}

HTTP_METHODS = {
    "get",
    "put",
    "post",
    "delete",
    "options",
    "head",
    "patch",
    "trace",
}

REQUIRED_GUIDE_TERMS = [
    "base url",
    "setup portal",
    "https",
    "x-signet-request",
    "origin",
    "curl",
    "schema_version",
    "schema version 5",
    "wifi_networks",
    "wifi_mac",
    "vpn_auth_key",
    "setup_ap_ssid",
    "setup_ap_security",
    "setup_ap_password",
    "has_setup_ap_password",
    "wpa2-wpa3-psk",
    "wpa3-psk",
    "blank preserves",
    "no open mode",
    "led_brightness",
    "quiet_enabled",
    "quiet_grace_seconds",
    "console",
    "x-signet-console-cursor",
    "ota",
    "application/octet-stream",
    "active_partition",
    "agent",
    "factory-reset",
    "factory reset",
    "physical boot",
    "8-second",
    "tailnet peer",
    "even when web_tailnet_only is false",
    "409",
    "device_web.py",
    "192.168.4.1",
    "deferred main-loop",
    "without rebooting",
    "setup access point stays open until",
    "vpn disabled",
    "tailscale connected",
    "no longer tears down",
    "certificate/acme and https",
    "max_open_sockets = 3",
    "forced/recovery",
    "live only when changed",
    "next reboot",
    "800 ms delayed restart",
]

SETUP_AP_SECURITY_MODES = [
    "wpa2-psk",
    "wpa2-wpa3-psk",
    "wpa3-psk",
]

DISPLAY_SETTINGS = {
    "led_brightness": {
        "type": "integer",
        "minimum": 0,
        "maximum": 100,
        "default": 15,
    },
    "quiet_enabled": {
        "type": "boolean",
        "default": True,
    },
    "quiet_grace_seconds": {
        "type": "integer",
        "minimum": 5,
        "maximum": 86400,
        "default": 60,
    },
}

FORBIDDEN_IDENTITY_TERMS = ("x-mira-request", "mira_idf_dir", "legacy")


def load_spec() -> dict[str, Any]:
    with SPEC_PATH.open(encoding="utf-8") as handle:
        data = json.load(handle)
    if not isinstance(data, dict):
        raise ValueError("root of openapi.json must be a JSON object")
    return data


def non_empty_str(value: Any) -> bool:
    return isinstance(value, str) and bool(value.strip())


def resolve_json_pointer(root: Any, ref: str) -> tuple[bool, Any]:
    if not isinstance(ref, str) or not ref.startswith("#/"):
        return False, None
    node = root
    for raw in ref[2:].split("/"):
        part = raw.replace("~1", "/").replace("~0", "~")
        if isinstance(node, dict):
            if part not in node:
                return False, None
            node = node[part]
        elif isinstance(node, list):
            if not part.isdigit():
                return False, None
            index = int(part)
            if index >= len(node):
                return False, None
            node = node[index]
        else:
            return False, None
    return True, node


def check_status_examples(spec: dict[str, Any], errors: list[str]) -> None:
    checked = 0

    def check_example(node: Any, location: str) -> None:
        nonlocal checked
        if isinstance(node, dict):
            if isinstance(node.get("setup"), bool) and "login_probe" in node:
                checked += 1
                if node["setup"] is False and node.get("login_probe") is True:
                    errors.append(
                        f"{location}: normal portal status example must not "
                        "show login_probe true (only setup portal probes login)"
                    )
                if not re.fullmatch(
                    r"[0-9A-F]{2}(:[0-9A-F]{2}){5}", str(node.get("wifi_mac", ""))
                ):
                    errors.append(
                        f"{location}: status example must include an uppercase "
                        "colon-separated wifi_mac"
                    )
            for key, value in node.items():
                check_example(value, f"{location}.{key}")
        elif isinstance(node, list):
            for index, item in enumerate(node):
                check_example(item, f"{location}[{index}]")

    check_example(spec, "spec")
    guide = spec.get("x-signet-guide")
    sections = guide.get("sections") if isinstance(guide, dict) else None
    if isinstance(sections, list):
        for section_index, section in enumerate(sections):
            if not isinstance(section, dict):
                continue
            code = section.get("code")
            if not isinstance(code, list):
                continue
            for code_index, entry in enumerate(code):
                if not isinstance(entry, dict):
                    continue
                if entry.get("language") != "json":
                    continue
                try:
                    parsed = json.loads(str(entry.get("text", "")))
                except (TypeError, ValueError):
                    continue
                check_example(
                    parsed,
                    f"x-signet-guide.sections[{section_index}].code"
                    f"[{code_index}]",
                )
    if checked == 0:
        errors.append("status examples must include setup/login_probe fields")


def check_refs(spec: dict[str, Any], errors: list[str]) -> None:
    def walk(node: Any, stack: tuple[str, ...]) -> None:
        if isinstance(node, dict):
            if "$ref" in node:
                ref = node["$ref"]
                if not isinstance(ref, str) or not ref.startswith("#/"):
                    errors.append(f"non-local or malformed $ref: {ref!r}")
                    return
                if ref in stack:
                    errors.append(f"circular $ref: {' -> '.join(stack + (ref,))}")
                    return
                found, target = resolve_json_pointer(spec, ref)
                if not found:
                    errors.append(f"missing local $ref: {ref}")
                    return
                walk(target, stack + (ref,))
            for key, value in node.items():
                if key == "$ref":
                    continue
                walk(value, stack)
        elif isinstance(node, list):
            for item in node:
                walk(item, stack)

    walk(spec, ())


def check_structure(spec: dict[str, Any], errors: list[str]) -> list[str]:
    if spec.get("openapi") != "3.1.0":
        errors.append("openapi must be '3.1.0'")

    info = spec.get("info")
    if not isinstance(info, dict):
        errors.append("missing info object")
    else:
        for field in ("title", "version", "description"):
            if not non_empty_str(info.get(field)):
                errors.append(f"info.{field} must be non-empty")

    tag_names: list[str] = []
    tags = spec.get("tags")
    if not isinstance(tags, list) or not tags:
        errors.append("tags must be a non-empty list")
    else:
        for index, tag in enumerate(tags):
            if not isinstance(tag, dict) or not non_empty_str(tag.get("name")):
                errors.append(f"tags[{index}] must have a non-empty name")
                continue
            name = tag["name"]
            if name in tag_names:
                errors.append(f"duplicate tag: {name}")
            tag_names.append(name)

    if not isinstance(spec.get("paths"), dict) or not spec["paths"]:
        errors.append("paths must be a non-empty object")
    return tag_names


def check_operations(
    spec: dict[str, Any], tag_names: list[str], errors: list[str]
) -> None:
    paths = spec.get("paths")
    if not isinstance(paths, dict):
        return

    found: dict[tuple[str, str], dict[str, Any]] = {}
    for path, item in paths.items():
        if not isinstance(path, str) or not isinstance(item, dict):
            errors.append(f"path entry {path!r} must map to an object")
            continue
        for method, operation in item.items():
            lower_method = method.lower()
            if lower_method not in HTTP_METHODS:
                continue
            if not isinstance(operation, dict):
                errors.append(f"{method.upper()} {path} operation must be an object")
                continue
            key = (lower_method, path)
            if key not in REQUIRED_OPERATIONS:
                errors.append(f"stale operation: {method.upper()} {path}")
                continue
            found[key] = operation

    for method, path in sorted(REQUIRED_OPERATIONS - set(found)):
        errors.append(f"missing operation: {method.upper()} {path}")

    operation_ids: dict[str, str] = {}
    for (method, path), operation in sorted(found.items()):
        label = f"{method.upper()} {path}"
        op_id = operation.get("operationId")
        if not non_empty_str(op_id):
            errors.append(f"{label}: operationId must be non-empty")
        elif op_id in operation_ids:
            errors.append(
                f"{label}: duplicate operationId {op_id!r} "
                f"(also used by {operation_ids[op_id]})"
            )
        else:
            operation_ids[op_id] = label

        if not non_empty_str(operation.get("summary")):
            errors.append(f"{label}: summary must be non-empty")
        description = operation.get("description")
        if not non_empty_str(description):
            errors.append(f"{label}: description must be non-empty")
            description = ""
        lower_desc = description.lower()

        op_tags = operation.get("tags")
        if not isinstance(op_tags, list) or not op_tags:
            errors.append(f"{label}: tags must be a non-empty list")
        else:
            for tag in op_tags:
                if not isinstance(tag, str) or tag not in tag_names:
                    errors.append(f"{label}: tag {tag!r} is not defined in top-level tags")

        responses = operation.get("responses")
        if not isinstance(responses, dict) or not responses:
            errors.append(f"{label}: responses must be a non-empty object")
        else:
            for status, response in responses.items():
                if not isinstance(response, dict):
                    errors.append(f"{label}: response {status} must be an object")
                    continue
                if "$ref" in response:
                    found_ref, target = resolve_json_pointer(spec, response["$ref"])
                    if not found_ref or not isinstance(target, dict):
                        continue
                    response = target
                if not non_empty_str(response.get("description")):
                    errors.append(f"{label}: response {status} needs a description")

        if "setup portal" not in lower_desc or "normal portal" not in lower_desc:
            errors.append(
                f"{label}: description must mention setup portal and normal portal availability"
            )

        if method == "post" and "x-signet-request" not in lower_desc:
            errors.append(f"{label}: POST description must mention X-Signet-Request")

        if op_id in ("uploadOta", "agentRequest"):
            if not (
                "normal" in lower_desc
                and "tailnet" in lower_desc
                and "only" in lower_desc
            ):
                errors.append(
                    f"{label}: {op_id} description must mention normal-mode/tailnet restriction"
                )

        if op_id in ("getConfig", "updateConfig"):
            if "schema version 5" not in lower_desc:
                errors.append(
                    f"{label}: description must mention configuration schema version 5"
                )

        if (method, path) == ("post", "/api/factory-reset"):
            if op_id != "factoryReset":
                errors.append(f"{label}: operationId must be 'factoryReset'")
            for phrase in (
                "not available on the setup portal",
                "physical boot",
                "8-second",
                "tailnet peer",
                "even when web_tailnet_only is false",
                "x-signet-request: 1",
                "application/json",
                '{"confirm":"factory-reset"}',
                "no trailing",
            ):
                if phrase not in lower_desc:
                    errors.append(
                        f"{label}: description must mention {phrase!r}"
                    )
            if not non_empty_str(operation.get("x-signet-confirm")):
                errors.append(f"{label}: x-signet-confirm must be non-empty")
            request_body = operation.get("requestBody")
            if not isinstance(request_body, dict) or request_body.get("required") is not True:
                errors.append(f"{label}: requestBody must be required")
            else:
                content = request_body.get("content")
                json_content = content.get("application/json") if isinstance(content, dict) else None
                schema = json_content.get("schema") if isinstance(json_content, dict) else None
                if isinstance(schema, dict) and "$ref" in schema:
                    found_ref, schema = resolve_json_pointer(spec, schema["$ref"])
                    if not found_ref:
                        schema = None
                props = schema.get("properties") if isinstance(schema, dict) else None
                confirm = props.get("confirm") if isinstance(props, dict) else None
                if not isinstance(confirm, dict) or confirm.get("const") != "factory-reset":
                    errors.append(
                        f"{label}: application/json request schema must require "
                        "confirm const 'factory-reset'"
                    )
                required = schema.get("required") if isinstance(schema, dict) else None
                if not isinstance(required, list) or "confirm" not in required:
                    errors.append(f"{label}: request schema must require 'confirm'")
                if isinstance(schema, dict) and schema.get("additionalProperties") is not False:
                    errors.append(
                        f"{label}: request schema must set additionalProperties=false"
                    )
            responses = operation.get("responses")
            if isinstance(responses, dict):
                for status in ("200", "400", "403", "409"):
                    if status not in responses:
                        errors.append(f"{label}: missing response {status}")
                ok_response = responses.get("200")
                if isinstance(ok_response, dict):
                    content = ok_response.get("content")
                    json_content = content.get("application/json") if isinstance(content, dict) else None
                    schema = json_content.get("schema") if isinstance(json_content, dict) else None
                    if not isinstance(schema, dict) or schema.get("$ref") != "#/components/schemas/FactoryResetResult":
                        errors.append(
                            f"{label}: 200 response must reference FactoryResetResult"
                        )
                forbidden = responses.get("403")
                if isinstance(forbidden, dict):
                    desc = str(forbidden.get("description", "")).lower()
                    if "tailnet" not in desc or "setup" not in desc:
                        errors.append(
                            f"{label}: 403 description must mention tailnet and setup"
                        )
                bad = responses.get("400")
                if isinstance(bad, dict):
                    desc = str(bad.get("description", "")).lower()
                    if "confirm" not in desc:
                        errors.append(
                            f"{label}: 400 description must mention exact confirmation"
                        )


def check_config_example(
    node: Any, location: str, errors: list[str]
) -> None:
    if isinstance(node, dict):
        schema_version = node.get("schema_version")
        looks_like_config = not location.endswith(".properties") and (
            any(field in node for field in DISPLAY_SETTINGS)
            or ("schema_version" in node and not isinstance(schema_version, dict))
        )
        if looks_like_config:
            if not isinstance(schema_version, int) or isinstance(schema_version, bool):
                errors.append(
                    f"{location}: config example schema_version must be integer 5 "
                    f"(found {schema_version!r})"
                )
            elif schema_version != 5:
                errors.append(
                    f"{location}: schema_version example must be 5 "
                    f"(found {schema_version!r})"
                )
            for field in DISPLAY_SETTINGS:
                if field not in node:
                    errors.append(
                        f"{location}: schema_version 5 example is missing {field!r}"
                    )
            for field in ("setup_ap_ssid", "setup_ap_security"):
                if field not in node:
                    errors.append(
                        f"{location}: schema_version 5 example is missing {field!r}"
                    )
            security = node.get("setup_ap_security")
            if security is not None and security not in SETUP_AP_SECURITY_MODES:
                errors.append(
                    f"{location}: setup_ap_security example must be one of "
                    f"{SETUP_AP_SECURITY_MODES!r}"
                )
            if "setup_ap_password" in node:
                if node.get("setup_ap_password") != "":
                    errors.append(
                        f"{location}: setup_ap_password example must be blank "
                        "(write-only, blank preserves)"
                    )
                if "has_setup_ap_password" in node:
                    errors.append(
                        f"{location}: config example must not mix public "
                        "has_setup_ap_password and write-only setup_ap_password"
                    )
            elif "has_setup_ap_password" not in node:
                errors.append(
                    f"{location}: config example must include setup_ap_password "
                    "(update) or has_setup_ap_password (public)"
                )
        for key, value in node.items():
            check_config_example(value, f"{location}.{key}", errors)
    elif isinstance(node, list):
        for index, item in enumerate(node):
            check_config_example(item, f"{location}[{index}]", errors)


def check_config_schemas(spec: dict[str, Any], errors: list[str]) -> None:
    components = spec.get("components")
    schemas = components.get("schemas") if isinstance(components, dict) else None
    if not isinstance(schemas, dict):
        errors.append("components.schemas must be an object")
        return
    for schema_name in ("ConfigPublic", "ConfigUpdate"):
        schema = schemas.get(schema_name)
        label = f"components.schemas.{schema_name}"
        if not isinstance(schema, dict):
            errors.append(f"{label} is missing")
            continue
        properties = schema.get("properties")
        if not isinstance(properties, dict):
            errors.append(f"{label}.properties must be an object")
            continue
        schema_version = properties.get("schema_version")
        if not isinstance(schema_version, dict):
            errors.append(f"{label}.properties.schema_version is missing")
        else:
            if schema_version.get("type") != "integer":
                errors.append(f"{label}.schema_version must be an integer schema")
            if schema_version.get("const") != 5:
                errors.append(f"{label}.schema_version const must be 5")
        for field, expected in DISPLAY_SETTINGS.items():
            prop = properties.get(field)
            if not isinstance(prop, dict):
                errors.append(f"{label}.properties.{field} is missing")
                continue
            if prop.get("type") != expected["type"]:
                errors.append(
                    f"{label}.{field} type must be {expected['type']!r}"
                )
            for key in ("minimum", "maximum", "default"):
                if key in expected and prop.get(key) != expected[key]:
                    errors.append(
                        f"{label}.{field}.{key} must be {expected[key]!r}"
                    )
        ap_ssid = properties.get("setup_ap_ssid")
        if not isinstance(ap_ssid, dict):
            errors.append(f"{label}.properties.setup_ap_ssid is missing")
        else:
            if ap_ssid.get("type") != "string" or ap_ssid.get("maxLength") != 32:
                errors.append(
                    f"{label}.setup_ap_ssid must be a string with maxLength 32"
                )
            if "printable" not in str(ap_ssid.get("description", "")).lower():
                errors.append(
                    f"{label}.setup_ap_ssid must document the printable-ASCII "
                    "restriction"
                )
        ap_security = properties.get("setup_ap_security")
        if not isinstance(ap_security, dict):
            errors.append(f"{label}.properties.setup_ap_security is missing")
        else:
            if ap_security.get("type") != "string":
                errors.append(f"{label}.setup_ap_security must be a string schema")
            if ap_security.get("enum") != SETUP_AP_SECURITY_MODES:
                errors.append(
                    f"{label}.setup_ap_security enum must be exactly "
                    f"{SETUP_AP_SECURITY_MODES!r}"
                )
        example = schema.get("example")
        if not isinstance(example, dict):
            errors.append(f"{label}.example must be an object")
        else:
            if example.get("schema_version") != 5:
                errors.append(f"{label}.example.schema_version must be 5")
            for field in DISPLAY_SETTINGS:
                if field not in example:
                    errors.append(f"{label}.example is missing {field!r}")
            for field in ("setup_ap_ssid", "setup_ap_security"):
                if field not in example:
                    errors.append(f"{label}.example is missing {field!r}")
        if schema_name == "ConfigPublic":
            has_pw = properties.get("has_setup_ap_password")
            if not isinstance(has_pw, dict):
                errors.append(
                    f"{label}.properties.has_setup_ap_password is missing"
                )
            elif has_pw.get("type") != "boolean":
                errors.append(
                    f"{label}.has_setup_ap_password must be a boolean schema"
                )
            if "setup_ap_password" in properties:
                errors.append(
                    f"{label} must not expose write-only setup_ap_password"
                )
            if isinstance(example, dict):
                if "has_setup_ap_password" not in example:
                    errors.append(
                        f"{label}.example is missing 'has_setup_ap_password'"
                    )
                if "setup_ap_password" in example:
                    errors.append(
                        f"{label}.example must not expose setup_ap_password"
                    )
            required = schema.get("required")
            if not isinstance(required, list):
                errors.append(f"{label}.required must be a list")
            else:
                for field in (
                    "schema_version",
                    *DISPLAY_SETTINGS,
                    "setup_ap_ssid",
                    "setup_ap_security",
                    "has_setup_ap_password",
                ):
                    if field not in required:
                        errors.append(f"{label}.required is missing {field!r}")
        if schema_name == "ConfigUpdate":
            ap_password = properties.get("setup_ap_password")
            if not isinstance(ap_password, dict):
                errors.append(
                    f"{label}.properties.setup_ap_password is missing"
                )
            else:
                if ap_password.get("type") != "string":
                    errors.append(
                        f"{label}.setup_ap_password must be a string schema"
                    )
                if ap_password.get("writeOnly") is not True:
                    errors.append(
                        f"{label}.setup_ap_password must be writeOnly: true"
                    )
                if ap_password.get("maxLength") != 63:
                    errors.append(
                        f"{label}.setup_ap_password maxLength must be 63"
                    )
                desc = str(ap_password.get("description", "")).lower()
                if "blank" not in desc or "preserv" not in desc:
                    errors.append(
                        f"{label}.setup_ap_password must document blank-preserves"
                    )
            if isinstance(example, dict):
                if example.get("setup_ap_password") != "":
                    errors.append(
                        f"{label}.example.setup_ap_password must be present and blank"
                    )
                if "has_setup_ap_password" in example:
                    errors.append(
                        f"{label}.example must not include has_setup_ap_password"
                    )

    update_result = schemas.get("ConfigUpdateResult")
    update_label = "components.schemas.ConfigUpdateResult"
    if not isinstance(update_result, dict):
        errors.append(f"{update_label} is missing")
    else:
        properties = update_result.get("properties")
        reboot_prop = (
            properties.get("reboot") if isinstance(properties, dict) else None
        )
        reboot_desc = (
            str(reboot_prop.get("description", "")).lower()
            if isinstance(reboot_prop, dict)
            else ""
        )
        if "normal portal" not in reboot_desc or "setup portal" not in reboot_desc:
            errors.append(
                f"{update_label}.reboot must document normal portal restart "
                "and setup portal live-apply behavior"
            )
        if "without rebooting" not in reboot_desc:
            errors.append(
                f"{update_label}.reboot must state that the setup portal "
                "applies live without rebooting"
            )

    result = schemas.get("FactoryResetResult")
    result_label = "components.schemas.FactoryResetResult"
    if not isinstance(result, dict):
        errors.append(f"{result_label} is missing")
    else:
        properties = result.get("properties")
        if not isinstance(properties, dict):
            errors.append(f"{result_label}.properties must be an object")
        else:
            for field in ("ok", "factory_reset", "reboot"):
                prop = properties.get(field)
                if not isinstance(prop, dict):
                    errors.append(f"{result_label}.properties.{field} is missing")
                elif prop.get("type") != "boolean" or prop.get("const") is not True:
                    errors.append(
                        f"{result_label}.{field} must be boolean const true"
                    )
        required = result.get("required")
        if not isinstance(required, list):
            errors.append(f"{result_label}.required must be a list")
        else:
            for field in ("ok", "factory_reset", "reboot"):
                if field not in required:
                    errors.append(f"{result_label}.required is missing {field!r}")
        example = result.get("example")
        if not isinstance(example, dict) or example != {
            "ok": True,
            "factory_reset": True,
            "reboot": True,
        }:
            errors.append(
                f"{result_label}.example must be "
                '{"ok": true, "factory_reset": true, "reboot": true}'
            )
    confirmation = schemas.get("FactoryResetRequest")
    confirm_label = "components.schemas.FactoryResetRequest"
    if not isinstance(confirmation, dict):
        errors.append(f"{confirm_label} is missing")
    else:
        if confirmation.get("additionalProperties") is not False:
            errors.append(f"{confirm_label}.additionalProperties must be false")
        confirm_prop = (confirmation.get("properties") or {}).get("confirm")
        if not isinstance(confirm_prop, dict) or confirm_prop.get("const") != "factory-reset":
            errors.append(
                f"{confirm_label}.properties.confirm const must be 'factory-reset'"
            )
        if "confirm" not in (confirmation.get("required") or []):
            errors.append(f"{confirm_label}.required must include 'confirm'")

    check_config_example(spec, "spec", errors)


def check_live_setup_config_docs(spec: dict[str, Any], errors: list[str]) -> None:
    paths = spec.get("paths")
    item = paths.get("/api/config") if isinstance(paths, dict) else None
    post = item.get("post") if isinstance(item, dict) else None
    if not isinstance(post, dict):
        return
    label = "POST /api/config"
    description = str(post.get("description", ""))
    lower_desc = description.lower()
    for phrase in (
        "deferred main-loop",
        "live apply",
        "without rebooting",
        "setup access point stays open until",
        "vpn disabled",
        "tailscale connected",
        "no longer tears down",
        "certificate/acme and https",
        "deferred until the setup access point closes",
        "max_open_sockets = 3",
        "forced/recovery",
        "live only when changed",
        "next reboot",
        "800 ms delayed restart",
    ):
        if phrase not in lower_desc:
            errors.append(
                f"{label}: description must document live setup detail {phrase!r}"
            )
    if not re.search(
        r"wi-fi\s+is\s+connected\s+and\s+(?:\(?\s*)?vpn\s+disabled\s+or\s+"
        r"tailscale\s+connected",
        lower_desc,
    ):
        errors.append(
            f"{label}: description must state the setup AP closes only after "
            "Wi-Fi is connected and VPN is disabled or Tailscale is connected"
        )

    responses = post.get("responses")
    ok_response = responses.get("200") if isinstance(responses, dict) else None
    content = ok_response.get("content") if isinstance(ok_response, dict) else None
    json_content = (
        content.get("application/json") if isinstance(content, dict) else None
    )
    examples = (
        json_content.get("examples") if isinstance(json_content, dict) else None
    )
    if not isinstance(examples, dict) or not examples:
        errors.append(
            f"{label}: 200 response must define application/json examples"
        )
        return
    setup_live = {"ok": True, "reboot": False}
    setup_login = {"ok": True, "reboot": False, "login": True}
    normal_reboot = {"ok": True, "reboot": True}
    found_setup_live = False
    found_setup_login = False
    found_normal_reboot = False
    for key, example in examples.items():
        if not isinstance(example, dict):
            continue
        value = example.get("value")
        summary = str(example.get("summary", "")).lower()
        if value == setup_live and "setup" in summary and (
            "live" in summary or "without reboot" in summary
        ):
            found_setup_live = True
        if value == setup_login and "setup" in summary:
            found_setup_login = True
        if value == normal_reboot and "normal" in summary:
            found_normal_reboot = True
        if value == normal_reboot and "setup" in summary:
            errors.append(
                f"{label}: example {key!r} documents stale setup reboot behavior"
            )
    if not found_setup_live:
        errors.append(
            f"{label}: examples must include setup live-apply response "
            '{"ok": true, "reboot": false}'
        )
    if not found_setup_login:
        errors.append(
            f"{label}: examples must include setup login response "
            '{"ok": true, "reboot": false, "login": true}'
        )
    if not found_normal_reboot:
        errors.append(
            f"{label}: examples must keep the normal-portal reboot response "
            '{"ok": true, "reboot": true}'
        )


def check_config_response_guide_examples(
    spec: dict[str, Any], errors: list[str]
) -> None:
    guide = spec.get("x-signet-guide")
    sections = guide.get("sections") if isinstance(guide, dict) else None
    if not isinstance(sections, list):
        return
    found = False
    for section in sections:
        if not isinstance(section, dict):
            continue
        code = section.get("code")
        if not isinstance(code, list):
            continue
        for entry in code:
            if not isinstance(entry, dict):
                continue
            if "config update response examples" not in str(
                entry.get("title", "")
            ).lower():
                continue
            found = True
            try:
                parsed = json.loads(str(entry.get("text", "")))
            except (TypeError, ValueError) as exc:
                errors.append(
                    "x-signet-guide config update response examples: invalid JSON: "
                    f"{exc}"
                )
                continue
            if not isinstance(parsed, list):
                errors.append(
                    "x-signet-guide config update response examples must be a list"
                )
                continue
            responses = []
            for item in parsed:
                if isinstance(item, dict) and isinstance(item.get("response"), dict):
                    scenario = str(item.get("scenario", "")).lower()
                    responses.append((scenario, item["response"]))
            if not any(
                response == {"ok": True, "reboot": False}
                and "setup" in scenario
                and ("live" in scenario or "without reboot" in scenario)
                for scenario, response in responses
            ):
                errors.append(
                    "x-signet-guide config update response examples must include "
                    "setup live apply {\"ok\": true, \"reboot\": false}"
                )
            if not any(
                response == {"ok": True, "reboot": False, "login": True}
                and "setup" in scenario
                for scenario, response in responses
            ):
                errors.append(
                    "x-signet-guide config update response examples must include "
                    "setup login response"
                )
            if not any(
                response == {"ok": True, "reboot": True}
                and "normal" in scenario
                for scenario, response in responses
            ):
                errors.append(
                    "x-signet-guide config update response examples must keep "
                    "normal reboot response"
                )
            if any(
                response == {"ok": True, "reboot": True} and "setup" in scenario
                for scenario, response in responses
            ):
                errors.append(
                    "x-signet-guide config update response examples must not "
                    "document setup reboot behavior"
                )
    if not found:
        errors.append(
            "x-signet-guide must include a 'Config update response examples' "
            "JSON code block"
        )


def collect_strings(node: Any, out: list[str]) -> None:
    if isinstance(node, str):
        out.append(node)
    elif isinstance(node, dict):
        for value in node.values():
            collect_strings(value, out)
    elif isinstance(node, list):
        for item in node:
            collect_strings(item, out)


def check_guide(spec: dict[str, Any], errors: list[str]) -> None:
    guide = spec.get("x-signet-guide")
    if not isinstance(guide, dict):
        errors.append("missing x-signet-guide object")
        return
    sections = guide.get("sections")
    if not isinstance(sections, list) or not sections:
        errors.append("x-signet-guide.sections must be a non-empty list")
        return

    for index, section in enumerate(sections):
        label = f"x-signet-guide.sections[{index}]"
        if not isinstance(section, dict):
            errors.append(f"{label} must be an object")
            continue
        if not non_empty_str(section.get("id")):
            errors.append(f"{label}.id must be non-empty")
        if not non_empty_str(section.get("title")):
            errors.append(f"{label}.title must be non-empty")
        body = section.get("body")
        if not isinstance(body, list) or not body:
            errors.append(f"{label}.body must be a non-empty list")
        else:
            for body_index, paragraph in enumerate(body):
                if not non_empty_str(paragraph):
                    errors.append(
                        f"{label}.body[{body_index}] must be a non-empty string"
                    )
        code = section.get("code")
        if code is not None:
            if not isinstance(code, list):
                errors.append(f"{label}.code must be a list")
                continue
            for code_index, entry in enumerate(code):
                code_label = f"{label}.code[{code_index}]"
                if not isinstance(entry, dict):
                    errors.append(f"{code_label} must be an object")
                    continue
                if not non_empty_str(entry.get("title")):
                    errors.append(f"{code_label}.title must be non-empty")
                if not non_empty_str(entry.get("language")):
                    errors.append(f"{code_label}.language must be non-empty")
                if not non_empty_str(entry.get("text")):
                    errors.append(f"{code_label}.text must be non-empty")
                    continue
                if entry.get("language") == "json":
                    try:
                        parsed_example = json.loads(entry["text"])
                    except (TypeError, ValueError) as exc:
                        errors.append(f"{code_label}: invalid JSON example: {exc}")
                    else:
                        check_config_example(parsed_example, code_label, errors)

    strings: list[str] = []
    collect_strings(guide, strings)
    guide_text = "\n".join(strings).lower()
    for term in REQUIRED_GUIDE_TERMS:
        if term not in guide_text:
            errors.append(f"x-signet-guide text is missing required topic: {term!r}")


def check_ui_html(html: str, errors: list[str]) -> None:
    if not re.search(r"<!doctype\s+html>", html, re.IGNORECASE):
        errors.append("api.html must start with <!doctype html>")
    if not re.search(r"<html\b[^>]*\blang\s*=\s*[\"']en[\"']", html, re.IGNORECASE):
        errors.append('api.html must set lang="en"')
    if not re.search(
        r"<meta\b[^>]*\bname\s*=\s*[\"']viewport[\"']", html, re.IGNORECASE
    ):
        errors.append("api.html must include a viewport meta tag")
    if not re.search(r"<title>\s*Signet One API\s*</title>", html, re.IGNORECASE):
        errors.append("api.html title must be Signet One API")

    for element_id in REQUIRED_HTML_IDS:
        if not re.search(
            rf"\bid\s*=\s*[\"']{re.escape(element_id)}[\"']", html, re.IGNORECASE
        ):
            errors.append(f"api.html is missing required id {element_id!r}")

    if not re.search(
        r"<a\b[^>]*\bhref\s*=\s*[\"']/api/openapi\.json[\"'][^>]*>"
        r"\s*OpenAPI reference\s*</a>",
        html,
        re.IGNORECASE,
    ):
        errors.append(
            "api.html must link the phrase 'OpenAPI reference' to /api/openapi.json"
        )

    link_tags = re.findall(r"<link\b[^>]*>", html, re.IGNORECASE)
    stylesheet_hrefs: list[str] = []
    for tag in link_tags:
        rel_match = re.search(
            r"\brel\s*=\s*[\"']([^\"']*)[\"']", tag, re.IGNORECASE
        )
        href_match = re.search(
            r"\bhref\s*=\s*[\"']([^\"']*)[\"']", tag, re.IGNORECASE
        )
        rel = rel_match.group(1).lower() if rel_match else ""
        href = href_match.group(1) if href_match else ""
        if "stylesheet" in rel.split():
            stylesheet_hrefs.append(href)
        elif href:
            errors.append(f"api.html contains unexpected <link> href {href!r}")
    if stylesheet_hrefs != ["/api/docs.css"]:
        errors.append(
            "api.html must load exactly one stylesheet at /api/docs.css "
            f"(found {stylesheet_hrefs!r})"
        )

    script_tags = re.findall(r"<script\b([^>]*)>(.*?)</script>", html, re.IGNORECASE | re.DOTALL)
    script_srcs: list[str] = []
    for attrs, body in script_tags:
        src_match = re.search(
            r"\bsrc\s*=\s*[\"']([^\"']+)[\"']", attrs, re.IGNORECASE
        )
        if not src_match:
            errors.append("api.html contains a <script> tag without src")
        else:
            script_srcs.append(src_match.group(1))
        if body.strip():
            errors.append("api.html must not contain inline script content")
    if script_srcs != ["/api/docs.js"]:
        errors.append(
            "api.html must load exactly one script at /api/docs.js "
            f"(found {script_srcs!r})"
        )

    if re.search(r"<style\b", html, re.IGNORECASE):
        errors.append("api.html must not contain <style> blocks")
    if re.search(r"\sstyle\s*=", html, re.IGNORECASE):
        errors.append("api.html must not contain inline style= attributes")
    if re.search(r"\son[a-z][a-z0-9_-]*\s*=", html, re.IGNORECASE):
        errors.append("api.html must not contain inline event handler attributes")


def check_ui_asset_safety(names: list[str], contents: dict[str, str], errors: list[str]) -> None:
    for name in names:
        text = contents[name]
        if re.search(r"https?://", text, re.IGNORECASE):
            errors.append(f"{name} must not contain http:// or https:// URLs")
        if re.search(r"@import\b", text, re.IGNORECASE):
            errors.append(f"{name} must not contain @import")
        if re.search(r"url\s*\(\s*[\"']?\s*(?:https?:)?//", text, re.IGNORECASE):
            errors.append(f"{name} must not contain external url(...) references")


def check_ui_css(css: str, errors: list[str]) -> None:
    tokens = {
        "--bg": "#edf1f3",
        "--surface": "#fbfdfd",
        "--ink": "#10191f",
        "--text": "#17232b",
        "--muted": "#485863",
        "--accent": "#17618f",
        "--accent-deep": "#0d486c",
        "--ok": "#1f6a55",
        "--danger": "#933c35",
    }
    for name, value in tokens.items():
        if not re.search(
            rf"{re.escape(name)}\s*:\s*{re.escape(value)}\b",
            css,
            re.IGNORECASE,
        ):
            errors.append(f"api.css must define light token {name}: {value}")
    if re.search(r"color-scheme\s*:\s*dark", css, re.IGNORECASE):
        errors.append("api.css must not force a dark color-scheme")
    if re.search(r"prefers-color-scheme\s*:\s*dark", css, re.IGNORECASE):
        errors.append("api.css must not include a dark-mode palette")
    if not re.search(r"--radius\s*:\s*6px\b", css, re.IGNORECASE):
        errors.append("api.css must use a 6px radius token")
    if not re.search(r"linear-gradient\s*\(\s*var\(--grid\)", css):
        errors.append("api.css must use the shared subtle grid background")
    if not re.search(
        r"(?:topbar|header)[^{]*\{[^}]*"
        r"(?:box-shadow\s*:\s*inset\s+0\s+2px\s+0\s+var\(--accent\)|"
        r"border-(?:top|bottom)[^;]*var\(--accent\))",
        css,
        re.DOTALL | re.IGNORECASE,
    ):
        errors.append("api.css must accent the header with the accent token")


def check_ui_js(js: str, errors: list[str]) -> None:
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
            errors.append(f"api.js must not use {token}")

    if "textContent" not in js:
        errors.append("api.js must render text with textContent")

    for name in ("safeSameOriginURL", "shellQuote"):
        pattern = (
            rf"\b(?:function\s+{name}\s*\(|"
            rf"(?:const|let|var)\s+{name}\s*=)"
        )
        if not re.search(pattern, js):
            errors.append(f"api.js must define {name}")

    if "new URL(" not in js:
        errors.append("api.js safeSameOriginURL must construct a URL object")
    if "window.location.origin" not in js:
        errors.append("api.js same-origin checks must use window.location.origin")
    if not re.search(r"\.origin\s*!==?\s*window\.location\.origin", js):
        errors.append("api.js safeSameOriginURL must reject mismatched origins")
    if not re.search(r"startsWith\(\s*[\"']/api[\"']\s*\)", js):
        errors.append("api.js safeSameOriginURL must require an /api path")

    fetch_args = [
        match.group(1).strip()
        for match in re.finditer(r"\bfetch\s*\(\s*([^,\n)]+)", js)
    ]
    if not fetch_args:
        errors.append("api.js must perform a fetch() request")
    for argument in fetch_args:
        if argument[:1] in ("\"", "'", "`"):
            errors.append(
                "api.js fetch() calls must use a same-origin validated URL, "
                f"not literal {argument!r}"
            )
    if len(re.findall(r"safeSameOriginURL\s*\(", js)) < 2:
        errors.append("api.js fetch() calls must be guarded by safeSameOriginURL")

    if "/api/openapi.json" not in js:
        errors.append("api.js must fetch /api/openapi.json")
    if "no-store" not in js:
        errors.append('api.js spec fetch must use cache: "no-store"')

    for token in (
        "api-sidebar",
        "api-main",
        "api-error",
        "api-operation",
        "api-guide",
        "x-signet-guide",
    ):
        if token not in js:
            errors.append(f"api.js must render {token}")

    if "query" not in js:
        errors.append("api.js must render query parameter inputs")
    if not re.search(r"createElement\(\s*[\"']input[\"']\s*\)", js):
        errors.append("api.js must create parameter input elements")
    if not re.search(r"createElement\(\s*[\"']textarea[\"']\s*\)", js):
        errors.append("api.js must create a JSON body textarea editor")
    if "JSON.stringify" not in js:
        errors.append("api.js must serialize JSON request bodies")

    if "application/octet-stream" not in js:
        errors.append("api.js must handle application/octet-stream request bodies")
    if not re.search(r"\.size\b", js):
        errors.append("api.js must show the selected binary file size")
    if not re.search(r"selected", js, re.IGNORECASE):
        errors.append("api.js must show selected-file state")
    if not re.search(r"no file selected", js, re.IGNORECASE):
        errors.append("api.js must show a no-file-selected validation error")

    if "X-Signet-Request" not in js:
        errors.append("api.js must add the X-Signet-Request header")
    if "headers.has(" not in js:
        errors.append(
            "api.js must not overwrite an existing X-Signet-Request header"
        )
    if not (
        re.search(r"[\"']GET[\"']", js) and re.search(r"[\"']HEAD[\"']", js)
    ):
        errors.append("api.js must restrict the automatic header to non-GET/HEAD methods")

    if "curl" not in js:
        errors.append("api.js must render a copyable curl preview")
    if len(re.findall(r"\bshellQuote\s*\(", js)) < 2:
        errors.append("api.js curl preview must escape values with shellQuote")
    if "clipboard" not in js:
        errors.append("api.js must provide a copy action")

    if "status" not in js:
        errors.append("api.js must render response status")
    if "performance.now" not in js:
        errors.append("api.js must render response elapsed time")
    if not re.search(r"JSON\.stringify\([^)]*null\s*,\s*2\s*\)", js):
        errors.append("api.js must pretty-print JSON responses with two-space indent")
    if "createObjectURL" not in js:
        errors.append("api.js must create an object URL for binary downloads")

    if not re.search(r"\boperation\.responses\b", js):
        errors.append("api.js must render operation.responses from the spec")
    if ".examples" not in js:
        errors.append("api.js must render documented response examples")
    if "Documented responses" not in js:
        errors.append("api.js must render a documented responses section")
    if "Documented response headers" not in js:
        errors.append("api.js must render documented response headers")

    if "OpenAPI reference" not in js:
        errors.append("api.js must link rendered 'OpenAPI reference' text")
    if not re.search(
        r"setAttribute\(\s*[\"']href[\"']\s*,\s*[\"']/api/openapi\.json[\"']\s*\)",
        js,
    ):
        errors.append(
            "api.js must build 'OpenAPI reference' anchors to /api/openapi.json "
            "with setAttribute"
        )

    for pattern, message in (
        (
            r"function\s+renderResponsePending\s*\(\s*ui\b",
            "renderResponsePending must accept the captured request ui",
        ),
        (
            r"function\s+renderResponseFailure\s*\(\s*ui\b",
            "renderResponseFailure must accept the captured request ui",
        ),
        (
            r"(?:async\s+)?function\s+renderResponse\s*\(\s*ui\b",
            "renderResponse must accept the captured request ui",
        ),
        (
            r"function\s+showValidation\s*\(\s*ui\b",
            "showValidation must accept the captured request ui",
        ),
        (
            r"function\s+hideValidation\s*\(\s*ui\b",
            "hideValidation must accept the captured request ui",
        ),
    ):
        if not re.search(pattern, js):
            errors.append(f"api.js: {message}")
    if len(re.findall(r"state\.requestUi\s*!==\s*ui\b", js)) < 3:
        errors.append(
            "api.js response/validation rendering must no-op when its captured "
            "request ui is no longer current"
        )

    if "window.confirm" not in js:
        errors.append("api.js must confirm operations with x-signet-confirm")
    if "x-signet-confirm" not in js:
        errors.append("api.js must read x-signet-confirm from the spec")

    if "AbortController" not in js:
        errors.append("api.js must use AbortController for request timeouts")
    if not re.search(r"\b(?:1[2-9]\d{4}|[2-9]\d{5,})\b", js):
        errors.append("api.js must use an OTA timeout of at least 120000 ms")
    if "/api/ota" not in js:
        errors.append("api.js must detect POST /api/ota for the long timeout")
    if not re.search(r"restarting", js, re.IGNORECASE):
        errors.append("api.js must mention the device restarting")
    if not re.search(r"reconnect", js, re.IGNORECASE):
        errors.append("api.js must mention reconnecting after a disconnect")


def check_rejected_identity_wording(errors: list[str]) -> None:
    targets = [SPEC_PATH] + [ASSETS_DIR / name for name in UI_ASSET_NAMES]
    for path in targets:
        if not path.is_file():
            continue
        try:
            text = path.read_text(encoding="utf-8")
        except OSError:
            continue
        lower = text.lower()
        rel = path.relative_to(ROOT)
        for term in FORBIDDEN_IDENTITY_TERMS:
            if term in lower:
                errors.append(
                    f"{rel} must not contain retired identity wording {term!r}"
                )


def check_ui(errors: list[str]) -> None:
    contents: dict[str, str] = {}
    present: list[str] = []
    for name in UI_ASSET_NAMES:
        path = ASSETS_DIR / name
        if not path.is_file():
            errors.append(f"missing UI asset: {path}")
            continue
        try:
            text = path.read_text(encoding="utf-8")
        except OSError as exc:
            errors.append(f"cannot read UI asset {path}: {exc}")
            continue
        if not text.strip():
            errors.append(f"UI asset is empty: {path}")
            continue
        contents[name] = text
        present.append(name)

    if present:
        check_ui_asset_safety(present, contents, errors)
    if "api.html" in contents:
        check_ui_html(contents["api.html"], errors)
    if "api.css" in contents:
        check_ui_css(contents["api.css"], errors)
    if "api.js" in contents:
        check_ui_js(contents["api.js"], errors)


CMAKE_PATH = ROOT / "components/signet_web/CMakeLists.txt"
WEB_SOURCE_PATH = ROOT / "components/signet_web/src/signet_web.c"
PORTAL_SOURCE_PATH = ROOT / "components/signet_net/src/http_portal.c"

EMBED_ASSETS = (
    "assets/api.html",
    "assets/api.css",
    "assets/api.js",
    "assets/openapi.json",
)

DOC_ASSET_MAP = (
    ("/api", "api_html", "text/html; charset=utf-8"),
    ("/api/", "api_html", "text/html; charset=utf-8"),
    ("/api/docs.css", "api_css", "text/css; charset=utf-8"),
    ("/api/docs.js", "api_js", "application/javascript; charset=utf-8"),
    ("/api/openapi.json", "openapi_json", "application/json; charset=utf-8"),
)

DOC_ROUTES = (
    "/api",
    "/api/",
    "/api/docs.css",
    "/api/docs.js",
    "/api/openapi.json",
    "/api/*",
)

HTTPD_METHODS = {
    "HTTP_GET": "get",
    "HTTP_PUT": "put",
    "HTTP_POST": "post",
    "HTTP_DELETE": "delete",
    "HTTP_OPTIONS": "options",
    "HTTP_HEAD": "head",
    "HTTP_PATCH": "patch",
    "HTTP_TRACE": "trace",
}


def extract_brace_block(source: str, open_index: int) -> str | None:
    depth = 0
    in_str = False
    quote = ""
    escape = False
    for index in range(open_index, len(source)):
        char = source[index]
        if in_str:
            if escape:
                escape = False
            elif char == "\\":
                escape = True
            elif char == quote:
                in_str = False
            continue
        if char in ('"', "'"):
            in_str = True
            quote = char
        elif char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[open_index : index + 1]
    return None


def extract_function(source: str, name: str) -> str | None:
    match = re.search(rf"\b{re.escape(name)}\s*\([^;{{}}]*\)\s*\{{", source)
    if not match:
        return None
    return extract_brace_block(source, match.end() - 1)


def parse_route_defs(portal_source: str, errors: list[str]) -> list[tuple[str, str, str, bool]]:
    array_match = re.search(r"defs\[\]\s*=\s*\{(.*?)\n\s*\};", portal_source, re.DOTALL)
    if not array_match:
        errors.append("http_portal.c: could not find register_portal_routes defs[]")
        return []
    routes: list[tuple[str, str, str, bool]] = []
    entry_pattern = re.compile(
        r'\{\s*"([^"]+)"\s*,\s*(HTTP_[A-Z]+)\s*,\s*(\w+)\s*,\s*(true|false)\s*\}'
    )
    for entry in entry_pattern.finditer(array_match.group(1)):
        routes.append(
            (
                entry.group(1),
                entry.group(2),
                entry.group(3),
                entry.group(4) == "true",
            )
        )
    if not routes:
        errors.append("http_portal.c: no route definitions parsed from register_portal_routes")
    return routes


def check_wiring(errors: list[str]) -> None:
    try:
        cmake = CMAKE_PATH.read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"cannot read {CMAKE_PATH}: {exc}")
        cmake = ""
    csv_match = re.search(r"EMBED_FILES\b(.*?)\)", cmake, re.DOTALL)
    if not csv_match:
        errors.append("signet_web/CMakeLists.txt must define EMBED_FILES")
    else:
        embed_text = csv_match.group(1)
        for asset in EMBED_ASSETS:
            if not (
                f'"{asset}"' in embed_text or f"'{asset}'" in embed_text
            ):
                errors.append(
                    f"signet_web/CMakeLists.txt EMBED_FILES must include {asset!r}"
                )

    try:
        web_source = WEB_SOURCE_PATH.read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"cannot read {WEB_SOURCE_PATH}: {exc}")
        web_source = ""
    if web_source:
        assets = sorted({asset for _, asset, _ in DOC_ASSET_MAP})
        for asset in assets:
            for suffix in ("start", "end"):
                symbol = f"_binary_{asset}_{suffix}"
                decl = (
                    rf'extern\s+const\s+uint8_t\s+\w+\s*\[\s*\]\s*'
                    rf'asm\s*\(\s*"{re.escape(symbol)}"\s*\)\s*;'
                )
                if not re.search(decl, web_source):
                    errors.append(
                        f"signet_web.c must declare embedded symbol {symbol!r}"
                    )

        asset_fn = extract_function(web_source, "signet_web_asset")
        if not asset_fn:
            errors.append("signet_web.c: could not find signet_web_asset()")
        else:
            strcmp_iter = list(
                re.finditer(
                    r'strcmp\s*\(\s*path\s*,\s*"([^"]+)"\s*\)\s*==\s*0',
                    asset_fn,
                )
            )
            path_blocks: dict[str, str] = {}
            for match in strcmp_iter:
                brace = asset_fn.find("{", match.end())
                if brace < 0:
                    continue
                block = extract_brace_block(asset_fn, brace)
                if block:
                    path_blocks[match.group(1)] = block
            for path, asset, mime in DOC_ASSET_MAP:
                block = path_blocks.get(path)
                if block is None:
                    errors.append(
                        f"signet_web_asset must map exact path {path!r}"
                    )
                    continue
                if f"*mime = \"{mime}\"" not in block:
                    errors.append(
                        f"signet_web_asset {path!r} mapping must use MIME {mime!r}"
                    )
                if f"{asset}_start" not in block or f"{asset}_end" not in block:
                    errors.append(
                        f"signet_web_asset {path!r} mapping must use {asset} symbols"
                    )
                if not re.search(
                    rf"return\s+(?:_binary_)?{re.escape(asset)}_start\s*;",
                    block,
                ):
                    errors.append(
                        f"signet_web_asset {path!r} mapping must return {asset}_start"
                    )

    try:
        portal_source = PORTAL_SOURCE_PATH.read_text(encoding="utf-8")
    except OSError as exc:
        errors.append(f"cannot read {PORTAL_SOURCE_PATH}: {exc}")
        portal_source = ""
    if portal_source:
        handler = extract_function(portal_source, "api_asset_handler")
        if not handler:
            errors.append("http_portal.c: could not find api_asset_handler()")
        else:
            if not re.search(
                r"if\s*\(\s*!guard_request\s*\(\s*req\s*\)\s*\)\s*return\s+ESP_OK\s*;",
                handler,
            ):
                errors.append("api_asset_handler must call guard_request(req)")
            if not re.search(r"signet_web_asset\s*\(\s*req->uri\b", handler):
                errors.append(
                    "api_asset_handler must call signet_web_asset(req->uri, ...)"
                )
            if re.search(r'signet_web_asset\s*\(\s*"/"', handler):
                errors.append(
                    "api_asset_handler must not fall back to the root asset"
                )
            if not re.search(
                r"if\s*\(\s*!data\s*\)\s*\{?\s*return\s+send_json_error\s*\(\s*req\s*,\s*\"404 Not Found\"",
                handler,
            ):
                errors.append(
                    "api_asset_handler must return JSON 404 Not Found when asset is absent"
                )
            if not re.search(r"httpd_resp_set_type\s*\(\s*req\s*,\s*mime\s*\)", handler):
                errors.append("api_asset_handler must set the asset MIME type")
            if not re.search(r"set_security_headers\s*\(\s*req\s*\)", handler):
                errors.append("api_asset_handler must set security headers")

        routes = parse_route_defs(portal_source, errors)
        if routes:
            matched_routes = [
                (uri, method, handler_name, normal_only)
                for uri, method, handler_name, normal_only in routes
            ]
            indices: dict[str, int] = {}
            for expected_uri in DOC_ROUTES:
                matches = [
                    index
                    for index, route in enumerate(matched_routes)
                    if route == (expected_uri, "HTTP_GET", "api_asset_handler", False)
                ]
                if len(matches) != 1:
                    errors.append(
                        f"register_portal_routes must define exactly one "
                        f"GET {expected_uri} -> api_asset_handler (normal_only=false)"
                    )
                else:
                    indices[expected_uri] = matches[0]

            factory_routes = [
                (index, route)
                for index, route in enumerate(matched_routes)
                if route[0] == "/api/factory-reset"
            ]
            expected_factory = (
                "/api/factory-reset",
                "HTTP_POST",
                "factory_reset_post",
                True,
            )
            if len(factory_routes) != 1 or factory_routes[0][1] != expected_factory:
                errors.append(
                    "register_portal_routes must define exactly one "
                    "POST /api/factory-reset -> factory_reset_post (normal_only=true)"
                )
            elif "/api/*" in indices and factory_routes[0][0] >= indices["/api/*"]:
                errors.append(
                    "route '/api/factory-reset' must precede /api/*"
                )

            if len(indices) == len(DOC_ROUTES):
                wildcard_index = indices["/api/*"]
                catchall_indices = [
                    index
                    for index, route in enumerate(matched_routes)
                    if route[0] == "/*"
                ]
                if not catchall_indices:
                    errors.append("register_portal_routes must define /* catchall")
                else:
                    catchall_index = catchall_indices[0]
                    for exact_uri in DOC_ROUTES[:5]:
                        if indices[exact_uri] >= wildcard_index:
                            errors.append(
                                f"route {exact_uri!r} must precede /api/*"
                            )
                        if indices[exact_uri] >= catchall_index:
                            errors.append(
                                f"route {exact_uri!r} must precede /*"
                            )
                    if wildcard_index >= catchall_index:
                        errors.append("route /api/* must precede /*")

            extracted: set[tuple[str, str]] = set()
            for uri, method, _handler_name, _normal_only in matched_routes:
                if uri.startswith("/api") and uri not in DOC_ROUTES:
                    mapped_method = HTTPD_METHODS.get(method)
                    if mapped_method is None:
                        errors.append(
                            f"unknown HTTP method {method!r} for route {uri!r}"
                        )
                    else:
                        extracted.add((mapped_method, uri))
            if extracted != REQUIRED_OPERATIONS:
                missing = sorted(REQUIRED_OPERATIONS - extracted)
                extra = sorted(extracted - REQUIRED_OPERATIONS)
                if missing:
                    errors.append(
                        f"register_portal_routes is missing API operations: {missing}"
                    )
                if extra:
                    errors.append(
                        f"register_portal_routes has undocumented API operations: {extra}"
                    )

            route_count = len(routes)
            http_fn = extract_function(portal_source, "signet_http_portal_start")
            https_fn = extract_function(portal_source, "signet_https_portal_start")
            http_match = (
                re.search(r"cfg\.max_uri_handlers\s*=\s*(\d+)\s*;", http_fn)
                if http_fn
                else None
            )
            https_match = (
                re.search(
                    r"cfg\.httpd\.max_uri_handlers\s*=\s*(\d+)\s*;", https_fn
                )
                if https_fn
                else None
            )
            if not http_match or int(http_match.group(1)) != 24:
                errors.append(
                    "signet_http_portal_start must set cfg.max_uri_handlers = 24"
                )
            if not https_match or int(https_match.group(1)) != 24:
                errors.append(
                    "signet_https_portal_start must set "
                    "cfg.httpd.max_uri_handlers = 24"
                )
            if route_count > 24:
                errors.append(
                    f"register_portal_routes defines {route_count} routes, "
                    "exceeding max_uri_handlers = 24"
                )
            if http_match and route_count > int(http_match.group(1)):
                errors.append(
                    f"register_portal_routes defines {route_count} routes, "
                    "exceeding HTTP max_uri_handlers"
                )
            if https_match and route_count > int(https_match.group(1)):
                errors.append(
                    f"register_portal_routes defines {route_count} routes, "
                    "exceeding HTTPS max_uri_handlers"
                )


def main() -> int:
    try:
        spec = load_spec()
    except FileNotFoundError:
        print(f"ERROR: missing spec file: {SPEC_PATH}", file=sys.stderr)
        return 1
    except (OSError, ValueError) as exc:
        print(f"ERROR: cannot load {SPEC_PATH}: {exc}", file=sys.stderr)
        return 1

    errors: list[str] = []
    tag_names = check_structure(spec, errors)
    check_operations(spec, tag_names, errors)
    check_live_setup_config_docs(spec, errors)
    check_status_examples(spec, errors)
    check_config_schemas(spec, errors)
    check_refs(spec, errors)
    check_guide(spec, errors)
    check_config_response_guide_examples(spec, errors)
    check_rejected_identity_wording(errors)
    check_ui(errors)
    check_wiring(errors)

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print("OK: API docs spec")
    print("OK: API docs UI")
    print("OK: API docs routes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
