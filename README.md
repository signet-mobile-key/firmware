# Signet One firmware

ESP-IDF firmware for the Signet One ESP32-S3 enclosure: a custom round GC9A01
particle display, NVS configuration, configurable WPA2/WPA3 setup hotspot with
captive HTTP portal, Wi-Fi station retry logic, an optional Tailscale/Headscale VPN and an
ACME HTTPS config UI for the node's MagicDNS name.

> **Partial hardware validation only.** Setup AP/captive portal, portal request
> guards, HMAC-encrypted NVS/eFuse first boot, APSTA login-probe stability and
> interactive Tailscale login-URL display were tested on an ESP32-S3 board
> (PSRAM disabled in firmware). Display visuals/orientation, RF/range/thermal
> and battery behaviour, full VPN tunnel/Headscale operation, ACME certificate
> issuance, HTTPS serving, same-user filtering, a physical no-PSRAM board and
> browser Web Serial flashing remain pending. The live setup WLAN/Tailscale
> apply and AP-only handoff path is covered by host logic tests and source
> audits only; it has not been validated on physical ESP32-S3 hardware (none is
> attached in this environment).

## Repositories

Signet One is split into component repositories: `firmware` (this repository),
`webpage` (static site and browser flasher), `case` (frozen enclosure and CAD),
`hardware` (custom PCB and hardware-specific enclosure sources),
`microlink_v6` (standalone MicroLink VPN component consumed here as a git
submodule), and `signet-companion` (standalone host SSH-agent bridge and macOS
askpass particle UI). The site repository imports `dist/` from this repo when
building; no built firmware binary is committed there. Host bridge code lives
only in `signet-companion/tools/signet_ssh_agent_bridge/` and
`signet-companion/tools/signet_askpass/`; firmware tests are self-contained and
do not require Rust/cargo or Swift.

## Requirements and toolchain

- ESP32-S3 SuperMini assumed configuration: 4 MB flash, ~400 KB SRAM, no PSRAM,
  dual OTA app slots (`partitions.csv`). Live setup's concurrent station +
  Tailscale onboarding relies on PSRAM-backed MicroLink buffers; see
  [Provisioning and recovery](#provisioning-and-recovery).
- ESP-IDF **v5.5.7** (pinned by `scripts/setup_esp_idf.sh` /
  `scripts/idf_env.sh`), CMake + Ninja.
- First-time toolchain install:

```bash
bash scripts/setup_esp_idf.sh     # installs ESP-IDF v5.5.7 + tools
```

Managed components include `espressif/esp_lcd_gc9a01` 2.0.4. The VPN code uses
the `microlink_v6` git submodule (`signet-component` branch) at
`components/microlink_v6`; no stock MicroLink registry dependency is pulled.
After cloning or pulling a submodule pointer change, initialize it with:

```bash
git submodule update --init --recursive
```

Do not add `--depth`/shallow submodule fetching for this submodule. The firmware
superproject is SHA-256 while the public `microlink_v6` fork is SHA-1 (kept
SHA-1 for upstream fetch/PR workflow); shallow cross-hash submodule fetch
passes the zero-padded gitlink OID to the SHA-1 remote and fails. CI and the
release workflow therefore disable actions/checkout's submodule fetch and run
the non-shallow command above explicitly.

## Host tests and build

Run from this repository root:

```bash
bash scripts/fw_test.sh    # host C tests with ASan/UBSan + NVS config audit
python3 host_tests/check_v6_source.py  # MicroLink source audit
bash scripts/fw_build.sh   # IDF build + merge-bin + OTA app image + dist/ manifest
make fw-test               # convenience target for the host tests
make fw-build              # convenience target for the firmware build
```

### Continuous integration and dependency updates

`.github/workflows/ci.yml` runs on pushes to `main` and `repo-structure/**`,
pull requests, and manual dispatch.
It checks out the repository and initializes the MicroLink submodule with a
non-shallow `git submodule update --init --recursive`, then runs the host test
suite, the MicroLink source audit, and a check that no generated artifacts or
ESP-IDF build outputs are tracked. It does not
install ESP-IDF or build a firmware image, so the full ESP-IDF v5.5.7 build is
still verified locally with `bash scripts/fw_build.sh`.

`.github/dependabot.yml` enables weekly Dependabot updates for GitHub Actions
and for pip manifests. The current Python tests and tools use only the standard
library, so no `requirements.txt` is tracked yet. ESP-IDF itself (pinned in
`scripts/setup_esp_idf.sh` and `dependencies.lock`) and the ESP-IDF Component
Manager entries in `idf_component.yml` / `dependencies.lock` are reviewed and
updated manually rather than by Dependabot.

### Firmware releases

`.github/workflows/release.yml` runs on pushes of tags matching `v*` and on
manual `workflow_dispatch`. It validates that the tag matches `version.txt`
(`v<version>`, currently `v0.3.2`), initializes the MicroLink submodule with a
non-shallow `git submodule update --init --recursive`, runs the
host tests and MicroLink source audit, installs ESP-IDF v5.5.7 through
`scripts/setup_esp_idf.sh`, and builds with `scripts/fw_build.sh`. It then
verifies the merged browser image, the app-only OTA image, and
`dist/manifest.json` (which names the merged image at offset `0` for `ESP32-S3`
and references the OTA image in its top-level `ota` field) and publishes a
GitHub Release with these three assets:

- `manifest.json`
- `signet_one-<version>.bin` (merged browser/Web Serial image at offset `0`;
  for `version.txt` `0.3.2`, `signet_one-0.3.2.bin`)
- `signet_one-<version>-ota.bin` (app-only image for `POST /api/ota` and the
  companion OTA updater, within the `0x1F0000` app slot; for `0.3.2`,
  `signet_one-0.3.2-ota.bin`)

The website pins `manifest.json`, the merged image, and the OTA app image in
`config/releases.json` (`v0.3.2`); the companion discovers the OTA image by its
`-ota.bin` suffix or the manifest `ota` field. Merged images are never valid
OTA uploads. For a manual dispatch, the workflow derives the release tag from
`version.txt` and targets the dispatched commit (creating the tag if needed).

Release preparation requires the project owner to create the public
`signet-mobile-key/firmware` repository and enable GitHub Actions. The workflow
declares `permissions: contents: write` and uses the automatic `GITHUB_TOKEN`
to create or update the release, so no firmware-repository secret is required.
The website downloads these public release assets directly and needs no release
token secret. Release steps after merging to `main`:

1. Confirm `version.txt` contains the release version and update the website's
   `config/releases.json` pin when the version changes.
2. Push the matching tag, for example `git tag v0.3.2 && git push origin v0.3.2`,
   or run the `Release firmware` workflow manually from the Actions UI.
3. Confirm all three release assets are attached and publicly downloadable by
   the website and companion clients.

Build outputs remain ignored in `dist/` and are never committed.

Use the current `CONFIG_SIGNET_*` Kconfig symbols. Delete any local ignored
`sdkconfig` before building (or rename custom overrides in a hand-maintained
config) so ESP-IDF regenerates defaults under the current symbols; persisted
NVS data is unaffected.

Host test coverage (`host_tests/`, compiled with `-Wall -Wextra -Werror
-fsanitize=address,undefined`):

- `test_ui_core.c` — fixed-point particles, continuous OTA progress particle
  updates, glyph sampling, strip renderer.
- `test_ui_states.c` — built-in states, smooth transitions, progress updates,
  ownership rules.
- `test_config.c` — validation, JSON, secret redaction, atomic updates,
  schema-5 setup AP fields, display settings, multi-SSID/HTTPS/access fields
  and defaults.
- `test_config_nvs.c` — preserved NVS namespace load/save, schema-1/2/3/4 to
  schema-5 migration and corrupt/magic/schema/length rejection without erase.
- `test_cert_store.c` — preserved certificate NVS namespace/key preservation.
- `test_portal_logic.c` — bounded JSON writer, canonical `X-Signet-Request: 1`
  request guard and Origin matching.
- `test_net_logic.c` — state mapping, backoff, 60 s recovery, retained setup
  timeout helper, setup readiness matrix, 3 s setup hold, 8 s setup-active
  factory-reset hold, setup SSID formatting and tailnet source-address checks.
- `test_console_ring.c` — serial console ring wrap/overwrite, incremental
  reads, dropped-byte counts, cap limits, large appends, cursor resync and
  uint32 cursor wrap.
- `test_led_logic.c` — state/quiet to colour/pattern mapping, blink/pulse/
  breathe timing and wrap safety, brightness scaling, reserved-GPIO checks.
- `test_device_web.py` — CLI base/uint32/header parsing, canonical
  `X-Signet-Request: 1` OTA request shape, cursor follow/backoff and broken-pipe
  handling.
- `test_firmware_release.py` — release manifest generation and verification,
  OTA app-slot size limit, merged-vs-OTA image separation, and artifact
  contract rejection tests.
- `test_microlink_v6_policy.c` — IPv4/IPv6 address policy, peer allowed IPs,
  family gating and same-user identity policy.
- `check_v6_source.py` — source audit that the MicroLink fork keeps the
  dual-stack/IPv6-only patches and both address families.
- `check_net_source.py` — source audit that station Wi-Fi disables modem
  power save (`WIFI_PS_NONE`), SoftAP applies schema-5 AP settings with PMF,
  setup config applies live without reboot scheduling, readiness gates AP-only
  handoff, setup HTTPD caps sockets, cert/HTTPS start after setup closes,
  OTA success animation timing precedes reboot, and
  BOOT/factory-reset/normal-only portal wiring matches the design.
- `check_settings_source.py` — schema-v5 runtime LED brightness and
  config-driven quiet-duration wiring audit.
- `check_portal_ui.py` — portal markup/light-theme tokens, Device & display
  controls, fallback setup AP fields, write-only password handling,
  live setup apply/AP-close messaging, normal-only confirmed factory-reset
  action and setup-only 8 s BOOT instruction audit (compact settings payload,
  busy handling, canonical request header, safe DOM APIs).
- `check_identity_source.py` — active shipped/API-facing source audit for
  retired identity wording while asserting preserved `mira_cfg`/`mira_cert`/
  `mira_net` storage identifiers and the config magic stay intact.
- `check_api_docs.py` — OpenAPI 3.1 schema-5/`x-signet-guide` validation
  including live setup response examples and AP-close gating, UI asset safety
  checks (self-hosted/no inline/no external), and embedded docs
  route/guard/JSON-404 assertions including normal-only factory reset.

`scripts/fw_build.sh` runs `idf.py -C . build`, then
`idf.py -C . merge-bin`, copies the merged image to
`dist/signet_one-<version>.bin`, copies the app-only image to
`dist/signet_one-<version>-ota.bin`, writes `dist/manifest.json` with
`chipFamily: ESP32-S3`, a single part at offset `0`, and top-level `ota` naming
the app-only image, then verifies the generated release artifacts. The site and
companion repositories consume these generated files at build/deploy time;
`dist/` is ignored and never committed. `version.txt` is currently `0.3.2`.

Build outputs: `build/signet_one.bin` (app), `build/signet_one_merged.bin`
(bootloader + partition table + app), `build/signet_one.elf`; release flasher
and OTA artifacts are copied to `dist/` (ignored). Flasher args use
`dio`, 80 MHz, 4 MB flash; bootloader at `0x0`, partition table at `0x8000`,
`ota_data_initial` at `0x10000`, app at `0x20000`.

Partition layout (`partitions.csv`): NVS `0x9000`/24 KB, PHY init
`0xf000`/4 KB, `otadata` `0x10000`/8 KB, `ota_0` at `0x20000` and `ota_1` at
`0x210000`, each `0x1f0000` bytes (2,031,616 bytes; 4 MB total).

### Measured build sizes

Earlier pre-schema-4 default build (VPN + demo + control TLS enabled; the merged/section sizes below are from that baseline and were not remeasured in Task 6):

| Metric | Bytes |
|---|---:|
| Merged image (`signet_one-0.1.0.bin`) | 1,554,336 |
| App binary (`signet_one.bin`) | 1,423,264 |
| Flash code | 970,874 |
| Flash data | 323,644 |
| DIRAM used (61.77 % of 341,760) | 211,111 (130,649 free) |
| IRAM used (100 % of 16,384) | 16,384 |
| `libmicrolink_v6.a` archive total (`text + data`) | 161,851 |

Final Task 6 schema-4 production app binary (`build/signet_one.bin`): **1,627,344 bytes** (`0x18d4d0`), 20% free in the `0x1f0000` app slot; SHA-256 prefix `572618c4ed2b`.

VPN-disabled variant (`CONFIG_SIGNET_VPN_ENABLED=n`, rebuilt after the NVS
encryption changes): app binary 998,112 bytes; Flash code 703,162;
Flash data 170,592; DIRAM 165,331 (48.38 %, 176,429 free). Re-run the command
if you need exact bytes for a release. Runtime heap/stack consumption of
MicroLink, ACME and HTTPS tasks without PSRAM has **not** been measured on
hardware.

## Source map

| Component / path | Purpose |
|---|---|
| `components/signet_ui/` | Particle renderer, glyphs, states, ownership, GC9A01 esp_lcd port and public API |
| `components/signet_config/` | Config validation, JSON, NVS storage (IDF-only `port/signet_config_nvs.c`), secret redaction |
| `components/signet_net/` | Setup SoftAP/captive DNS/HTTP portal and normal-mode HTTPS portal, tailnet source guard, station Wi-Fi retry/recovery, BOOT watch, network logic |
| `components/signet_console/` | ESP_LOG vprintf tee, fixed 8 KiB console ring buffer and portable cursor/overwrite logic |
| `components/signet_led/` | Portable state/quiet to colour/pattern mapping (`core/`) and ESP32-S3 RMT WS2812 status LED port (`src/`) |
| `components/signet_web/` | Embedded setup and normal-mode config HTML/CSS/JS assets |
| `components/signet_cert/` | ACME DNS-01 certificate manager, NVS key/certificate storage, SNTP and renewal task |
| `components/signet_vpn/` | Thin MicroLink adapter: config copy, task, state mapping, IPv4/IPv6 address, FQDN/certificate-domain and SetDNS bridge |
| `components/microlink_v6/` | Git submodule: patched MicroLink 2.3.0 fork + WireGuard lwIP sources (`microlink_v6` repo) |
| `main/` | `app_main.c` boot/setup/station/demo orchestration, optional demo sequence |
| `tools/gen_glyphs.py` | Generates/checks the 32×32 glyph masks C header only (host askpass metadata is snapshotted in `signet-companion`) |
| `tools/device_web.py` | Stdlib-only status, web serial console follow and OTA CLI for the portal |
| `host_tests/` | Portable C host tests, stubs and IPv6 source audit |
| `scripts/` | ESP-IDF bootstrap, env loader, host test runner, build+merge script |

## Display and hardware pins

Default display configuration in `components/signet_ui/port/display_pins.h`:
SPI2 at 40 MHz, SCL `GPIO12`, MOSI/SDA `GPIO11`, DC `GPIO9`, CS `GPIO10`,
RST `GPIO8`, VCC 3V3, GND. Rendering uses two 240×16 RGB565 DMA strips (15,360
bytes total) and 512 particles in Q16.16 fixed point; no full framebuffer or
PSRAM. **These pins are proposals and are unverified against a physical
board** — confirm the SuperMini silkscreen/pinout before soldering.

UI behaviour: built-in states BOOT, SETUP, WIFI_CONNECTING, WIFI_ERROR, READY,
VPN_CONNECTING, VPN_ERROR, ONLINE and IDLE. Ownership priority is APP > NETWORK
> DEMO. Transitions interrupt from the current particle positions/colours and
never blank or reset the field. OTA progress particle-count updates redistribute
the field smoothly from its current state instead of snapping, and OTA_SUCCESS
stays on screen through its animation plus a 1 s hold before reboot. The
built-in demo can be disabled with `CONFIG_SIGNET_DEMO_ENABLED=n`.

## Battery quiet mode

Quiet mode is controlled by the persisted schema-5 fields `quiet_enabled`
(default `true`) and `quiet_grace_seconds` (default `60`, range `5..86400`
seconds), editable in the portal's **Device & display** section. When quiet
mode is enabled and no YubiKey is attached, no portal activity has been
accepted, and no OTA/agent operation is running for `quiet_grace_seconds`,
Signet One enters quiet mode: the display turns off while the station
Wi-Fi/VPN/HTTPS stack stays online so HTTP/Tailscale debugging and OTA remain
reachable. USB HID polling stays active. Attaching a YubiKey, accepted portal
activity, or an OTA/agent operation wakes the display without restarting the
network stack. Setup mode is excluded and is never put to sleep. BOOT 3 s
recovery remains available while quiet (it restarts into setup mode); while
setup is active, an 8 s BOOT hold triggers factory reset instead.
Disabling `quiet_enabled` keeps the display on and disables quiet transitions;
a zero grace sentinel has the same effect.

Limitations: quiet mode is not deep sleep, and ESP32-S3 has no USB wake from
sleep, so the CPU/USB host task keeps polling and the Wi-Fi/VPN stack remains
powered. Battery current, timing, and the physical quiet/wake cycle have not
been verified on hardware.

## Onboard RGB status LED

A single addressable WS2812/WS2812B-style RGB LED is used as an unobtrusive
status output, tracked from the active UI state (same APP > NETWORK > DEMO
ownership as the display, via `signet_ui_get_state()`) and the quiet-mode flag.
The LED task is independent of the display/main loops, runs every 20 ms,
uses a fixed 3 KiB stack, and does no dynamic allocation after init. On the
ESP32-S3 it uses one RMT TX channel at 10 MHz with an 80 µs low reset latch
(no `led_strip` managed dependency). Init runs near the top of `app_main()`
so boot status is visible during NVS/config init; a missing, disabled or
reserved/invalid LED pin logs a warning and boot continues.

| State / mode | Colour & pattern |
|---|---|
| BOOT | cool white-blue slow pulse (1.6 s) |
| SETUP (AP portal) | blue breathing (2.8 s) |
| WIFI_CONNECTING | amber/yellow pulse (1.0 s) |
| WIFI_ERROR | red blink (250 ms on / 600 ms period) |
| READY (Wi-Fi up, VPN off/not needed) | green slow breathing (2.4 s) |
| VPN_CONNECTING | purple pulse (1.2 s) |
| VPN_ERROR | red blink (250 ms on / 600 ms period) |
| ONLINE | green steady |
| IDLE | dim blue-green slow breathing (3.6 s) |
| AGENT_WAIT_KEY | amber blink (300 ms on / 1.2 s period) |
| AGENT_WAIT_TOUCH | magenta fast pulse (0.5 s) |
| AGENT_SIGNED | green steady |
| AGENT_ERROR | red blink (200 ms on / 0.5 s period) |
| OTA_UPDATING | cyan fast pulse (0.45 s) |
| OTA_SUCCESS | green steady |
| OTA_ERROR | red fast blink (160 ms on / 0.4 s period) |
| Quiet mode (overrides state) | very slow, very dim blue-green breathing (5 s) |
| Custom/unknown state | dim white steady |

Configuration is under `menuconfig` → **Signet One RGB status LED**
(`components/signet_led/Kconfig`):

- `CONFIG_SIGNET_LED_ENABLED` — enable the status LED (default `y`; `n` omits
  the RMT channel and task).
- `CONFIG_SIGNET_LED_GPIO` — LED DIN GPIO (default `48`, the common
  ESP32-S3-DevKitC-1 v1.0 pin; use `38` for v1.1 and most other DevKitC-1
  revisions, or the pin from your board's silkscreen). The firmware refuses
  reserved pins and leaves the LED off with a warning: BOOT/strapping
  (GPIO0/3/45/46), display SPI (GPIO8-12), USB OTG (GPIO19/20), SPI
  flash/PSRAM (GPIO26-37), JTAG (GPIO39-42) and UART0 console (GPIO43/44).
  GPIO48 and GPIO38 are allowed; no display, USB, flash or PSRAM pin is
  reconfigured.
- `CONFIG_SIGNET_LED_MAX_BRIGHTNESS` — pre-config boot fallback brightness
  ceiling in percent (default `15`, range 0-100; `0` is off). After
  configuration load, the persisted schema-v5 `led_brightness` setting
  overrides it. All patterns are scaled by this cap so the LED stays a status
  indicator, not a flashlight.
- `CONFIG_SIGNET_LED_COLOR_ORDER` — `GRB` (default for WS2812/WS2812B), `RGB`,
  `BRG`, `BGR`, `RBG` or `GBR`.

Override with `idf.py menuconfig` or by adding values to `sdkconfig.defaults`
/ a local `sdkconfig` (the latter is ignored by git), for example:

```ini
CONFIG_SIGNET_LED_GPIO=38
CONFIG_SIGNET_LED_MAX_BRIGHTNESS=10
CONFIG_SIGNET_LED_ORDER_RGB=y
```

Hardware check with a ThinkPad webcam: put the board's LED close to the
webcam in moderate light and open the camera app (or `ffplay /dev/video0`).
Power up with no saved config to see a white-blue boot pulse followed by slow
blue setup breathing; hold BOOT for 3 s or save a Wi-Fi config and let the
setup AP close to observe amber connecting then green READY/ONLINE; after the
quiet grace period the LED should drop to the very dim slow blue-green breath
and wake when a
YubiKey is attached; trigger an OTA or agent operation for cyan/magenta. If
the LED is dark or colours look swapped, adjust GPIO, colour order, brightness
or disable it — failures are non-fatal. The GPIO/order/presence assumptions
have not yet been verified on the physical board.

## Configuration schema 5 and portal controls

Configuration schema 5 adds configurable fallback setup AP fields to the
existing configuration blob while retaining the schema-4 device/display
settings:

- `setup_ap_ssid` — optional printable-ASCII SSID up to 32 characters
  (default empty, which auto-generates `SIGNET-ONE-XXXX` from the last two AP
  MAC bytes).
- `setup_ap_security` — one of `wpa2-psk` (default), `wpa2-wpa3-psk`, or
  `wpa3-psk`; open setup AP mode is not supported.
- `setup_ap_password` — write-only printable-ASCII password of 8–63
  characters (default `signetone-setup`). Public `GET /api/config` never
  returns it, only `has_setup_ap_password`; omitting it or posting a blank
  string preserves the stored password.
- `led_brightness` — integer `0..100` percent, default `15` (`0` turns LED
  output off). Applied at boot after NVS load and replaces
  `CONFIG_SIGNET_LED_MAX_BRIGHTNESS` as the runtime brightness cap.
- `quiet_enabled` — boolean, default `true`. False keeps the display on and
  disables quiet transitions.
- `quiet_grace_seconds` — integer `5..86400` seconds, default `60`. Inactivity
  grace before display-only quiet mode starts while networking stays online.

The embedded portal exposes the setup AP controls in a **Setup access point**
section (custom SSID with automatic-name hint, security selector, write-only
password blank-keeps-existing hint) and the display controls in a **Device &
display** section: a brightness range slider with synchronized numeric value,
a quiet-mode checkbox with explanation, and a quiet grace-seconds field that is
disabled/dimmed while quiet mode is off (its submitted value is preserved).
`GET /api/config` returns public values plus `has_setup_ap_password`;
`POST /api/config` accepts partial updates; invalid types or security modes,
unsupported `schema_version`, or out-of-range values reject the update
atomically without changing live configuration. On the setup portal, saving
applies live without rebooting: changed setup AP SSID/security/password fields
take effect live (possibly briefly disconnecting setup clients), LED brightness
applies immediately, and hostname/quiet timing are boot-read settings applied
on the next reboot. Normal-portal saves still schedule the delayed reboot.
Existing schema-1/2/3/4 NVS blobs migrate to schema 5 without erasing storage
and keep Wi-Fi, VPN, HTTPS, hostname, and display fields while receiving the
setup AP defaults. All state-changing portal and API requests require the
canonical `X-Signet-Request: 1` header; no other request-guard header is
accepted.

### Factory reset

- **Setup mode:** the setup portal has no software factory-reset endpoint or
  button. Instead it instructs you to hold the physical BOOT button for 8
  seconds while setup mode is active. The same BOOT hold while setup is
  inactive remains a 3-second setup-entry gesture.
- **Normal mode:** the tailnet HTTPS portal shows a strongly confirmed
  **Factory reset device** action that posts `{"confirm":"factory-reset"}` to
  `/api/factory-reset`. The route exists only on the normal portal and is
  restricted to tailnet peers even when `web_tailnet_only=false`; it still
  requires `X-Signet-Request: 1` and JSON content type.
- Reset erases the full NVS partition (configuration, Wi-Fi/VPN credentials,
  certificates, ACME/VPN state, setup AP settings and setup flags), leaves eFuse
  untouched, and reboots into the default setup access point. The API response
  is sent before the deferred erase and reboot.

## Provisioning and recovery

- Missing/invalid stored Wi-Fi config, 60 s of continuous Wi-Fi/VPN failure, or
  BOOT held 3 s while firmware is already running enters setup mode.
- Setup starts a SoftAP using the schema-5 setup AP settings: custom
  `setup_ap_ssid` or automatic `SIGNET-ONE-XXXX` (last two MAC bytes),
  `setup_ap_security` (`wpa2-psk` default, `wpa2-wpa3-psk`, or `wpa3-psk`), and
  the write-only `setup_ap_password` (default `signetone-setup`), with a
  captive DNS + HTTP portal at `http://192.168.4.1`. The retained
  `CONFIG_SIGNET_SETUP_AP_PASSPHRASE` Kconfig symbol documents the default only;
  it is not applied at runtime.
- When a valid saved configuration already exists (for example forced or
  recovery setup), the station also starts alongside the AP using that config
  so Wi-Fi/Tailscale internet access is available while setup is active. That
  forced/recovery session keeps the setup AP open for recovery or settings
  changes until the user saves; fresh/invalid setups and browser-login setups
  auto-close the AP once connectivity is ready. The setup HTTPD uses
  `max_open_sockets = 3` to leave lwIP sockets for Tailscale, and certificate
  ACME and normal HTTPS startup stay deferred until the setup AP closes.
- Holding BOOT for 8 seconds while setup mode is active triggers the full-NVS
  factory reset described above; releasing earlier cancels the gesture.
- Saving configuration on the setup portal applies live via a deferred
  main-loop step without rebooting the device. It saves to NVS, restarts the
  station alongside the AP, and returns `{"ok":true,"reboot":false}` (or
  `{"ok":true,"reboot":false,"login":true}` for browser-login mode). The setup
  AP and portal stay open until Wi-Fi is connected and either VPN is disabled
  or Tailscale is connected; then only the AP closes in place
  (`WIFI_MODE_STA`) and the station, VPN and Wi-Fi driver stay alive.
  Certificate/ACME and HTTPS start after the AP closes. Changed setup AP
  SSID/security/password fields are applied live only when they changed, which
  may briefly disconnect setup clients so they reconnect with the new
  SSID/password; station changes may briefly interrupt WLAN on the shared
  radio. LED brightness applies live, while hostname and quiet timing are
  boot-read settings that take effect on the next reboot.
- With VPN enabled and **no auth key** in setup mode, saving starts an
  interactive browser-login probe: the station connects alongside the AP
  (`WIFI_MODE_APSTA`), the portal shows the server's login link while polling
  `/api/status` every 2 s, and the setup AP stays open. After login completes,
  the setup AP closes and Signet One switches to normal mode without rebooting.
  If a saved browser-login configuration is still waiting after a reboot, hold
  BOOT for 3 s while running to reopen setup and fetch a fresh login link.
- Normal-portal saves are unchanged: every save acknowledges before an
  approximately 800 ms delayed reboot, and browser-login mode sets the setup
  boot flag so the device reopens the local portal to show the next login link.
- Setup has no timeout restart: `CONFIG_SIGNET_SETUP_TIMEOUT_MS` is retained
  only for compatibility and no longer closes the AP or reboots. While
  credentials are retried or corrected, the setup AP remains available; BOOT
  8 s factory reset, explicit reboot, and normal-mode OTA remain the recovery
  and exit paths.
- Normal station retries indefinitely with backoff 1, 2, 4, 8, 15, 30 s. In
  normal operation a 60 s continuous Wi-Fi/VPN failure requests setup via an
  NVS boot flag and reboots. That 60 s recovery request is suppressed while the
  setup portal is active (including live station retries and the browser-login
  probe), so setup stays reachable without a recovery reboot.
- Resource note: live setup uses the staged concurrency of setup AP + setup
  HTTP (3 sockets) + captive DNS + station + Tailscale; ACME/certificate and
  HTTPS are not started until the AP closes, avoiding an
  AP + HTTP + ACME + HTTPS peak. The current image relies on PSRAM for
  MicroLink's PSRAM-backed buffers; do not treat no-PSRAM runtime as supported
  for this concurrent onboarding mode. Physical ESP32-S3 validation of the live
  handoff remains pending (no board is attached here).
- **Never hold BOOT at power-up/reset:** on ESP32-S3 it is the ROM download
  strap. The BOOT watch task configures GPIO0 only after boot and only reacts
  to a 3 s hold while running.

Portal API responses never return stored Wi-Fi/VPN secrets and firmware logs
avoid printing them. The interactive login URL is a temporary credential: it
is fetched only by `signet_vpn` from MicroLink, returned by `/api/status` while
the setup portal is active, not logged by Signet One and not stored in the
configuration blob. Configuration (including any pre-authentication key) is
stored in NVS with **NVS encryption** enabled so the universal image stays
flashable over Web Serial. On the first boot with an erased NVS partition, the
firmware generates a random per-device HMAC key and burns it into eFuse key
block 0 (irreversible and read/write protected); NVS encryption keys are derived
from it at runtime. A simple offline flash dump therefore does not expose the
Wi-Fi password, saved VPN auth key or ACME certificate private key. However,
flash encryption and Secure Boot are still disabled: an attacker who can run
unsigned firmware on the chip or access the live console/RAM can still recover
secrets. Encrypted NVS requires a fresh/erased NVS partition when migrating from
the older plaintext build (`esptool.py erase_flash` or the web flasher's erase
option). Use a dedicated, revocable auth key rather than a personal admin key,
or use browser login to avoid storing a key; per-device flash encryption and
Secure Boot remain out of scope.

## VPN: Tailscale and Headscale, IPv4/dual-stack/IPv6-only

`signet_vpn` wires the `microlink_v6` submodule component as a local dependency.
Configuration fields: `vpn_enabled`, `vpn_auth_key`, `vpn_control_url`,
`vpn_control_public_key` (64 hex chars, optional, 32 bytes copied before init),
`vpn_hostname` (falls back to device hostname).

- **Authentication modes:** set `vpn_auth_key` to a pre-authentication key for
  non-interactive registration, or leave it empty to use interactive browser
  login. An empty key is valid with `vpn_enabled: true`; MicroLink registers
  without `AuthKey`, enters `ML_STATE_NEEDS_LOGIN`, and returns an `AuthURL` via
  `microlink_get_auth_url()`. `signet_vpn` exposes this as
  `SIGNET_VPN_NEEDS_LOGIN` and `signet_vpn_get_login_url()`; the UI keeps showing
  VPN connecting while the portal displays the link.
- **Headscale web authentication:** Headscale's default interactive
  registration returns a URL to open on a device with internet access. The
  device then waits for approval via `headscale auth register AUTH_ID USER`, or
  completes OIDC if configured on Headscale. Tailscale's interactive login URL
  follows the same AuthURL path. A pre-authentication key remains the
  non-interactive alternative.
- The setup portal has an **Authentication** selector: *Pre-authentication key*
  or *Browser login (no auth key)*. Selecting browser login sends
  `"vpn_auth_key": null` in the config update, which clears any saved key;
  omitting the field or sending `""` still preserves an existing key. The
  portal displays the AuthURL as a copyable link and polls status; it is not
  intended to be opened from the setup AP itself when that AP has no internet
  route.
- Leave the control URL empty for Tailscale's default control plane, or set a
  Headscale hostname (e.g. `https://headscale.example.com` — the adapter strips
  the scheme/port and passes only the hostname to MicroLink). Optional control
  Noise public key is passed for Headscale.
- `CONFIG_ML_CTRL_TLS=y` and `CONFIG_ML_CTRL_TLS_VERIFY_CERT=y` are enabled in
  `sdkconfig.defaults`: control uses port 443 with certificate verification.
  A plain-HTTP Headscale deployment requires disabling `ML_CTRL_TLS` in
  menuconfig and rebuilding (there is no per-URL port/TLS selector yet).
- **Tunnel address families:** after the control map, the fork installs IPv4
  and/or IPv6 WireGuard addresses as assigned and peer IPv4/IPv6 allowed IPs
  for normal peers. `signet_vpn` connects only when at least one tunnel address
  family is present and exposes `signet_vpn_get_ipv4()`/`signet_vpn_get_ipv6()`;
  an IPv6-only session reports connected with an IPv6 address.
- **IPv6-only networks:** control TCP/TLS, DERP TCP/TLS and STUN iterate all
  `AF_UNSPEC` DNS results and try both IPv4/IPv6 candidates, so an A-first
  answer or missing IPv4 route does not block an IPv6-only path. STUN probes
  both families and advertises the IPv6 endpoint. Headscale IPv6-only test
  servers can keep the IPv6 prefix and set `prefixes.v4: ""`; default
  dual-stack Headscale keeps both prefixes. IPv4-only servers remain
  supported.
- **Known limitation — direct IPv6 peer paths:** peer-to-peer DISCO probes,
  CallMeMaybe endpoint offers and direct WireGuard UDP output remain
  IPv4-only in the MicroLink fork. IPv6-only tailnet traffic therefore uses
  the DERP relay (TCP/TLS over IPv6), not direct IPv6 UDP. Direct IPv4 UDP
  works as upstream. Implementing IPv6 direct DISCO/WG endpoints is a tracked
  limitation documented in `components/microlink_v6/PATCHES.md`; no claim is
  made that direct IPv6 peer paths work.

## HTTPS certificate, MagicDNS FQDN and access controls

Configuration schema 5 includes these HTTPS/access fields (introduced in
schema 2; defaults in parentheses):

- `web_https` (true) — request an ACME certificate for the node's Headscale /
  Tailscale MagicDNS name and serve the normal config UI over HTTPS.
- `web_tailnet_only` (true) — reject normal HTTPS requests whose source address
  is not in the tailnet ranges `100.64.0.0/10` or `fd7a:115c:a1e0::/48`
  (including IPv4-mapped IPv6 forms). The temporary setup SoftAP portal stays
  local HTTP at `http://192.168.4.1` and is not blocked.
- `same_user_only` (false) — drop inbound tailnet packets unless the peer has a
  known numeric user ID equal to this node's control-plane user ID. Tagged
  peers and peers with unknown identity are denied while this is enabled. The
  tailnet ACL remains an additional restriction.

`components/signet_cert/` performs ACME DNS-01 using ESP-IDF's mbedTLS,
`esp_http_client` and cJSON. It defaults to Let's Encrypt
(`https://acme-v02.api.letsencrypt.org/directory`, overridable with
`CONFIG_SIGNET_CERT_ACME_DIRECTORY`), uses ECDSA P-256 ES256 account/certificate
keys, publishes `_acme-challenge.<fqdn>` TXT values through the control-plane
`POST /machine/set-dns`, stores the PEM certificate chain, private key, account
key and account URL in the preserved NVS namespace `mira_cert` (unchanged for
existing devices), and renews about 30 days
before expiry. Headscale must advertise `CertDomains` and support
`/machine/set-dns` (for example Headscale 0.30+ with certificate/DNS challenge
provider configuration and MagicDNS), or use Tailscale's `ts.net` certificate
flow. The certificate and private key are stored in the same HMAC-encrypted NVS
partition and are intended to be reused by later application code as well.

The normal config UI listens on HTTPS port 443 only while the VPN is connected
and a certificate matching the advertised MagicDNS domain is valid/ready. It
uses the obtained certificate with `esp_https_server`, stops when the VPN drops
or setup is active, and restarts when the certificate generation changes. The
node's full MagicDNS FQDN and its station Wi-Fi MAC address (`wifi_mac`, shown
as "Wi-Fi client MAC" for MAC allowlists / NAC) are shown in `/api/status`, the
setup portal and the normal HTTPS page; they are not forced onto the round
display. The setup portal also shows certificate phase/error and an HTTPS link
once available.

### MicroLink submodule fork

`components/microlink_v6/` is the `microlink_v6` git submodule
(`signet-component` branch), a root-flat packaging branch of the Signet fork of
`CamM2325/microlink` v2.3.0. Upstreamable changes live on the fork's `main`
branch in upstream layout (`components/microlink/`) for pull requests; see
`VERSION`, `PATCHES.md`, `include/ml_v6_policy.h`, `src/ml_v6_policy.c`.
The public fork repository stays SHA-1 for upstream fetch/PR compatibility;
the firmware superproject is SHA-256. Git supports this cross-hash pin for
normal clones, but shallow submodule fetches fail, as noted above. The pinned
gitlink must point at a commit on the fork's `signet-component` branch, not
`main` (which uses the upstream layout). Patch set highlights:

- Removed the IPv4 `100.64.0.1` fallback; reject sessions with no usable
  tunnel address; install IPv4 only when assigned.
- Install IPv6 tunnel/netif addresses and peer `/128` allowed IPs for normal
  peers whenever `LWIP_IPV6` is on, independent of router/exit-node mode
  (NAT66 remains gated by `CONFIG_ML_ROUTER_IPV6`).
- Enable IPv6 local peer filtering and expose IPv6 peer info plus
  `microlink_get_vpn_ip6()`.
- Iterate all IPv4/IPv6 DNS candidates for control, DERP and STUN; STUN sends
  on both available families.
- Parse control-plane user IDs (`User`/`Node.User`), node FQDN (`Node.Name`)
  and `CertDomains`; refresh self-node data during long-poll changes and reset
  state on release.
- Implement blocking `/machine/set-dns` calls for ACME DNS-01 TXT records.
- Enforce optional same-user filtering on inbound WireGuard packets using
  strict numeric user-ID equality; ACL filtering still applies.
- `CONFIG_LWIP_IPV6=y` and control TLS settings are set in `sdkconfig.defaults`.

## Web serial console and OTA

Signet One mirrors its `ESP_LOG` output through the device web portal so
debugging and firmware updates do not require USB-C. Both the normal-mode
tailnet HTTPS portal and the local setup portal at `http://192.168.4.1/`
include a **Serial console** section. It shows the live application console,
pauses and resumes polling, clears the view without losing the cursor, caps
the browser output at about 56 KiB, polls about every 750 ms only while the
page is visible and unpaused, times out stalled requests after about 5 seconds
(aborting in-flight requests on pause/hide), and reloads with a notice if the
device reboots and the cursor moves backwards. The page uses only the existing
script/style assets (no inline scripts or styles).

### `GET /api/console`

The endpoint is a read-only mirror of the UART0 `ESP_LOG` stream. It is not a
shell or command input, and UART input is not exposed.

- `GET /api/console` returns all currently retained console data (initial
  snapshot).
- `GET /api/console?after=<decimal uint32 cursor>` returns data after the
  given cursor. The syntax is strict: empty, non-decimal, overflowing or extra
  query parameters return `400 Bad Request` with a JSON error.
- Response body: `Content-Type: text/plain; charset=utf-8`, plain log text,
  bounded by the ring size. Standard portal security headers are included
  (`Cache-Control: no-store`, `X-Content-Type-Options: nosniff`, CSP, etc.).
- Response headers are always present as decimal `uint32` values:
  - `X-Signet-Console-Cursor`: cursor to pass as `after` on the next request.
  - `X-Signet-Console-Dropped`: bytes overwritten before the returned data.

Cursor and ring semantics:

- The cursor is a monotonic byte counter modulo 2^32 starting at 0 on each
  boot. The ring retains the newest 8 KiB and overwrites the oldest output.
- With no `after`, the response is the full retained snapshot, the cursor is
  the latest device cursor and dropped is 0.
- With `after` equal to the latest cursor, the body is empty and dropped is 0.
- With `after` inside the retained window, only the newer bytes are returned.
- If `after` is older than the retained window, all retained bytes are returned
  and `X-Signet-Console-Dropped` reports how many bytes between `after` and the
  retained window were lost.
- If `after` is ahead of the latest cursor (for example a page or client keeps
  a cursor from before a device reboot), the endpoint resynchronises by
  returning the full retained buffer with the current cursor and dropped 0.
- Cursors wrap modulo 2^32 after 4 GiB of log output.

Access follows the existing portal request guard: setup requests must arrive
on the setup access point at `192.168.4.1` from the `192.168.4.0/24` subnet;
normal requests require the tailnet HTTPS portal, and `web_tailnet_only`
rejects non-tailnet source addresses. Every console poll records portal
activity, so quiet mode stays awake while a browser page or `--follow` client
is polling; closing the page, pausing, or stopping the client lets the quiet
timer resume.

Capture starts at `signet_console_init()`, the first statement in `app_main()`,
so the application banner and subsequent application/ESP-IDF `ESP_LOG` output
are included. Bootloader, ROM and earliest IDF startup logs emitted before
`app_main()` are unavailable, and panic/reset output is not captured. The tee
formats each log write into a bounded 256-byte stack buffer, so individual
formatted writes longer than 255 bytes are truncated in the mirror. The ring
is RAM-only and clears on every boot.

### `tools/device_web.py`

A stdlib-only helper for status, console streaming and OTA over the portal:

```bash
python3 tools/device_web.py --base https://mira-one.<tailnet> status
python3 tools/device_web.py --base https://mira-one.<tailnet> --cafile ca.pem status
python3 tools/device_web.py --base https://mira-one.<tailnet> console
python3 tools/device_web.py --base https://mira-one.<tailnet> console --after 0
python3 tools/device_web.py --base https://mira-one.<tailnet> console --follow --interval 0.75
python3 tools/device_web.py --base http://192.168.4.1 console
python3 tools/device_web.py --base https://mira-one.<tailnet> --cafile ca.pem ota build/signet_one.bin
```

`--base` defaults to `http://192.168.4.1` (setup portal). HTTPS uses the
system trust store by default; `--cafile PATH` selects a private CA bundle and
TLS verification is never disabled. `console` prints raw log text to stdout,
warns on stderr about dropped bytes, and updates its cursor from
`X-Signet-Console-Cursor`. Without `--follow` it prints one snapshot;
`--follow` keeps polling, retries transient network errors with backoff and
exits cleanly on Ctrl-C. `ota` sends the exact image bytes as
`application/octet-stream` with `X-Signet-Request: 1`, then prints the JSON
result or error. `ota` uploads the
app image only (`build/signet_one.bin`), not the merged release image
(`dist/signet_one-<version>.bin` or `build/signet_one_merged.bin`); the merged
image is only for browser/Web Serial flashing and has the wrong layout for
`/api/ota`. No secrets are logged.

### OTA and `curl`

`POST /api/ota` remains normal-mode tailnet HTTPS only: it is unavailable on
the setup portal and requires the existing CSRF headers and
`Content-Type: application/octet-stream` with an exact decimal
`Content-Length`. A successful upload writes the next OTA slot and reboots
the device. Example `curl` calls:

```bash
curl --fail --cacert ca.pem https://mira-one.<tailnet>/api/console
curl --fail --cacert ca.pem 'https://mira-one.<tailnet>/api/console?after=0'
curl --fail --cacert ca.pem \
  -H 'X-Signet-Request: 1' \
  -H 'Content-Type: application/octet-stream' \
  --data-binary @build/signet_one.bin \
  https://mira-one.<tailnet>/api/ota
```

## API reference and playground (`/api`)

Both portals (the local setup portal and the normal-mode tailnet HTTPS portal)
serve a self-hosted OpenAPI 3.1 reference and same-origin request playground
from assets embedded in `components/signet_web/`:

- `GET /api` and `GET /api/` — the HTML API reference and playground UI
  (`text/html; charset=utf-8`). It loads only `/api/docs.css` and
  `/api/docs.js`; there are no CDN, external font, telemetry, inline script or
  inline style dependencies.
- `GET /api/openapi.json` — the single source of truth for the nine existing
  `/api/*` endpoints (status, console, config GET/POST, scan, reboot, OTA,
  agent request, and normal-only factory reset) with schemas, examples, access
  notes, and redacted/placeholder values. It also carries the `x-signet-guide`
  integration guide (base URLs, canonical `X-Signet-Request: 1` guards/Origin
  rules, configuration schema 5 with setup AP/display settings and secret
  handling, console cursor polling, OTA uploads, agent requests, tailnet-only
  factory reset, `tools/device_web.py`, and playground usage).
- `GET /api/docs.css` — self-hosted stylesheet (`text/css; charset=utf-8`).
- `GET /api/docs.js` — self-hosted vanilla JavaScript viewer/playground
  (`application/javascript; charset=utf-8`). Spec and guide text is rendered
  with `textContent`, requests stay same-origin and restricted to `/api`
  paths, OTA uploads use a 180-second timeout (other requests 30 seconds), and
  dropped connections show restart/disconnect handling.

All docs routes call the same `guard_request()` as the rest of the portal:
setup requests must arrive on the setup AP at `192.168.4.1` from
`192.168.4.0/24`, and normal requests require the tailnet HTTPS portal with
`web_tailnet_only` enforced. Unknown `GET /api/*` paths (the wildcard route is
GET-only) return a JSON `404` (`{"error":"not found"}`) and never fall back to
the main portal HTML. The docs
routes are registered before `/api/*` and `/*`, and handler capacity is 24 on
both portals; the setup HTTPD caps `max_open_sockets` at 3 (HTTPS also uses 3)
to leave lwIP sockets for Tailscale, and ACME/HTTPS start only after the setup
AP closes. The API docs assets add no new device control endpoints; the
underlying handlers and their behavior are unchanged. Browser interaction with
the playground was static-checked (assets, wiring, headers, served content)
rather than exercised in a live browser in this environment.

## Kconfig highlights (`components/signet_net/Kconfig`)

- `CONFIG_SIGNET_SETUP_AP_PASSPHRASE` — retained compatibility symbol
  documenting the default setup AP passphrase (`signetone-setup`); runtime use
  comes from schema-5 `setup_ap_password`.
- `CONFIG_SIGNET_SETUP_TIMEOUT_MS` — retained compatibility symbol
  (600000 ms); setup no longer times out, closes the AP, or reboots.
- `CONFIG_SIGNET_VPN_ENABLED` — compile/advertise VPN support (default y).
- `CONFIG_SIGNET_DEMO_ENABLED` — built-in UI demo sequence (default y).

## Kconfig highlights (`components/signet_led/Kconfig`)

- `CONFIG_SIGNET_LED_ENABLED` — enable onboard RGB status LED (default y).
- `CONFIG_SIGNET_LED_GPIO` — status LED GPIO (default 48; reserved pins refused).
- `CONFIG_SIGNET_LED_MAX_BRIGHTNESS` — pre-config boot fallback brightness
  percent (default 15); schema-v5 `led_brightness` overrides it at runtime.
- `CONFIG_SIGNET_LED_COLOR_ORDER` — WS2812 byte order (default GRB).

## Kconfig highlights (`components/signet_cert/Kconfig`)

- `CONFIG_SIGNET_CERT_ACME_DIRECTORY` — ACME v2 directory URL (default Let's Encrypt).

## Preserved deployment identifiers

Some stored and deployment identifiers keep the `mira` prefix so existing
devices retain configuration, certificates, ACME metadata, and DNS identity
across OTA. They are preserved storage/deployment identifiers, not API aliases:

- Config NVS namespace `mira_cfg` (key `config`, magic `0x4d495241u`), with
  schema-1/schema-2/schema-3/schema-4 migration; stored blobs are never erased
  on load or OTA.
- Cert NVS namespace `mira_cert` with keys `cert`, `key`, `domain`, `acct_url`,
  `acct_dir`, and DRBG personalization literals `mira_cert_pair` /
  `mira_cert_acme`.
- Network setup-boot NVS namespace `mira_net`.
- Default/fallback hostname `mira-one` and live domain/tailnet identifiers such
  as `mira-one.head.js-head.nan.whka.de`.

Mutating portal/API requests accept only `X-Signet-Request: 1` with the exact
value `1`; `scripts/setup_esp_idf.sh` uses `SIGNET_IDF_DIR` (default
`$HOME/.local/esp-idf-v5.5.7`). Historical documents under `docs/` retain older
project names for provenance, while active code, API docs, tools, scripts, and
README use current Signet One naming.

## Verification status and limits

Done: ESP-IDF v5.5.7 default and VPN-disabled builds, merged image generation,
host tests, source audit, site checks. Hardware-tested on ESP32-S3 (4 MB flash,
PSRAM disabled): setup WPA2 AP join/DHCP, captive DNS answer, setup portal HTML
and status/config APIs, POST CSRF/Origin/Content-Type guards, Wi-Fi scan/config
POST, secret redaction, HMAC NVS encryption at rest (no plaintext config in
flash), NVS persistence/erase-recovery, `web_https`/`web_tailnet_only` config
path, APSTA setup+station coexistence, stable interactive login probe and
Tailscale `AuthURL` surfaced through `/api/status`, including logout/re-login
pending follow-up without crashes. Config schema-2 fields and migration,
tailnet source checks, same-user policy and ACME/HTTPS compilation are covered
by host tests/builds only. Schema-4 display settings, schema-5 setup AP
settings and schema-4 to schema-5 NVS migration, setup/normal portal fallback
AP and factory-reset UX, canonical request-header enforcement, the refreshed
portal controls, and identity/API-doc audits are covered by host tests and
static checks. Physical 8-second BOOT factory reset and real WPA3/transitional
setup AP association remain pending hardware verification.

Done in the browser-login follow-up: config/Kconfig validation and JSON
`null` clearing are host-tested, the portal JS/HTML status flow is implemented,
and the default ESP-IDF build succeeds with the login adapter.

Done in the live setup WLAN/Tailscale follow-up: the setup readiness matrix,
deferred live apply, AP-only handoff, staged certificate/HTTPS startup and setup
HTTPD socket cap are covered by host logic tests and source audits; portal
messaging and OpenAPI/README documentation are audited by
`check_portal_ui.py` and `check_api_docs.py`. Firmware network validation on
physical ESP32-S3 hardware is still required.

Pending on physical hardware: display visuals/orientation/SPI pinout, captive
portal UX in browsers/phones, BOOT GPIO0 hold, live setup WLAN/Tailscale apply
and AP-only handoff, completing Headscale/Tailscale browser-login
approval/handoff flow, retry timing, IPv4-only/dual-stack/IPv6-only
Tailscale/Headscale control+DERP+STUN+tunnel, direct IPv4 UDP paths, ACME
DNS-01 issuance through Headscale/Tailscale `/machine/set-dns`, HTTPS config UI
serving/restart after renewal, MagicDNS FQDN display, tailnet-only source
blocking, same-user packet filtering (including tagged/unknown peers),
measurement and limits documented above, physical no-PSRAM board heap/thermal
behavior (PSRAM was present but disabled during tests; live concurrent
onboarding relies on PSRAM), battery runtime, and browser Web Serial flashing.
The firmware makes no claim that these have been tested.
