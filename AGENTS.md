# AGENTS.md — Signet One firmware (`firmware`)

## Purpose

ESP-IDF firmware for Signet One on the DIY ESP32-S3 SuperMini build (4 MB
flash, no-PSRAM assumptions): round GC9A01 status display/UI, setup/HTTPS web
portals, Wi-Fi configuration, MicroLink/Tailscale-compatible VPN, NVS-backed
config/certificates, YubiKey SSH-agent endpoint, battery quiet mode, and RGB
status LED.

## Repository boundaries

- Owns: `main/`, `components/signet_*`, `host_tests/`, `tools/`, `scripts/`,
  `partitions.csv`, `sdkconfig.defaults`, `version.txt`, docs, and
  CI/release workflows. Firmware tracks a git submodule pointer at
  `components/microlink_v6`, not the component sources.
- Does not own website (`webpage`), case CAD/renders (`case`), custom PCB
  (`hardware`), host companion (`signet-companion`), or the MicroLink component
  sources (`microlink_v6`, consumed as a git submodule).
- To change MicroLink, make and test the change in the standalone `microlink_v6`
  repository, then update the firmware submodule pointer in a separate
  coordinated firmware change. `microlink_v6` `main` is the upstream-layout
  fork for PRs; firmware consumes its root-flat `signet-component` branch.
  Preserve the `components/microlink_v6` path and include paths; update
  `dependencies.lock` only as an intentional change.
- Source-only: `build/`, `build-*/`, `dist/`, `sdkconfig`, `managed_components/`,
  local agent scratch, and generated binaries are ignored and must never be
  committed.

## Key layout

| Path | Role |
| --- | --- |
| `main/app_main.c` | Application startup/wiring |
| `components/signet_ui/` | Portable UI core/state/glyphs + ESP display port |
| `components/signet_net/` | Wi-Fi, SoftAP/portal, HTTPS, OTA/config logic |
| `components/signet_config/` | JSON config/NVS persistence |
| `components/signet_cert/` | Certificate/ACME storage/logic |
| `components/signet_agent/` | SSH-agent protocol, CBOR/CTAP/CTAPHID, USB HID |
| `components/signet_led/` | Onboard RGB status LED logic/port |
| `components/signet_console/`, `signet_web/`, `signet_vpn/` | Console/web/VPN glue |
| `components/microlink_v6/` | Git submodule: MicroLink VPN fork (dual-stack/IPv6-only/no-PSRAM) |
| `host_tests/` | Portable host C tests + Python source/security audits |
| `scripts/` | ESP-IDF setup, host tests, build/merge image + site manifest |
| `tools/device_web.py`, `tools/gen_glyphs.py` | Device web helper and glyph generator/checker |
| `.github/workflows/ci.yml`, `release.yml` | CI and tagged firmware releases |

## Host tests and build

Host checks (no hardware/ESP-IDF needed; gcc + ASan/UBSan + Python 3):

```bash
make fw-test          # bash scripts/fw_test.sh
```

`fw_test.sh` compiles/runs all `host_tests/test_*.c`, runs Python checks
(`test_device_web.py`, `check_nvs_security.py`, `check_ui_stack.py`,
`check_boot_ui_owner.py`), and checks generated glyph metadata.

Full target build (pinned **ESP-IDF v5.5.7**, ESP32-S3):

```bash
bash scripts/setup_esp_idf.sh    # idempotent; writes generated idf_env.sh
make fw-build                    # bash scripts/fw_build.sh
```

`fw_build.sh` builds, merges at offset 0, copies
`dist/signet_one-<version>.bin` (browser/Web Serial image), copies the app-only
`dist/signet_one-<version>-ota.bin` for companion/`/api/ota` updates, and writes
`dist/manifest.json` for the website flasher and companion OTA selection.
`version.txt` is currently `0.2.0`. Clean with `make clean` if needed. Never
commit `scripts/idf_env.sh` if it contains machine-local paths, `build/`,
`dist/`, `sdkconfig`, or `managed_components/`.

## Hardware and flashing safety (ESP32-S3 Signet One)

- Bare board uses internal USB-Serial/JTAG (`303a:1001`, Linux
  `/dev/ttyACM*`), not an external UART bridge. Select by identity
  (`/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*`), because the
  ACM number can change after reset.
- Prefer esptool USB-JTAG reset flags: `esptool --port <port> --before
  usb-reset --after hard-reset ...` (v5; v4 uses `usb_reset`/`hard_reset`).
  In containers without USB descriptors pass `--before usb-reset` explicitly.
- Hard reset into firmware: keep DTR deasserted, assert RTS ~0.2 s, release,
  wait ~0.2 s for re-enumeration (`port.dtr=False; port.rts=True; sleep(0.2);
  port.rts=False; sleep(0.2)`).
- Do not use classic UART reset sequences or require power/BOOT button timing.
  If stuck in download mode, `--after watchdog-reset` gives a full reset. BOOT
  recovery hold is documented as 8 s; do not blame button timing.
- The merged `dist/signet_one-<version>.bin` is for browser/Web Serial flashing
  at offset 0; normal esptool flashing uses the build's separate bootloader,
  partition table, and app images (see README). Never flash the merged image to
  `0x10000`.

## Engineering rules

- Keep portable logic in component `core/`/pure C sources with host tests and
  thin ESP-IDF ports in `src/port` or component `src/`; no secrets or network
  credentials in logs, repo, docs, or tests.
- Preserve NVS HMAC encryption settings enforced by
  `host_tests/check_nvs_security.py`; do not silently switch NVS schemes.
- Preserve MicroLink dual-stack/IPv6-only/parser-hardening audit checks
  (`host_tests/check_v6_source.py`) and submodule include paths. Initialize the
  submodule with `git submodule update --init --recursive` after cloning or
  pulling a pointer update; do not edit files inside `components/microlink_v6`
  from a firmware commit. The firmware repo is SHA-256 and the public
  `microlink_v6` fork is SHA-1, so never use shallow/`--depth` submodule
  fetching (it passes the zero-padded gitlink OID to the SHA-1 remote and
  fails); point the gitlink at `signet-component`, not `main`.
- Security posture is intentionally documented: NVS encryption enabled;
  flash encryption/Secure Boot/signed images remain open product decisions. Do
  not overclaim physical hardware tests or hardening.
- Keep `sdkconfig.defaults` warnings-as-errors/4 MB/no-PSRAM constraints and
  bounded memory use on the no-PSRAM target.
- Run `make fw-test` for every change; run full `make fw-build` when ESP-IDF is
  available. Report unavailable toolchain/hardware validation explicitly.
- Do not commit build artifacts, generated sdkconfig, local state, keys,
  certificates, or Wi-Fi/VPN credentials.

## Release contract

- `.github/workflows/release.yml` triggers on `v*` tags or manual dispatch;
  tag must match `version.txt` (`0.2.0` → `v0.2.0`) and existing tag must point
  to the checked-out commit. It runs host tests + MicroLink audit, installs
  ESP-IDF v5.5.7, builds with `scripts/fw_build.sh`, verifies the merged image,
  app-only OTA image, and `dist/manifest.json`, and publishes a public GitHub
  Release with:
  - `manifest.json` (browser flasher contract plus top-level `ota` naming the
    app-only image)
  - `signet_one-<version>.bin` (merged browser/Web Serial image at offset 0;
    currently `signet_one-0.2.0.bin`)
  - `signet_one-<version>-ota.bin` (app-only image for `/api/ota` and the
    companion updater; currently `signet_one-0.2.0-ota.bin`)
- Publishing uses built-in `GITHUB_TOKEN` (`contents: write`); no external
  secret/token. Website and companion download public release assets directly.
  Bump website `config/releases.json` + contract tests when the tag changes.
- CI uses `actions/checkout@v7` with `submodules: false` followed by an
  explicit non-shallow `git submodule update --init --recursive`,
  `actions/setup-python@v7`, read-only default permissions; Dependabot covers
  Actions and Python requirements.

## Git conventions

- Git object format is **SHA-256**. Do not rewrite history, downgrade format,
  push backup/old refs, or push at all unless the owner explicitly asks.
- Keep changes focused and verify `git diff --check`; do not modify sibling
  repositories from a firmware change.

## Skills

- `signet-firmware-host-change` — implement/test portable firmware changes and
  preserve security/component invariants.
- `signet-firmware-build-flash-release` — set up ESP-IDF, build/flash safely,
  and prepare/verify a tagged firmware release.
