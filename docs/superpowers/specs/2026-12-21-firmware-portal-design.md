# MIRA ONE firmware, provisioning and single-page site — design

Date: 2026-12-21
Status: draft for builder review and user approval

## 1. Intent

MIRA ONE already has a printable single-display enclosure. This project adds the
software side the user asked for:

- ESP-IDF firmware whose round GC9A01 display shows a smooth, data-driven
  particle system. Particles form glyphs, pulses and motion recipes that
  represent device states (setup, Wi-Fi, VPN, online, errors).
- A Tailscale/Headscale client, a setup hotspot with a captive configuration
  webpage, and an application-facing state API so a future main application can
  drive the display without touching the renderer.
- A small single-page static site that combines **hardware build/assembly
  instructions**, graphics and a browser-based firmware flasher.

The user selected the custom particle-renderer approach (option 1): direct
`esp_lcd` drawing, no LVGL and no full-screen framebuffer. The user also said
hardware is not available yet; tests will be done later, so this project must
build and be host-tested, with hardware verification clearly listed as pending.

### Goals

- Firmware builds for the ESP32-S3 SuperMini with ESP-IDF and produces a merged
  binary that ESP Web Tools can flash.
- All state changes are visually continuous: interrupted transitions start from
  the particles' current positions and colours; nothing snaps, blanks or resets.
- Rendering and memory use are bounded and small enough to leave room for a
  future application on a 4 MB flash / no-PSRAM board.
- Adding a state or glyph later requires data (a 32×32 mask and a state-table
  entry or custom descriptor), not renderer changes.
- The device can be provisioned from a phone/laptop through a WPA2 setup
  hotspot and a self-contained web page, including Wi-Fi and Tailscale or
  Headscale settings.
- A future application can set states through a small C API.
- The site is a complete, offline-friendly static page (except browser Web
  Serial support) with hardware assembly instructions, BOM, preview images,
  wiring, setup steps and a working flasher manifest.

### Non-goals

- No main application logic, sensors, clocks, menus or user-input UI beyond
  provisioning. The base firmware runs a built-in demo state sequence until an
  application calls the API.
- No OTA updates, cloud backend, fleet management, phone app or account system.
- No battery fuel gauge, battery ADC calibration or power management beyond
  what the board already provides.
- No custom PCB, case redesign or hardware changes.
- No claim that display, Wi-Fi, Tailscale/Headscale, captive portal or serial
  flashing were verified on a physical board.

### Anti-goals (failure modes to avoid)

- A renderer that needs a 115 KB full RGB565 framebuffer per frame, LVGL, PSRAM,
  or large per-frame allocations.
- Transitions that reset particle positions, flash a blank frame, or drop
  intermediate states abruptly.
- Hard-coded state/glyph logic spread through rendering code, making new states
  expensive to add.
- A setup portal that exposes stored secrets in its status/config responses or
  logs, or remains reachable on the station network without authentication.
- A site whose flasher points at a stale or missing binary, or whose
  instructions disagree with the enclosure model.

## 2. Constraints and supplied context

- Existing project root: `/workspace/esp32_case` (not a git repository). Current
  deliverables are the SCAD model, two STLs, four preview images, tests, README
  and design docs.
- Board: AYWHP/XD048 ESP32-S3 SuperMini, 4 MB flash, 400 KB SRAM, 384 KB ROM,
  no PSRAM listed. Plan for no PSRAM and allow PSRAM only as an optional
  optimisation.
- Display: one GC9A01 240×240 RGB565 round module, 7-pin SPI. Existing README
  pin proposal: `SCL` GPIO12, `SDA` (MOSI) GPIO11, `DC` GPIO9, `CS` GPIO10,
  `RST` GPIO8, `VCC` 3V3, `GND`. Pins must be centralised in one header and
  documented as unverified.
- Power: bottom USB-C is programming/charging; optional top USB-C is 5 V only
  through D1. There is no user button dedicated to the app; the board's BOOT
  button (GPIO0) is the only usable boot-time input.
- Tailscale/Headscale base: `camm2325/microlink` v2.3.0 (ESP-IDF ≥ 5.3,
  ts2021/WireGuard/DISCO/DERP, Headscale custom control URL and public key,
  auth-key login, NVS peer cache). It strongly recommends PSRAM but supports a
  small-memory, no-PSRAM path. It costs roughly 100–130 KB flash and ~100 KB
  SRAM plus tasks/stacks.
- **IPv6-only network requirement (while retaining IPv4):** Headscale
  operation (control connection, DERP/STUN connectivity and the
  WireGuard/tailnet tunnel) must work on IPv6-only networks, with no IPv4
  dependency. IPv4 must remain supported: IPv4-only and dual-stack networks and
  servers must keep working too. The device installs whichever tunnel address
  families the control server assigns (IPv4 and/or IPv6); it fails only when no
  usable tunnel address is assigned. Upstream MicroLink v2.3.0 states that IPv6
  tunnel addresses are not supported and its public tunnel API and WireGuard
  network interface are IPv4-centric. Supporting IPv6-only setups therefore
  requires a maintained-in-project vendored patch/fork, not a configuration
  flag; the risk and effort are recorded in section 4.4.
- Environment currently has gcc 14.2 but no ESP-IDF, cmake, ninja or ESP32-S3
  toolchain. Installation is part of implementation.
- Project language is English. Existing geometry tests and STL/Site assets must
  keep passing.

## 3. Approaches considered

### Firmware display stack

1. **Custom particle renderer over `esp_lcd` (chosen, option 1).** Pure-C
   simulation and strip renderer, data-driven glyphs/states, small double
   buffered RGB565 strips pushed over SPI DMA. No LVGL. Lowest RAM/flash use,
   full control of smooth transitions, host-testable core.
2. **LVGL + full framebuffer.** Easier widgets, but 115 KB per frame plus LVGL
   heap; unsafe with MicroLink and no PSRAM, and animation transitions would
   still need custom work. Rejected.
3. **Pre-baked sprite/frame animations.** Simple playback, but adding states or
   glyphs requires re-rendering assets, transitions are harder to interrupt
   smoothly and the output is less flexible. Rejected.

### Provisioning and configuration

- **Captive SoftAP + embedded HTTP server (chosen).** On first boot without
  valid Wi-Fi config, after a 60 s connection failure or when the running
  firmware sees BOOT held for 3 s, the device starts a WPA2 AP and serves a
  self-contained config page/API. It shuts down after saving or timeout and
  reboots. No app or external service is needed.
- Station-only web server or serial-only configuration: rejected because a
  phone is the natural setup tool and serial is inconvenient in the enclosure.
- BLE provisioning: extra stack/flash/RAM and not requested. Rejected.

### VPN client

- **Vendored dual-stack MicroLink fork behind a thin `mira_vpn` adapter
  (chosen).** Use the maintained Tailscale/Headscale implementation as a base,
  immediately fork the component at v2.3.0 and patch it for IPv6-only-capable
  control, peer and tunnel operation while retaining IPv4 (section 4.4). Expose
  enable, connection state, assigned tunnel addresses and errors to the
  app/UI. Headscale is selected by a custom control URL plus optional control
  public key; empty URL means Tailscale. This is the only reasonable on-device
  route, but it carries real protocol, memory and maintenance risk.
- Unpatched upstream MicroLink v2.3.0: cannot work in an IPv6-only setup
  (IPv4-only tunnel address and public send/peer APIs). Rejected as a shipped
  implementation.
- Write a Tailscale implementation from scratch: high protocol risk and outside
  scope. Rejected.
- Run a separate gateway instead of on-device client: does not satisfy the
  on-device requirement. Rejected.

### Single-page site and flasher

- **Static HTML/CSS/JS + vendored ESP Web Tools + generated merged binary
  (chosen).** Works from any static host; no framework/build runtime; site build
  copies existing renders/images and generated firmware artifacts.
- Framework/dev server: unnecessary complexity for one page. Rejected.
- Link-only instructions to a third-party flasher: cannot guarantee versioned
  binaries or hardware-build instructions in one place. Rejected.

## 4. Architecture

### 4.1 Repository layout (new files)

```
firmware/
  CMakeLists.txt, sdkconfig.defaults, partitions.csv, version.txt
  main/                      app entry, boot-mode choice, demo sequencer
  components/
    mira_ui/                 portable particle core + esp_lcd backend + API
      include/mira_ui.h
      core/                  pure C: particle sim, states, palette, glyphs, strip renderer
      port/                  ESP-IDF display/SPI setup and render task
      glyphs/                32x32 masks (source + generated C)
      state_defs.c           built-in states/palettes/recipes
    mira_config/             NVS config store, validation, sanitised JSON
    mira_net/                Wi-Fi station, SoftAP, captive DNS, HTTP + portal UI
    mira_web/                embedded portal assets (HTML/CSS/JS)
    mira_vpn/                dual-stack, IPv6-only-capable VPN adapter, status mapping
    microlink_v6/            vendored, patched MicroLink fork (v2.3.0 + dual-stack/IPv6 patch set)
  host_tests/                portable-core/config tests (CTest/Unity-free harness)
  tools/gen_glyphs.py        glyph mask -> C header generator
site/
  index.html, styles.css, app.js, assets/ (copied renders), vendor/ (ESP Web Tools)
  firmware/                  generated merged bin + manifest.json (built artifact)
scripts/
  setup_esp_idf.sh           install/activate pinned ESP-IDF + tools
  fw_build.sh                IDF build + merge bin + copy flasher artifacts
  fw_test.sh                 host unit tests
  site_build.sh              assemble site/, run checks, copy firmware artifacts
```

Existing enclosure/STL scripts and `make test` remain unchanged; new Makefile
targets (`fw-test`, `fw-build`, `site`, `fw-all`) are additive.

### 4.2 Particle UI core (`mira_ui`)

- **Display model:** 240×240 RGB565, 16-bit, circular-safe clipping. One dark
  background with a subtle radial vignette, plus additive particles.
- **Particle struct:** bounded array (`MIRA_MAX_PARTICLES`, default 512).
  Positions, velocities and targets use signed Q16.16 fixed point; colours are
  current/target RGB565; small phase/size/flags fields. No per-frame allocation.
- **Glyphs:** 32×32 1-bit masks (source text/PBM and generated C header), sampled
  into target points. Masks are pure data; adding a glyph means adding a mask
  and regenerating the header. Target count per glyph is bounded (e.g. 140).
- **State descriptor:** id/name, glyph mask (or none), two/three-colour palette,
  background tint, motion recipe, transition time and flags. Built-in states:
  `BOOT`, `SETUP`, `WIFI_CONNECTING`, `WIFI_ERROR`, `READY` (Wi-Fi up, VPN not
  enabled), `VPN_CONNECTING`, `VPN_ERROR`, `ONLINE`, `IDLE`. Additional states
  can be registered as custom descriptors at runtime (glyph pointer must remain
  valid) or added to the compile-time table.
- **Recipes:** `SWARM` (ambient orbits, breathing), `GLYPH` (particles settle
  into mask targets with orbital drift), `PULSE` (radial wave/brightness pulse),
  `RING` (spinning/breathing ring), `BEACON` (setup/attention pulse). Each
  recipe is a small pure function updating target positions and pulse phase.
  Even the quietest state keeps ambient motion so the display never freezes.
- **Smooth transitions:** `mira_ui_set_state()` records the current instant as
  the start state; existing positions, velocities and blended colours are kept.
  New targets are assigned by stable radial ordering (sorted by angle around
  the current/target centroid, deterministic tie-break) to avoid crossing
  chaos. Progress uses smoothstep over `transition_ms` (default ~700 ms). Colour
  is interpolated from each particle's current colour to the target palette.
  Repeating or interrupting a transition simply starts a new one from the
  current state. No blank frames, no resets, and the final frame snaps exactly
  to the nominal target only after the eased transition completes.
- **Rendering:** horizontal strips of 16 lines (`240×16×2 = 7,680 bytes`), two
  internal DMA-capable buffers (15,360 bytes total) alternating through async
  `esp_lcd_panel_draw_bitmap`. For each strip: fill background, iterate
  particles whose bounds intersect the strip, blend a small 3×3 core plus dim
  trail pixel. CPU work per frame is therefore proportional to visible
  particles, not a full-screen software blend. Target 30 fps; if a frame
  overruns, skip to the next time step rather than queueing frames. Display
  setup uses `espressif/esp_lcd_gc9a01` v2.0.4 + `esp_lcd` SPI DMA, SPI2,
  configurable clock (default 40 MHz), reset/init/invert/mirror/swap in one
  header. Colour order, inversion and mirroring are runtime-safe constants to
  adjust once hardware exists.
- **API (`mira_ui.h`) and state ownership:**
  - `esp_err_t mira_ui_init(void)` / `esp_err_t mira_ui_start(void)`
  - `void mira_ui_set_state(mira_state_id_t id)` — thread-safe, non-blocking;
    latest request wins, coalesced through a small queue/task notification.
  - `esp_err_t mira_ui_set_custom_state(const mira_ui_state_desc_t *desc)` —
    copies descriptor metadata (glyph pointer must stay valid).
  - `void mira_ui_release_to_system(void)` — returns the display to system
    state control; the next system state morphs from the current particles.
  - `mira_state_id_t mira_ui_get_state(void)`
  - Optional counters/diagnostics (`mira_ui_get_stats`) for frame timing.
  - **Ownership:** three sources with fixed priority **APP > NETWORK > DEMO**.
    The first `mira_ui_set_state()`/`mira_ui_set_custom_state()` call from an
    application claims exclusive ownership; subsequent network/VPN changes are
    recorded but do not repaint the display until the app calls
    `mira_ui_release_to_system()`. The network service posts through an internal
    `mira_ui_set_system_state()` that never overrides APP ownership. The demo
    sequencer only runs when explicitly enabled in Kconfig and neither APP nor
    NETWORK has a live state; with the normal network service enabled, real
    boot/Wi-Fi/VPN transitions provide the visible state sequence.
- **Memory budget (no PSRAM):** particles ~24 KB, strip buffers ~15 KB, glyphs
  and tables ~2–4 KB flash/const, renderer task stack ~4 KB, API queue <1 KB.
  Total runtime UI RAM target ≤ 48 KB plus display driver overhead. Flash
  footprint target ≤ 40 KB excluding IDF/component code.
- **Determinism and host testing:** core files have no ESP-IDF dependencies
  beyond a small types/port header; seeded PRNG; fixed-step API
  `mira_ui_core_step(core, now_ms)` and `mira_ui_core_render_strip(core, y0,
  pixels)` so gcc tests can assert positions, colours, transitions, clipping
  and strip output without hardware.

### 4.3 Configuration and provisioning (`mira_config`, `mira_net`, `mira_web`)

- **Stored config (NVS namespace `mira_cfg`, single versioned blob):**
  `schema_version`, `wifi_ssid`, `wifi_password`, `hostname` (default
  `mira-one`), `vpn_enabled`, `vpn_auth_key`, `vpn_control_url` (empty =
  Tailscale), `vpn_control_public_key` (optional, Headscale), `vpn_hostname`.
  Length caps enforced; hostname/URL sanitised; no secrets logged.
- **Setup mode trigger:** enter provisioning when no valid Wi-Fi config exists,
  when the BOOT button (GPIO0) is held for 3 s while the firmware is already
  running, or automatically after repeated station/VPN failures (see below).
  BOOT must **not** be held during reset/power-up: on ESP32-S3 that straps the
  chip into ROM serial-download mode, so the firmware never starts. The
  enclosure does not expose the BOOT button; manual re-entry therefore means
  opening the rear cover to reach it. Boot normally shows `BOOT` then `SETUP`
  while the AP starts.
- **SoftAP:** SSID `MIRA-ONE-XXXX` from the last two MAC bytes; WPA2 with a
  documented build-time default passphrase (`miraone-setup`, overridable via
  Kconfig). AP is active only in setup mode and never in normal station mode.
  Display shows the `SETUP` beacon state. Setup instructions note that the
  passphrase is public-by-design for a hobby device, so configuration should
  happen in a trusted place and the AP shuts down after saving.
- **Captive portal and HTTP:** DNS server answers all names with the AP address;
  `esp_http_server` serves the embedded single-page portal at `192.168.4.1`
  (`GET /`), assets and JSON API:
  - `GET /api/status` — firmware version, setup mode, sanitised network state.
  - `GET /api/config` — non-secret fields plus `has_wifi_password` /
    `has_vpn_auth_key` booleans; secrets are never returned.
  - `POST /api/config` — validate and save config; secrets omitted/blank keep
    existing values where allowed.
  - `POST /api/scan` — Wi-Fi scan list (SSID/RSSI/auth mode), bounded results.
  - `POST /api/reboot` — reboot; saving config schedules a reboot after the
    response is flushed so the device switches cleanly to station mode.
  - Unknown URLs redirect to the portal in setup mode (captive behaviour).
- **Portal UI:** small self-contained HTML/CSS/JS form (no CDN), mobile-first:
  Wi-Fi SSID/password with scan picker, device hostname, VPN enable switch,
  Tailscale/Headscale selector, auth key, control URL and optional control
  public key, save/reboot feedback. Embedded into firmware as compiled-in
  binary assets (no filesystem/SPIFFS partition needed). Portal assets live in
  `mira_web/` and are compiled with `target_add_binary_data` or generated C.
- **Station + VPN service:** after boot in normal mode, connect Wi-Fi using
  stored credentials with indefinite retries and capped exponential backoff
  (1, 2, 4, 8, 15, then 30 s between attempts). Status maps to UI:
  `WIFI_CONNECTING` → `WIFI_ERROR` (while retrying) → `READY`; if VPN enabled,
  then `VPN_CONNECTING` → `VPN_ERROR` (while retrying) → `ONLINE`. Logs and
  portal status expose human-readable error strings; the display shows only
  states/glyphs.
- **Recovery without a button:** if Wi-Fi or VPN stays failed for 60 s, the
  device enters setup mode automatically (display `SETUP`, SoftAP + portal
  active) for up to 10 minutes. If config is saved, it reboots into normal
  mode; if the window expires unused, it closes the AP, reboots and resumes
  normal retries. Manual setup mode (no config or BOOT long-press) also has a
  10-minute idle timeout; a device with no valid config simply re-enters setup
  on the next boot. This guarantees re-provisioning even though the enclosed
  BOOT button is not externally accessible.
- **Secrets at rest:** for this hobby device and a generic browser-flashed
  image, Wi-Fi and VPN credentials are stored in ordinary NVS (not encrypted).
  No flash-encryption or NVS-key partition is included, because per-device
  encryption keys would break the universal merged image and require a
  provisioning step. The site/README state that physical flash access exposes
  the credentials and recommend a dedicated, revocable auth key rather than a
  reusable personal credential. Supporting flash encryption later is a separate
  per-device manufacturing path, out of scope here.
- **HTTP security:** portal server exists only in setup mode; no CORS wildcard
  needed; responses set `Cache-Control: no-store` for API; request bodies have
  a small size cap (e.g. 8 KB). Secrets stay in NVS and RAM only.

### 4.4 VPN adapter (`mira_vpn`)

**Dual-stack with IPv6-only capability.** Upstream MicroLink v2.3.0 is
**IPv4-tunnel-only**: its README says tunnel addresses are IPv4-only, the
device is assigned `100.x.y.z`, WireGuard/lwIP setup installs an IPv4 `/10`
address, peer lookup and the public send/callback APIs use `uint32_t` IPv4
addresses, and IPv6 is only activated for subnet-router/exit-node forwarding.
Control and DERP sockets resolve with `AF_UNSPEC`, and peer IPv6 addresses are
parsed internally, so the fork can build on existing pieces. The chosen
component is a pinned, vendored fork under
`firmware/components/microlink_v6/`, based on v2.3.0 plus an auditable patch
set. Required behavior:

- **Connect on IPv4 or IPv6:** control, DERP, STUN and direct WireGuard
  endpoint resolution/connection accepts both families. IPv4 continues to work
  exactly as before where available. On an IPv6-only network the same paths
  use IPv6 endpoints without requiring any IPv4 socket or IPv4 DNS result. The
  implementation must not hard-code a preference that makes IPv6-only setups
  fail when no IPv4 address exists.
- **Tunnel on available families:** after the control map, configure the
  WireGuard netif with every usable tunnel address the control server assigns:
  IPv4 when present and IPv6 when present. Upstream's IPv4 assignment and
  behavior remain intact when IPv4 is assigned. In an IPv6-only setup, require
  and install the IPv6 tailnet address (`fd7a:115c:a1e0::/48` or the
  Headscale-provided IPv6 prefix) even though no IPv4 address is offered. Fail
  with a specific error only when neither an IPv4 nor an IPv6 tunnel address is
  assigned.
- **Peers:** synchronize each peer's IPv4 address and IPv6 allowed IP/route
  into WireGuard and the lwIP netif independently. IPv6 peer routes must be
  installed for normal peers even without exit-node or subnet-router mode;
  IPv6 packet send/receive/filter hooks must use the peer IPv6 addresses.
  Existing IPv4 peer behavior stays intact.
- **API:** expose both IPv4 and IPv6 tunnel addresses (plus flags for which are
  assigned) and IPv6-aware peer/status data to `mira_vpn`. Connected means at
  least one tunnel address family is configured; do not report an IPv6-only
  session as connected-with-no-address.
- **Headscale server side:** document that the default dual-stack prefixes
  work; an IPv6-only test server may set `prefixes.v4: ""` and keep the IPv6
  prefix. IPv4-only servers remain supported.
- **Memory:** configure the fork's small-memory/no-PSRAM mode and measure
  static/heap use. Because the fork is larger than upstream and no-PSRAM memory
  is tight, both VPN-enabled and VPN-disabled firmware builds must be checked
  and reported. A build failure or size overflow is reported honestly; VPN is
  never silently disabled.

`mira_vpn` remains a thin adapter: inputs auth key, optional control URL
(Headscale), optional control public key and hostname; outputs state
transitions, assigned IPv4/IPv6 addresses and last error. Config changes always
reboot. Host tests cover config validation, state mapping and the fork's dual-
stack/IPv6 policy helpers. No real Tailscale/Headscale network test is possible
without hardware; firmware build proves linkage, not interoperable tunnel
behavior.

### 4.5 Main app and demo behaviour

- `main/app_main.c`: initialise NVS, config, UI; choose setup or normal mode
  from config validity and a runtime BOOT long-press handler (GPIO0 sampled
  only after the firmware has booted); start provisioning or station+VPN
  service; start the optional demo sequencer only if enabled and no APP/NETWORK
  state is active. APP ownership is explicit and released only through
  `mira_ui_release_to_system()`.
- Demo sequence loops through `SETUP` (only in provisioning), `WIFI_CONNECTING`,
  `READY`, `VPN_CONNECTING`, `ONLINE`, `WIFI_ERROR`, `VPN_ERROR`, `IDLE`,
  `BOOT` with pauses, showing smooth transitions and glyphs out of the box.
  Real network states take precedence over demo; APP states take precedence over
  both.
- All task communication uses small queues/notifications; UI render task pinned
  to one core at modest priority so Wi-Fi/MicroLink tasks are not starved.

### 4.6 Single-page site and firmware flasher

- `site/index.html` is one responsive page with an in-page nav:
  - hero with device renders and short description;
  - parts/BOM and 3D-print settings;
  - **hardware build/assembly instructions** derived from README: print files,
  insert installation (CNC Kitchen M3), foam pads, display/battery/board
  seating, wiring with D1, closing cover, safety notes;
  - exploded diagram and front/back/hero renders (copied from `images/`);
  - firmware feature overview (particle states/glyphs, setup hotspot, Tailscale/
  Headscale);
  - **flash firmware** section with an ESP Web Tools install button consuming
  `firmware/manifest.json` and the merged binary;
  - first-time setup steps (join AP, open portal, enter Wi-Fi/VPN, reboot) and
  how to re-enter setup (hold BOOT for 3 s while running, or wait for automatic
  recovery after connection failures; note the button is inside the closed
  case);
  - security-at-rest note (credentials in plain NVS, use a revocable auth key)
  and limitations / “not yet tested on hardware” notice.
- Visual style: dark navy/graphite matching the case and display glow, accent
  cyan/teal/violet, generous typography, CSS/SVG diagrams plus existing PNGs;
  subtle particle canvas hero optional and lightweight. No external fonts or
  images required to render the page; vendored ESP Web Tools module only.
- `site/firmware/manifest.json` generated by `scripts/fw_build.sh`:
  name/version from `firmware/version.txt`, `chipFamily: "ESP32-S3"`, one part
  pointing to the merged binary at offset 0. The merged binary is produced with
  ESP-IDF's merge step (`idf.py merge-bin` / `esptool merge_bin` driven from
  `flasher_args.json`) so offsets match the built bootloader/partition/app.
- Browser flashing requires HTTPS or localhost and Chrome/Edge desktop Web
  Serial; the page states this. No backend is required to host the site.
- `scripts/site_build.sh` copies/validates assets, checks all referenced files
  exist, validates manifest JSON, and leaves `site/` ready for static hosting.

## 5. Testing and verification

### Host tests (gcc, no hardware)

- Core particle tests: bounded positions/colours, deterministic seeded output,
  glyph target sampling, strip clipping (circular bounds), no out-of-range
  buffer writes, render strip non-empty/background correctness.
- Transition tests: interrupted transitions retain current position/colour at
  the instant of switch; smoothstep endpoints; no blank frame; repeated state
  calls coalesce; custom state descriptor copying; unknown glyph fallback.
- Ownership tests: app claims exclusive control; network updates do not paint
  while APP owns; releasing returns to the latest network state; demo only runs
  at lowest priority when enabled.
- Config tests: length/URL/hostname validation, secret-preserving update rules,
  sanitised JSON never leaks passwords/auth keys, malformed JSON rejected.
- Status mapping tests: Wi-Fi/VPN state precedence, error transitions, capped
  backoff schedule, 60 s recovery trigger and 10 min setup timeout.
- Dual-stack/IPv6 VPN tests: IPv4-only operation still installs the IPv4
  tunnel address and peers; an IPv4-only control map still connects; a
  control map with only an IPv6 device address installs that address and peer
  `/128` even without exit-node/subnet-router mode; dual-stack maps install
  both families; an empty map produces `VPN_ERROR`; endpoint selection can use
  IPv6 when no IPv4 result exists and IPv4 when no IPv6 result exists; IPv6
  peer filtering and address formatting round-trip.
- Boot-mode tests: BOOT hold is evaluated only after firmware start, never as a
  reset strap; config-present/absent boot decisions.
- Site checks: build script verifies manifest/paths; local HTTP smoke test and
  Playwright screenshots at desktop/mobile (if available) for visual check.

### Firmware build checks (this machine, no board)

- Install ESP-IDF v5.5 LTS (latest patch, pinned in setup script), tools and
  cmake/ninja; `idf.py set-target esp32s3` + `idf.py build` succeeds with both
  VPN enabled and disabled configurations if practical.
- Record `idf.py size` / `size-components` output; confirm app fits the custom
  partition table and UI/VPN memory targets are plausible. Generate merged
  binary + manifest and validate offsets/chip family/size. Record the
  `microlink_v6` patch stack and build both VPN-enabled and VPN-disabled
  configurations.
- Compile with warnings enabled for project components; ensure no secrets or
  build paths leak into site artifacts beyond what firmware inherently holds.

### Not tested here (explicitly pending hardware)

- Actual GC9A01 init, colour order/mirroring/inversion, SPI speed and frame rate
  on the board; display pin wiring; ESP32-S3 flash/partition boot.
- SoftAP RF, captive DNS on phones/laptops, portal rendering on real clients,
  runtime BOOT long-press/reachability inside the case, automatic recovery
  timing, Wi-Fi station connection, NVS persistence across power cycles,
  Tailscale/Headscale connection (auth keys, control URL/public key,
  DERP/Noise, no-PSRAM stability/thermals), current draw and battery charging.
- **IPv6-only + dual-stack Headscale interoperability:** on an IPv6-only
  network/server (headscale `prefixes.v4: ""`), observe control/DERP connections
  using IPv6, allocation of an IPv6 tailnet address, IPv6 peer routes and a
  working tunnel to an IPv6-only peer/service. Separately confirm IPv4-only and
  dual-stack setups still connect and tunnel. None of this has been tested
  against a real server.
- Browser Web Serial flashing of the merged image on real hardware.
- Plaintext NVS credential storage is a documented accepted risk; no
  flash-encryption or per-device key provisioning is tested or included.

## 6. Implementation sequence

1. Install/pin ESP-IDF toolchain and host build/test prerequisites; create
   firmware project skeleton, partition table, version file and scripts.
2. Build `mira_ui` core and glyphs/states with host tests first; add ESP-IDF
   display/SPI backend and `esp_lcd_gc9a01`; compile for esp32s3.
3. Add `mira_config` + tests, then provisioning SoftAP/captive DNS/HTTP API and
   embedded portal UI; compile.
4. Vendor and patch MicroLink as `microlink_v6` for dual-stack operation with
   IPv6-only setups supported, with host tests; then add the `mira_vpn`
   adapter/status mapping, station Wi-Fi service, demo sequencer, memory tuning
   and size report; build both enabled/disabled variants.
5. Build the single-page site with hardware-build instructions, assets, merged
   firmware binary/manifest, vendored ESP Web Tools; run site checks/screenshots.
6. Run all host tests, firmware build/merge checks, site checks, existing
   enclosure tests; update README/docs with firmware/site usage and pending
   hardware verification.

## 7. Acceptance criteria

- Firmware builds with ESP-IDF for ESP32-S3 and emits a flashable merged image;
  app fits the stated flash/RAM budget (reported), with particle rendering RAM
  near the stated target and VPN enabled by default.
- Host tests pass for particle core, smooth/interruptible transitions, glyphs,
  state API, config validation/sanitisation and status mapping.
- Setup hotspot + captive portal + config webpage are implemented with no
  secret leakage; station mode reconnects and exposes state to the UI; Tailscale
  and Headscale settings feed the `mira_vpn` adapter. The vendored
  `microlink_v6` fork passes host policy tests for IPv4-only, dual-stack and
  IPv6-only control/tunnel selection and peer routes; real-server IPv6-only and
  dual-stack operation remains explicitly pending hardware testing.
- Built-in states/glyphs demonstrate particles forming glyphs, pulsing and
  morphing smoothly; adding a glyph/state is data-driven and documented.
- Single-page site exists with hardware build/assembly instructions, BOM,
  graphics (existing renders + exploded view), setup instructions, limitations,
  working ESP Web Tools install section, valid manifest and merged binary.
- Existing MIRA ONE enclosure files/tests remain intact; docs clearly separate
  verified build/host tests from pending hardware tests.
