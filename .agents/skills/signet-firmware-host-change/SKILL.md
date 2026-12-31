---
name: signet-firmware-host-change
description: Use when changing Signet One ESP32 firmware logic, components, host tests, UI/state metadata, config/agent/net/LED behavior, or MicroLink submodule consumption in the firmware repository.
---

# Firmware change with host tests

## Overview

Firmware follows a portable-core + thin ESP-IDF port pattern. Host tests
compile pure C with ASan/UBSan and `-Werror`, plus Python security/source
audits; keep logic testable off-device.

## Workflow

1. Read `README.md` sections for the affected component and inspect its
   `core/`, `include/`, `src/`, and `host_tests/` coverage.
2. Write/update a failing host test first for portable behavior changes. Run
   `make fw-test` or the focused test/script to see the failure, then implement
   the minimal portable change and update the ESP-IDF port/wiring as needed.
3. Preserve project invariants:
   - NVS HMAC encryption settings expected by `host_tests/check_nvs_security.py`;
   - UI state/glyph metadata consistency (`tools/gen_glyphs.py --check`);
   - MicroLink dual-stack/IPv6-only and parser-hardening source checks
     (`host_tests/check_v6_source.py`);
   - no-PSRAM bounded memory/frame/ring behavior and 4 MB flash layout;
   - no secrets/auth keys/Wi-Fi credentials in logs or repo.
4. If UI state descriptors or glyph masks change, regenerate/check glyphs with
   `python3 tools/gen_glyphs.py`; companion `askpass_metadata` is a separate
   explicit cross-repo snapshot and must not be changed implicitly.
5. Validate with available tools:

   ```bash
   make fw-test
   git diff --check
   # If ESP-IDF v5.5.7 is installed:
   make fw-build
   ```

   If the full build cannot run, state that explicitly; never claim hardware or
   target-build verification from host tests alone.
6. Inspect `git status`/`git diff`: no `build/`, `dist/`, `sdkconfig`,
   `managed_components/`, local `scripts/idf_env.sh`, or secrets.

## MicroLink submodule guardrails

- `components/microlink_v6/` is a git submodule of the standalone
  `microlink_v6` repository's root-flat `signet-component` branch (its `main`
  branch keeps upstream layout for PRs). Do not edit files inside it from a
  firmware commit, delete it, or replace it with a copied tree.
- Keep include paths/public API stable. To update component code, change and
  test the standalone repository first, then commit the updated submodule
  pointer in a separate coordinated firmware change.
- Update `dependencies.lock` only intentionally when the component manifest or
  dependencies change; ensure CI/release checkouts initialize the submodule
  with non-shallow `git submodule update --init --recursive` (`submodules:
  false` in actions/checkout). The firmware repo is SHA-256 while the public
  fork is SHA-1; shallow submodule fetches fail with "couldn't find remote
  ref". Pin commits from the fork's `signet-component` branch, not `main`.
- Initialize locally with `git submodule update --init --recursive` (never
  `--depth`).

## Git conventions

- SHA-256 Git repository; never force-push or push without owner request.
- Keep commits focused; tests and docs updates belong with behavior changes.
