---
name: signet-firmware-build-flash-release
description: Use when installing ESP-IDF, building the Signet One firmware image/manifest, flashing ESP32-S3 over USB-Serial/JTAG, or preparing and verifying a tagged firmware release.
---

# Build, flash, and release firmware

## Overview

Pinned toolchain: ESP-IDF **v5.5.7**, target ESP32-S3, 4 MB flash, no-PSRAM
build. `scripts/fw_build.sh` emits the merged browser-flash image, app-only OTA
image, and manifest under ignored `dist/`. Releases are tag-driven and public.

## Build workflow

```bash
git submodule update --init --recursive   # required; never use --depth (SHA-256 superproject + SHA-1 submodule)
bash scripts/setup_esp_idf.sh   # installs v5.5.7 + esp32s3 tools; idempotent
make fw-test                    # host tests/audits must pass first
make fw-build                   # build + merge-bin + dist/manifest.json
```

Verify `version.txt` matches the output:
- `dist/signet_one-<version>.bin` (merged image, flash offset 0)
- `dist/signet_one-<version>-ota.bin` (app-only image, at most `0x1F0000`
  bytes, for `/api/ota` and companion OTA)
- `dist/manifest.json` names the merged file at offset `0`, `chipFamily`
  `ESP32-S3`, `name` `Signet One`, and top-level `ota` naming the app-only
  image. Run `python3 scripts/firmware_release.py verify dist <version>
  <merged-name> <ota-name>` to check the complete contract.

Do not commit `build/`, `dist/`, `sdkconfig`, `managed_components/`, or
machine-specific `scripts/idf_env.sh`/paths.

## Flashing safety (ESP32-S3 Signet One)

- Board uses internal USB-Serial/JTAG (`303a:1001`, `/dev/ttyACM*`), not USB-UART
  bridge. Identify port by `/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*`
  because `/dev/ttyACM0/1` can renumber.
- Downloader/reset via esptool USB flags, typically:
  `esptool --port <port> --before usb-reset --after hard-reset chip-id`
  (v4: `--before usb_reset --after hard_reset chip_id`). In containers without
  USB descriptors pass `--before usb-reset` explicitly.
- Return to firmware with a reset pulse: DTR false/idle, RTS asserted ~0.2 s,
  RTS released, wait ~0.2 s for re-enumeration. If stuck in download mode use
  `--after watchdog-reset`.
- Do not use classic UART DTR/RTS timing, require button timing, or blame user
  button presses. Documented BOOT recovery hold is 8 s if ever needed.
- Use normal generated bootloader/partition/app images for esptool; the merged
  `dist/signet_one-<version>.bin` is for Web Serial/browser flashing at offset
  `0`, not for writing at `0x10000`.

## Release workflow

1. Confirm clean commit, `make fw-test` passes, version/tag match
   (`version.txt` `0.3.2` ↔ tag `v0.3.2`), and any intended changes are on the
   published branch.
2. Owner-coordinated tag (do not push unless explicitly asked):

   ```bash
   git tag -a v0.3.2 -m "Firmware v0.3.2"
   git push origin v0.3.2
   ```

3. Workflow `.github/workflows/release.yml` runs tags `v*` or manual dispatch:
   checks tag/commit, initializes the submodule with non-shallow
   `git submodule update --init --recursive`, runs host tests + MicroLink
   audit, installs ESP-IDF v5.5.7, runs `scripts/fw_build.sh`, verifies
   manifest/merged/OTA images, and publishes
   public release assets `manifest.json`, `signet_one-0.3.2.bin`, and
   `signet_one-0.3.2-ota.bin` using built-in `GITHUB_TOKEN` (no custom secret).
4. Confirm release assets exist before website deploy; website
   `config/releases.json` pins the tag/assets and must be updated together for
   a version bump.
5. Validate workflow edits with YAML parsing and `bash -n` on shell blocks.

## Guardrails

- Never commit release binaries/manifests or secrets.
- Never claim physical hardware, radio, display, security, or browser flashing
  verification without actual results.
- Repository uses SHA-256 Git objects while `microlink_v6` is a SHA-1 fork;
  never use shallow submodule fetching (`--depth`) or pin commits from the
  fork's `main` branch. CI uses `actions/checkout@v7` with `submodules: false`
  plus explicit non-shallow submodule init; never push old backup
  refs/rewrite history.
