#!/usr/bin/env python3
"""Audit active shipped/API-facing sources for retired identity wording.

The scan covers non-vendored components/signet_*, main, tools,
scripts/setup_esp_idf.sh, README.md and the active 2026-12-28 specs. Vendored
components/microlink_v6, build directories, historical plans/specs and the host
tests/audit scripts themselves are excluded.
"""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]

FORBIDDEN_TERMS = ("x-mira-request", "mira_idf_dir", "legacy")
SKIP_DIR_NAMES = {
    "build",
    "build-debug",
    "dist",
    "managed_components",
    "microlink_v6",
    ".git",
    "__pycache__",
}

# Persisted storage/deployment literals must stay unchanged while old API
# aliases and wording are removed.
PRESERVED_LITERALS = (
    (
        "components/signet_config/port/signet_config_nvs.c",
        ("mira_cfg", "0x4d495241u"),
        "config NVS namespace/magic",
    ),
    (
        "components/signet_cert/core/signet_cert_store.h",
        ("mira_cert",),
        "certificate NVS namespace",
    ),
    (
        "components/signet_cert/src/signet_cert.c",
        ("mira_cert_pair", "mira_cert_acme"),
        "certificate DRBG personalization literals",
    ),
    (
        "components/signet_net/src/net_service.c",
        ("mira_net",),
        "setup-boot NVS namespace",
    ),
    (
        "components/signet_config/src/signet_config.c",
        ("mira-one",),
        "default/fallback hostname",
    ),
)


def iter_files(root: pathlib.Path):
    if root.is_file():
        yield root
        return
    if not root.is_dir():
        return
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        rel_parts = path.relative_to(ROOT).parts
        if any(part in SKIP_DIR_NAMES or part.startswith(".") for part in rel_parts):
            continue
        yield path


def scan_paths() -> list[pathlib.Path]:
    paths: list[pathlib.Path] = []
    components = ROOT / "components"
    if components.is_dir():
        for component in sorted(components.glob("signet_*")):
            paths.extend(iter_files(component))
    for rel in ("main", "tools"):
        paths.extend(iter_files(ROOT / rel))
    for rel in ("scripts/setup_esp_idf.sh", "README.md"):
        path = ROOT / rel
        if path.is_file():
            paths.append(path)
    specs = ROOT / "docs/superpowers/specs"
    if specs.is_dir():
        paths.extend(sorted(specs.glob("2026-12-28-*.md")))
    # De-duplicate while preserving deterministic order.
    seen: set[pathlib.Path] = set()
    unique: list[pathlib.Path] = []
    for path in paths:
        if path not in seen:
            seen.add(path)
            unique.append(path)
    return unique


def main() -> int:
    errors: list[str] = []
    scanned = 0
    for path in scan_paths():
        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        scanned += 1
        rel = path.relative_to(ROOT)
        lower = text.lower()
        for term in FORBIDDEN_TERMS:
            start = 0
            reported_lines: set[int] = set()
            while True:
                index = lower.find(term, start)
                if index < 0:
                    break
                line_no = lower.count("\n", 0, index) + 1
                if line_no not in reported_lines:
                    errors.append(f"{rel}:{line_no}: forbidden identity wording {term!r}")
                    reported_lines.add(line_no)
                start = index + len(term)

    for rel, literals, purpose in PRESERVED_LITERALS:
        path = ROOT / rel
        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError) as exc:
            errors.append(f"{rel}: cannot verify preserved {purpose}: {exc}")
            continue
        for literal in literals:
            pattern = rf"(?<![A-Za-z0-9_]){re.escape(literal)}(?![A-Za-z0-9_])"
            if not re.search(pattern, text):
                errors.append(f"{rel}: preserved {purpose} literal {literal!r} is missing")

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print(f"OK: identity source audit ({scanned} active files)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
