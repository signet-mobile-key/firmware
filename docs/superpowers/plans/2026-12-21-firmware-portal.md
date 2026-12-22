# MIRA ONE Firmware and Portal Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build the ESP-IDF particle-display firmware, captive configuration portal, Wi-Fi/VPN runtime, and the single-page build/assembly/flash site.

**Architecture:** A host-testable pure-C core handles particles, glyphs, state ownership, config validation and recovery logic. Thin ESP-IDF ports handle GC9A01 SPI DMA display output, NVS, SoftAP/captive HTTP, station Wi-Fi and a vendored dual-stack MicroLink VPN stack that also works on IPv6-only networks. The static site embeds the hardware guide and flashes a merged binary through vendored ESP Web Tools.

**Tech Stack:** ESP-IDF v5.5.7, ESP32-S3, C11, `espressif/esp_lcd_gc9a01` v2.0.4, vendored `camm2325/microlink` v2.3.0 fork with project dual-stack/IPv6-only patches, GCC host tests with ASan/UBSan, Python 3, static HTML/CSS/JS, ESP Web Tools 10.

**Spec:** `docs/superpowers/specs/2026-12-21-firmware-portal-design.md`

## Global Constraints

- Project language is English; all user-facing text, docs and comments are English.
- Target board: ESP32-S3 SuperMini, 4 MB flash, 400 KB SRAM, no PSRAM assumed.
- Display: GC9A01 240 × 240 RGB565 on SPI2 at 40 MHz; proposed pins SCL GPIO12, SDA/MOSI GPIO11, DC GPIO9, CS GPIO10, RST GPIO8. Keep them in one header and mark them unverified.
- Existing enclosure files, geometry, STLs, renders and enclosure tests must keep working.
- Hardware is not available. Build, host-test and document; never claim physical display, Wi-Fi, VPN, thermal, charging or flashing tests.
- No LVGL, no full framebuffer, no per-frame heap allocation. UI runtime RAM target ≤ 48 KB; strip buffers are two 7,680-byte DMA buffers.
- Public API ownership is **APP > NETWORK > DEMO**. Network updates never override an APP-owned display.
- BOOT (GPIO0) setup trigger is a 3 s hold **while firmware is running**, never a reset strap.
- Setup AP SSID `MIRA-ONE-XXXX` (last two MAC bytes), default WPA2 passphrase `miraone-setup` with Kconfig override; setup mode times out after 10 minutes.
- Wi-Fi/VPN backoff delays are exactly 1, 2, 4, 8, 15, 30 s, then 30 s. Continuous failure enters setup after 60 s.
- Secrets never appear in API responses, logs or the site. Omitted or blank password/auth-key fields preserve the existing value.
- Workspace is **not a git repository**. Do not run `git init`; use test/build checkpoints instead of commit steps.
- Pin ESP-IDF to `v5.5.7` and vendor MicroLink v2.3.0 under `firmware/components/microlink_v6/` with a documented patch set; its upstream code is IPv4-tunnel-only, so no stock dependency may be used.
- Headscale/VPN must remain **dual-stack** (IPv4-only and dual-stack setups keep working) and must also **work on IPv6-only networks for connect and tunnel**, with no IPv4 dependency and no required IPv4 tunnel address. Do not disable IPv4. Real IPv4-only, dual-stack and IPv6-only Headscale tests remain pending hardware.
- Merged flasher image targets offset `0` with `chipFamily: "ESP32-S3"`, matching `flasher_args.json`.

## Review Focus

1. **Interrupted or repeated state changes must never blank, snap or reset particles.** Covered by `test_transition_interrupt_preserves_positions_and_colors` and `test_repeated_state_is_coalesced` in Task 3.
2. **Stored Wi-Fi passwords and VPN auth keys must never leak or be erased accidentally.** Covered by `test_public_json_never_contains_secrets` and `test_update_preserves_omitted_and_blank_secrets` in Task 5.
3. **Malformed, oversized or invalid config input must be rejected without partial mutation.** Covered by `test_malformed_and_invalid_json_leave_config_unchanged` in Task 5.
4. **BOOT held at power-up or a short press must not enter setup; only a 3 s running hold does.** Covered by `test_boot_button_requires_three_seconds_after_start` in Task 6.
5. **Fixed-memory rendering and flash size must stay bounded on the no-PSRAM 4 MB board.** Covered by `test_frame_render_is_bounded_and_deterministic`, the `sizeof(mira_ui_core_t)` assertion in Task 2, and the size/merged-image checks in Tasks 4, 9 and 11.
6. **Headscale/VPN must keep working with IPv4 while also working on IPv6-only networks for both connect and tunnel.** Covered by `test_addr_policy_keeps_ipv4_only`, `test_addr_policy_allows_ipv6_only`, `test_addr_policy_installs_both_families`, `test_peer_ipv6_installed_without_router_mode` and the source audit `test_patched_vpn_sources_do_not_require_ipv4` in Task 8.

## File Map

- `firmware/CMakeLists.txt`, `version.txt`, `sdkconfig.defaults`, `partitions.csv`: ESP-IDF project definition.
- `firmware/components/mira_ui/`: public headers, pure core, glyph masks/generator, state descriptors, ESP display port.
- `firmware/components/mira_config/`: pure config model/JSON plus NVS port.
- `firmware/components/mira_net/`: pure state/backoff/recovery logic plus Wi-Fi, SoftAP, captive DNS and HTTP portal.
- `firmware/components/mira_web/`: embedded portal assets.
- `firmware/components/mira_vpn/`: dual-stack, IPv6-only-capable VPN adapter.
- `firmware/components/microlink_v6/`: vendored MicroLink v2.3.0 fork plus dual-stack/IPv6-only policy layer and patch notes.
- `firmware/main/`: boot orchestration and optional demo.
- `firmware/host_tests/`: C tests compiled natively.
- `firmware/tools/gen_glyphs.py`: glyph mask generator.
- `scripts/setup_esp_idf.sh`, `fw_build.sh`, `fw_test.sh`, `site_build.sh`, `check_site.py`: tooling.
- `site/`: static single-page hardware-build and flasher site.
- `docs/`, `README.md`, `Makefile`: documentation and additive targets.

---

### Task 1: Toolchain bootstrap and ESP-IDF skeleton

**Files:**
- Create: `scripts/setup_esp_idf.sh`, `scripts/fw_build.sh`, `scripts/fw_test.sh`
- Create: `firmware/CMakeLists.txt`, `firmware/version.txt`, `firmware/sdkconfig.defaults`, `firmware/partitions.csv`
- Create: `firmware/main/CMakeLists.txt`, `firmware/main/app_main.c`
- Create: `firmware/host_tests/test_util.h`
- Modify: `Makefile`

**Interfaces:**
- Consumes: none.
- Produces: `scripts/idf_env.sh` generated by setup (sources ESP-IDF `export.sh`); `bash scripts/fw_build.sh`; `bash scripts/fw_test.sh`; Make targets `fw-test`, `fw-build`.

- [ ] **Step 1: Create the toolchain installer**

`scripts/setup_esp_idf.sh` must clone ESP-IDF tag `v5.5.7` shallow into `${MIRA_IDF_DIR:-$HOME/.local/esp-idf-v5.5.7}` if absent, run `./install.sh esp32s3`, then write `scripts/idf_env.sh` containing the absolute export path. It must be idempotent, non-interactive, abort on error, and verify `idf.py --version`.

- [ ] **Step 2: Run setup and verify the toolchain**

Run: `bash scripts/setup_esp_idf.sh && bash -lc 'source scripts/idf_env.sh && idf.py --version'`  
Expected: ESP-IDF v5.5.7 reported; `cmake`, `ninja`, `esptool.py` and `xtensa-esp32s3-elf-gcc` available.

- [ ] **Step 3: Add the minimal project skeleton**

Create:
- `firmware/version.txt`: `0.1.0`
- `firmware/partitions.csv`: NVS at `0x9000` size `0x6000`, PHY at `0xf000` size `0x1000`, factory app at `0x10000` size `0x3F0000`, no OTA.
- `firmware/sdkconfig.defaults`: 4 MB flash, DIO mode, custom partition table `partitions.csv`, `CONFIG_FREERTOS_HZ=1000`, compiler warnings as errors.
- `firmware/main/app_main.c`: `void app_main(void)` logs `MIRA ONE 0.1.0` and returns.
- Top-level `CMakeLists.txt` includes `$ENV{IDF_PATH}/tools/cmake/project.cmake` and declares `project(mira_one)`.

- [ ] **Step 4: Add build/test wrappers and Make targets**

`scripts/fw_build.sh` sources `scripts/idf_env.sh`, runs `idf.py -C firmware set-target esp32s3` only when `firmware/sdkconfig` is absent, then `idf.py -C firmware build`.  
`scripts/fw_test.sh` compiles each `firmware/host_tests/test_*.c` with gcc C11, `-Wall -Wextra -Werror`, `-fsanitize=address,undefined`, the needed component include/source paths, runs it and exits non-zero on any failure.  
Add `.PHONY` targets `fw-test: bash scripts/fw_test.sh` and `fw-build: bash scripts/fw_build.sh`; leave existing targets unchanged.

- [ ] **Step 5: Verify skeleton build (checkpoint)**

Run: `bash scripts/fw_build.sh`  
Expected: build completes; `firmware/build/mira_one.elf` and `mira_one.bin` exist.  
Run: `bash scripts/fw_test.sh`  
Expected: no test files yet; script prints `No host tests yet` and exits 0.

---

### Task 2: Particle core, glyph sampling and strip renderer

**Files:**
- Create: `firmware/components/mira_ui/include/mira_ui.h`
- Create: `firmware/components/mira_ui/core/mira_ui_core.h`
- Create: `firmware/components/mira_ui/core/mira_ui_core.c`
- Create: `firmware/components/mira_ui/glyphs/masks/*.txt` (32 × 32 ASCII masks)
- Create: `firmware/components/mira_ui/glyphs/mira_glyphs.h`
- Create: `firmware/tools/gen_glyphs.py`
- Create: `firmware/host_tests/test_ui_core.c`

**Interfaces:**
- Consumes: `test_util.h` macros `TEST_ASSERT(cond)` and `RUN_TEST(fn)`.
- Produces:
  - `#define MIRA_UI_WIDTH 240`, `MIRA_UI_HEIGHT 240`, `MIRA_UI_STRIP_H 16`, `MIRA_UI_MAX_PARTICLES 512`, `MIRA_GLYPH_BYTES 128`
  - `typedef struct { int16_t x, y; } mira_point_t;`
  - `size_t mira_glyph_sample(const uint8_t glyph[MIRA_GLYPH_BYTES], mira_point_t *out, size_t max_points);`
  - `void mira_ui_core_init(mira_ui_core_t *core, uint32_t seed);`
  - `void mira_ui_core_step(mira_ui_core_t *core, uint32_t now_ms);`
  - `void mira_ui_core_render_strip(const mira_ui_core_t *core, int y0, uint16_t *pixels);`
  - `bool mira_ui_core_apply_state(mira_ui_core_t *core, const mira_ui_state_desc_t *desc, uint32_t now_ms);`

- [ ] **Step 1: Write failing core tests**

`test_ui_core.c` must contain:
```c
static void test_frame_render_is_bounded_and_deterministic(void);
static void test_strip_clips_particles_and_fills_background(void);
static void test_glyph_sampling_bounded_deterministic(void);
```
Assertions:
- Two cores with seed `0x12345678`, same state and timeline render identical 240 × 240 frames.
- Rendering every strip for every built-in state at `t = 0, 100, 400, 800, 5000` produces no ASan/UBSan error and never leaves the sentinel `0xBEEF` in any pixel.
- `sizeof(mira_ui_core_t) <= 32768` (`_Static_assert` in the core header).
- Rendering `y0 = 0` and `y0 = 224` writes exactly 240 × 16 pixels; particles outside the strip do not alter it.
- Empty glyph yields 0 points, full glyph yields 140, repeated sampling is identical, all points lie in `0…31`.

- [ ] **Step 2: Run tests and verify failure**

Run: `bash scripts/fw_test.sh`  
Expected: FAIL because `mira_ui_core.h` / `mira_glyphs.h` do not exist.

- [ ] **Step 3: Implement the core and glyph generator**

Use Q16.16 fixed point for positions, velocities and targets. Keep particle storage inline in `mira_ui_core_t`; no allocation inside step/render. Render a dark background with subtle radial vignette, then additive 3 × 3 particle cores and dim 1-pixel trails; clip every pixel against display bounds and the current strip.

`tools/gen_glyphs.py` reads all 32 × 32 `#`/`.` masks from `glyphs/masks/`, validates dimensions and unique names, and writes `glyphs/mira_glyphs.h` with `const uint8_t mira_glyph_<name>[MIRA_GLYPH_BYTES]` declarations/definitions and `mira_glyph_find(const char *name)`. Create masks: `power`, `wifi`, `wifi_off`, `gear`, `check`, `cloud`, `cloud_off`, `spark`.

- [ ] **Step 4: Run tests and verify pass**

Run: `python3 firmware/tools/gen_glyphs.py && bash scripts/fw_test.sh`  
Expected: glyph header generated; task tests PASS.

---

### Task 3: Built-in states, transitions and display ownership

**Files:**
- Create: `firmware/components/mira_ui/include/mira_ui.h` (complete public types/API)
- Create: `firmware/components/mira_ui/include/mira_ui_system.h`
- Create: `firmware/components/mira_ui/core/mira_ui_owner.h`, `mira_ui_owner.c`
- Create: `firmware/components/mira_ui/state_defs.c`
- Modify: `firmware/components/mira_ui/core/mira_ui_core.c`
- Create: `firmware/host_tests/test_ui_states.c`

**Interfaces:**
- Consumes: Task 2 core and glyphs.
- Produces:
  - `typedef enum { MIRA_STATE_BOOT=0, MIRA_STATE_SETUP, MIRA_STATE_WIFI_CONNECTING, MIRA_STATE_WIFI_ERROR, MIRA_STATE_READY, MIRA_STATE_VPN_CONNECTING, MIRA_STATE_VPN_ERROR, MIRA_STATE_ONLINE, MIRA_STATE_IDLE, MIRA_STATE_CUSTOM=0x100 } mira_state_id_t;`
  - `typedef enum { MIRA_MOTION_SWARM, MIRA_MOTION_GLYPH, MIRA_MOTION_PULSE, MIRA_MOTION_RING, MIRA_MOTION_BEACON } mira_motion_t;`
  - `typedef struct { uint32_t id; char name[24]; const uint8_t *glyph; uint16_t palette[3]; uint16_t bg; mira_motion_t motion; uint16_t transition_ms; uint8_t particle_count; } mira_ui_state_desc_t;`
  - `const mira_ui_state_desc_t *mira_ui_builtin_state(mira_state_id_t id);`
  - `uint32_t mira_ui_smoothstep_q16(uint32_t t_ms, uint32_t duration_ms);`
  - `const mira_particle_t *mira_ui_core_particles(const mira_ui_core_t *core, size_t *count);`
  - Public API: `esp_err_t mira_ui_init(void)`, `esp_err_t mira_ui_start(void)`, `void mira_ui_set_state(mira_state_id_t id)`, `esp_err_t mira_ui_set_custom_state(const mira_ui_state_desc_t *desc)`, `void mira_ui_release_to_system(void)`, `mira_state_id_t mira_ui_get_state(void)`.
  - System header: `void mira_ui_set_system_state(mira_state_id_t id)`, `void mira_ui_set_demo_state(mira_state_id_t id)`, `void mira_ui_clear_demo_state(void)`.

- [ ] **Step 1: Write failing state/owner tests**

`test_ui_states.c` asserts:
- `mira_ui_builtin_state()` returns valid descriptors for all 9 built-ins; transition default ≤ 1000 ms and non-null palettes.
- `test_transition_interrupt_preserves_positions_and_colors`: after 300 ms in `BOOT`, snapshot particles; applying `ONLINE` leaves current `x/y/vx/vy/color` untouched while targets change; `mira_ui_core_apply_state()` returns false when the same state id is applied again during transition.
- `mira_ui_smoothstep_q16(0,500)==0`, `(250,500)==32768`, `(500,500)==65536`, `(700,500)==65536`, monotonic.
- Owner: DEMO renders alone; NETWORK replaces DEMO; APP claim blocks later NETWORK changes; `release_to_system` immediately renders the latest recorded NETWORK state; repeated app set coalesces.
- Custom descriptor: copies `name`/palette/fields, preserves glyph pointer, and changing the caller’s struct does not change the active copy; NULL glyph falls back safely to SWARM.
- After interrupted transitions, every rendered strip still has no sentinel pixel (no blank frame).

- [ ] **Step 2: Run tests and verify failure**

Run: `python3 firmware/tools/gen_glyphs.py && bash scripts/fw_test.sh`  
Expected: FAIL because state/owner interfaces are not implemented.

- [ ] **Step 3: Implement state catalog and owner**

`state_defs.c` maps built-ins:
| State | Glyph | Motion | Palette (RGB565) | BG |
|---|---|---|---|---|
| BOOT | power | PULSE | 07FF, A81F, FFFF | 0841 |
| SETUP | gear | BEACON | 07FF, FFFF, FD20 | 0841 |
| WIFI_CONNECTING | wifi | GLYPH | 07FF, 041F, FFFF | 0841 |
| WIFI_ERROR | wifi_off | PULSE | F800, FD20, FFFF | 0841 |
| READY | check | RING | 07E0, 07FF, FFFF | 0421 |
| VPN_CONNECTING | cloud | RING | A81F, 07FF, FFFF | 0841 |
| VPN_ERROR | cloud_off | PULSE | F800, A81F, FFFF | 0841 |
| ONLINE | cloud | GLYPH | 07E0, 07FF, A81F | 0421 |
| IDLE | NULL (spark fallback) | SWARM | 07FF, A81F, 041F | 0000 |

Default `transition_ms` 700 (errors 500, BOOT 800, IDLE 1000), default particle count 512. Implement interrupting transitions from current state, radial stable target assignment with deterministic tie-break, smoothstep blend, and owner priority APP > NETWORK > DEMO.

- [ ] **Step 4: Run tests and verify pass**

Run: `bash scripts/fw_test.sh`  
Expected: all UI core/state/owner tests PASS.

---

### Task 4: ESP-IDF GC9A01 display port and public API glue

**Files:**
- Create: `firmware/components/mira_ui/port/display_pins.h`, `mira_ui_esp.c`, `mira_ui_api.c`
- Create: `firmware/components/mira_ui/CMakeLists.txt`, `firmware/components/mira_ui/idf_component.yml`
- Modify: `firmware/main/CMakeLists.txt`, `firmware/main/app_main.c`

**Interfaces:**
- Consumes: Tasks 2–3 core/owner API.
- Produces: linking `mira_ui` component from `main`; display constants:
  - `MIRA_PIN_LCD_SCL 12`, `MIRA_PIN_LCD_SDA 11`, `MIRA_PIN_LCD_DC 9`, `MIRA_PIN_LCD_CS 10`, `MIRA_PIN_LCD_RST 8`
  - `MIRA_LCD_SPI_HOST SPI2_HOST`, `MIRA_LCD_PCLK_HZ 40000000`, `MIRA_LCD_STRIP_LINES 16`
  - `MIRA_LCD_INVERT_COLOR 1`, `MIRA_LCD_MIRROR_X 0`, `MIRA_LCD_MIRROR_Y 0`, `MIRA_LCD_SWAP_XY 0`

- [ ] **Step 1: Pin the display component and add the port**

`idf_component.yml` depends on `espressif/esp_lcd_gc9a01: "2.0.4"`; `CMakeLists.txt` requires `esp_lcd`, `driver`, `freertos`, `esp_timer` and the managed component.

Implement `mira_ui_esp.c`: allocate panel IO/bus with DMA, create GC9A01 panel, apply reset/init/invert/mirror/swap/display-on, allocate exactly two DMA-capable strip buffers (`MIRA_UI_WIDTH * MIRA_LCD_STRIP_LINES * sizeof(uint16_t)` each), run a render task at 30 fps target, draw strips with `esp_lcd_panel_draw_bitmap`, reuse DMA buffers without per-frame allocation, and coalesce pending state changes.

Implement `mira_ui_api.c`: public wrappers around owner + core, using a mutex/critical section for latest-wins state updates; no blocking work in `mira_ui_set_state`.

- [ ] **Step 2: Initialize UI from app_main**

`app_main()` calls `mira_ui_init()`, sets `MIRA_STATE_BOOT`, starts the render task, then sleeps. Log the version and note hardware pins are unverified.

- [ ] **Step 3: Build and verify linkage (checkpoint)**

Run: `bash scripts/fw_build.sh`  
Expected: firmware builds with warnings as errors; `mira_one.elf` links GC9A01 component and `mira_ui` symbols. Record `idf.py -C firmware size` output for README.

---

### Task 5: Configuration model, validation, JSON and NVS

**Files:**
- Create: `firmware/components/mira_config/include/mira_config.h`
- Create: `firmware/components/mira_config/src/mira_config.c`, `mira_config_json.c`, `mira_config_nvs.c`, `jsmn.h`
- Create: `firmware/components/mira_config/CMakeLists.txt`
- Create: `firmware/host_tests/test_config.c`

**Interfaces:**
- Consumes: `esp_err_t`, NVS in port file.
- Produces:
  - `#define MIRA_CFG_SCHEMA_VERSION 1`, `MIRA_WIFI_SSID_MAX 32`, `MIRA_WIFI_PASS_MAX 64`, `MIRA_HOSTNAME_MAX 32`, `MIRA_VPN_KEY_MAX 128`, `MIRA_VPN_URL_MAX 128`, `MIRA_VPN_PUBKEY_MAX 64`, `MIRA_VPN_HOSTNAME_MAX 64`
  - `typedef enum { MIRA_CFG_OK=0, MIRA_CFG_ERR_INVALID, MIRA_CFG_ERR_JSON, MIRA_CFG_ERR_RANGE, MIRA_CFG_ERR_UNSUPPORTED } mira_cfg_err_t;`
  - `typedef struct { uint16_t schema_version; char wifi_ssid[33]; char wifi_password[65]; char hostname[33]; bool vpn_enabled; char vpn_auth_key[129]; char vpn_control_url[129]; char vpn_control_public_key[65]; char vpn_hostname[65]; } mira_config_t;`
  - `void mira_config_defaults(mira_config_t *out);`
  - `mira_cfg_err_t mira_config_validate(const mira_config_t *cfg, char *err, size_t err_cap);`
  - `mira_cfg_err_t mira_config_apply_json(mira_config_t *cfg, const char *json, size_t len, char *err, size_t err_cap);`
  - `size_t mira_config_public_json(const mira_config_t *cfg, char *out, size_t cap);`
  - `esp_err_t mira_config_nvs_load(mira_config_t *out);`
  - `esp_err_t mira_config_nvs_save(const mira_config_t *cfg);`

- [ ] **Step 1: Write failing config tests**

`test_config.c` asserts:
- Defaults: `schema_version == 1`, hostname `mira-one`, VPN disabled, blank SSID invalid.
- Hostname accepts `mira-one`, `mira1`; rejects empty, >32, leading/trailing `-`, spaces/underscores/control chars.
- SSID 1–32 bytes; password empty (open) or 8–63 bytes; > caps rejected.
- Control URL empty valid; `http://host:8080`, `https://host/path` valid; `ftp://`, `javascript:`, whitespace, >128 invalid. VPN enabled requires auth key (1–128) and printable public key ≤64 when provided.
- `test_malformed_and_invalid_json_leave_config_unchanged`: malformed JSON, wrong types, oversize value, unknown? (unknown fields ignored) and invalid hostname/URL return error and deep-copy equality with before.
- `test_update_preserves_omitted_and_blank_secrets`: omitting `wifi_password` or sending `""` keeps old password; same for `vpn_auth_key`; changing other fields works.
- `test_public_json_never_contains_secrets`: response contains SSID, hostname, VPN URL/public key and `has_wifi_password` / `has_vpn_auth_key` booleans; must not contain stored password/key text.
- JSON output is valid UTF-8 JSON and fits returned length; small capacity returns required size/truncates safely.

- [ ] **Step 2: Run tests and verify failure**

Run: `bash scripts/fw_test.sh`  
Expected: FAIL because config headers/sources are missing.

- [ ] **Step 3: Implement model, JSON and NVS**

Use vendored `jsmn` for parsing. Apply JSON to a temporary copy, validate, then commit to caller only on success. Serialize public JSON with proper escaping. NVS port stores one blob under namespace `mira_cfg`, key `config`, with a magic/version header, checks length and schema on load; never logs secret field values.

- [ ] **Step 4: Run tests and verify pass**

Run: `bash scripts/fw_test.sh`  
Expected: all config tests PASS. Also run `bash scripts/fw_build.sh` and keep it green.

---

### Task 6: Network logic — state mapping, backoff, recovery and BOOT timing

**Files:**
- Create: `firmware/components/mira_net/core/mira_net_logic.h`, `mira_net_logic.c`
- Create: `firmware/host_tests/test_net_logic.c`
- Modify: `firmware/components/mira_net/CMakeLists.txt` (create component skeleton)

**Interfaces:**
- Consumes: `mira_state_id_t` from `mira_ui`.
- Produces:
  - `typedef enum { MIRA_WIFI_IDLE, MIRA_WIFI_CONNECTING, MIRA_WIFI_CONNECTED, MIRA_WIFI_ERROR } mira_wifi_phase_t;`
  - `typedef enum { MIRA_VPN_DISABLED, MIRA_VPN_CONNECTING, MIRA_VPN_CONNECTED, MIRA_VPN_ERROR } mira_vpn_phase_t;`
  - `typedef struct { mira_wifi_phase_t wifi; mira_vpn_phase_t vpn; } mira_net_status_t;`
  - `mira_state_id_t mira_net_logic_map_state(const mira_net_status_t *s);`
  - `uint32_t mira_net_logic_backoff_ms(unsigned attempt);`
  - `typedef struct { uint32_t fail_since_ms; bool failing; } mira_recovery_t;`
  - `void mira_recovery_init(mira_recovery_t *r, uint32_t now_ms);`
  - `void mira_recovery_on_progress(mira_recovery_t *r);`
  - `bool mira_recovery_on_failure(mira_recovery_t *r, uint32_t now_ms);`
  - `bool mira_recovery_setup_expired(uint32_t setup_started_ms, uint32_t now_ms);`
  - `typedef struct { bool pressed; uint32_t pressed_since_ms; bool fired; } mira_boot_button_t;`
  - `void mira_boot_button_init(mira_boot_button_t *b);`
  - `bool mira_boot_button_update(mira_boot_button_t *b, uint32_t now_ms, bool pressed);`
  - `bool mira_boot_should_enter_setup(bool config_valid);`
  - `void mira_net_format_setup_ssid(const uint8_t mac[6], char out[20]);`

- [ ] **Step 1: Write failing logic tests**

`test_net_logic.c` asserts:
- Mapping: Wi-Fi connecting → `WIFI_CONNECTING`; Wi-Fi error → `WIFI_ERROR`; connected + VPN disabled → `READY`; VPN connecting → `VPN_CONNECTING`; VPN error → `VPN_ERROR`; both connected → `ONLINE`; Wi-Fi error takes precedence over VPN state.
- Backoff: attempts 0..5 return `1000,2000,4000,8000,15000,30000`; higher attempts return `30000`.
- Recovery: failure first observed at `t=1000` returns false at `t=60999`, true at `t=61000`; progress resets the timer; setup timeout false at `start+599999`, true at `start+600000`.
- `test_boot_button_requires_three_seconds_after_start`: after init, pressing at `t=5000` returns false at 7999, true once at 8000, false again at 9000; release and re-press requires another 3 s; holding from `t=0` cannot fire before 3000.
- `mira_boot_should_enter_setup(false) == true`, `(true) == false`.
- MAC `AA:BB:CC:DD:AB:12` formats `MIRA-ONE-AB12`; output is always 16 chars.

- [ ] **Step 2: Run tests and verify failure**

Run: `bash scripts/fw_test.sh`  
Expected: FAIL because network logic is missing.

- [ ] **Step 3: Implement the pure logic**

No IDF calls in this component core. Use unsigned wrap-safe time comparisons.

- [ ] **Step 4: Run tests and verify pass**

Run: `bash scripts/fw_test.sh`  
Expected: all net logic tests PASS.

---

### Task 7: Captive SoftAP, DNS, HTTP portal and embedded web assets

**Files:**
- Create: `firmware/components/mira_net/include/mira_net.h`
- Create: `firmware/components/mira_net/src/net_service.c`, `softap.c`, `captive_dns.c`, `http_portal.c`
- Create: `firmware/components/mira_web/CMakeLists.txt`
- Create: `firmware/components/mira_web/assets/index.html`, `portal.css`, `portal.js`
- Create: `firmware/components/mira_web/src/mira_web.c`, `include/mira_web.h`
- Modify: `firmware/components/mira_net/CMakeLists.txt`
- Modify: `firmware/main/app_main.c`

**Interfaces:**
- Consumes: `mira_config_*`, `mira_net_*logic`, Kconfig values.
- Produces:
  - `typedef struct { void (*on_state)(mira_state_id_t state, void *ctx); } mira_net_callbacks_t;`
  - `esp_err_t mira_net_start_setup(const mira_config_t *existing, uint32_t timeout_ms);`
  - `void mira_net_stop_setup(void);`
  - `bool mira_net_setup_active(void);`
  - `const uint8_t *mira_web_asset(const char *path, size_t *len, const char **mime);`

- [ ] **Step 1: Implement embedded asset lookup**

`mira_web` embeds `index.html`, `portal.css`, `portal.js` via CMake `target_add_binary_data` or equivalent. `mira_web_asset()` maps `/`, `/index.html`, `/portal.css`, `/portal.js` and returns bytes, length and MIME; unknown paths return NULL.

- [ ] **Step 2: Write the self-contained setup portal UI**

Mobile-first page with: existing configuration hint, Wi-Fi SSID field + scan button/list, password field (blank keeps existing), hostname, VPN switch, Tailscale/Headscale selector, auth key (blank keeps existing), control URL, optional control public key, VPN hostname, Save and Reboot buttons, status banner. Show warning that default AP passphrase is public by design if unchanged and that the AP closes after saving. No external fonts/CDNs/images. JS calls same-origin `/api/*` with `fetch`, disables buttons while busy, displays errors and never logs secrets.

- [ ] **Step 3: Implement SoftAP, DNS and HTTP server**

Setup starts WPA2 AP with SSID from `mira_net_format_setup_ssid` and Kconfig passphrase default `miraone-setup`, IP 192.168.4.1, captive DNS answering all A queries to 192.168.4.1, and `esp_http_server`:
- `GET /`, `/portal.css`, `/portal.js`, `/api/status`, `/api/config`
- `POST /api/config` (max body 8192), `/api/scan`, `/api/reboot`
- unknown URL → redirect to `http://192.168.4.1/`
- API `Cache-Control: no-store`, no wildcard CORS, secrets never returned/logged.
- `POST /api/config` loads current config, calls `mira_config_apply_json`, validates, saves, schedules reboot after response; validation errors return HTTP 400 JSON message. `GET /api/config` uses `mira_config_public_json`. Scan returns bounded list `{ssid,rssi,auth}` sorted by RSSI. Setup idle timeout 10 min → stop AP/DNS/HTTP and `esp_restart()`.

- [ ] **Step 4: Wire setup boot path and verify build**

`app_main`: load config; if invalid/missing, initialize UI, set `MIRA_STATE_SETUP`, start setup for 600000 ms. `mira_net_start_setup` also maps UI system state to SETUP.  
Run: `bash scripts/fw_build.sh`  
Expected: build succeeds. Check `grep` that no `wifi_password` or `vpn_auth_key` is passed to `ESP_LOG*`.

---

### Task 8: Vendored dual-stack MicroLink fork with IPv6-only support

**Files:**
- Create: `firmware/components/microlink_v6/` (vendored upstream `camm2325/microlink` v2.3.0, license retained), with upstream source trees under `src/` and `include/`
- Create: `firmware/components/microlink_v6/include/ml_v6_policy.h`, `src/ml_v6_policy.c`
- Create: `firmware/components/microlink_v6/PATCHES.md`, `VERSION`
- Create: `firmware/host_tests/test_microlink_v6_policy.c`, `firmware/host_tests/check_v6_source.py`
- Modify: `firmware/host_tests/CMakeLists.txt` or `scripts/fw_test.sh` to compile/run the new tests
- Modify patched upstream files: `src/ml_coord.c`, `src/ml_derp.c`, `src/ml_wg_mgr.c`, `src/ml_filter.c` (exact names confirmed during vendoring), `include/microlink.h`, `include/microlink_internal.h`

**Interfaces:**
- Consumes: host test harness and `fw_test.sh` from Task 1.
- Produces:
  - `typedef enum { ML_ADDR_OK = 0, ML_ADDR_NONE, ML_ADDR_ERR_BAD_V6 } ml_addr_err_t;`
  - `typedef struct { bool has_v4; bool has_v6; char v4[16]; char v6[64]; } ml_addr_set_t;`
  - `ml_addr_err_t ml_addr_select(const char *v4_text, const char *v6_text, ml_addr_set_t *out);`
  - `bool ml_addr_usable_v6(const uint8_t addr[16]);`
  - `bool ml_should_install_v6(bool has_device_v6, bool exit_node, bool subnet_route);`
  - `size_t ml_peer_allowed_ips(const char *v4_text, const char *v6_text, char out[4][64], size_t cap);`
  - `bool ml_socket_family_allowed(int family);` (accepts `AF_INET` and `AF_INET6`, rejects `AF_UNSPEC` as a resolved socket address)
  - Upstream patch behavior: `ml_addr_select` replaces the device-address choice; WG netif installs the IPv4 address when assigned and the IPv6 address/peer `/128` routes when assigned, with IPv6 not gated by exit-node/router mode; control/DERP/STUN address iteration allows both families; IPv6 packet send/receive/filter operates for normal peers while IPv4 behavior is retained.

- [ ] **Step 1: Write failing policy tests**

`test_microlink_v6_policy.c` defines `test_addr_policy_keeps_ipv4_only`, `test_addr_policy_allows_ipv6_only`, `test_addr_policy_installs_both_families`, `test_peer_ipv6_installed_without_router_mode` and `test_socket_family_accepts_both`, asserting:
- `ml_addr_select("100.64.0.2", NULL, &out) == ML_ADDR_OK`, `out.has_v4 == true`, `out.has_v6 == false`, and `out.v4` formats as `"100.64.0.2"`.
- `ml_addr_select(NULL, "fd7a:115c:a1e0:1::2", &out) == ML_ADDR_OK`, `out.has_v4 == false`, `out.has_v6 == true`, and `out.v6` is the canonical IPv6 text.
- `ml_addr_select("100.64.0.2", "fd7a:115c:a1e0:1::2", &out)` sets both flags and addresses.
- `ml_addr_select(NULL, NULL, &out) == ML_ADDR_NONE`.
- `ml_addr_select(NULL, "::1", &out)`, `...("fe80::1")` and `...("::ffff:100.64.0.2")` return `ML_ADDR_ERR_BAD_V6`.
- `ml_addr_usable_v6(fd7a_1::2) == true`, `fd7a_1::1 == true`, while unspecified/loopback/link-local/v4-mapped are false.
- `ml_should_install_v6(true, false, false) == true`; `(false, true, true) == false`.
- `ml_peer_allowed_ips("100.64.0.2", "fd7a:115c:a1e0:1::3", out, 4) == 2` and yields both an IPv4 entry and `"fd7a:115c:a1e0:1::3/128"`; `(NULL, v6)` yields 1; `(v4, NULL)` yields 1; `(NULL, NULL)` yields 0.
- `ml_socket_family_allowed(AF_INET) == true`; `AF_INET6 == true`; `AF_UNSPEC == false`.

`check_v6_source.py` exposes `test_patched_vpn_sources_do_not_require_ipv4()` and checks the patched files: `ml_wg_mgr.c` contains no `100.64.0.1` placeholder, no IPv4-only temporary address and no IPv4 tunnel assignment that runs when `has_v4` is false; IPv6 peer/route hooks are not guarded only by `v6fwd_active`/exit-node state; control/DERP/STUN resolution does not force `ai_family = AF_INET` or reject `AF_INET6`, and contains code paths for both families. It exits nonzero with the offending file and line when a check fails.

- [ ] **Step 2: Run tests to verify they fail**

Run: `bash scripts/fw_test.sh`  
Expected: FAIL — `ml_v6_policy.h`/functions and the vendored component do not exist.

- [ ] **Step 3: Vendor MicroLink v2.3.0 and implement the dual-stack/IPv6-only policy**

Vendor the upstream v2.3.0 source under `firmware/components/microlink_v6/`, retaining `LICENSE` and recording the source commit/tag and every patch in `PATCHES.md`. Implement `ml_v6_policy.c` with IPv4/IPv6 parsing and canonical formatting, rejection of `::`, `::1`, `fe80::/10` and IPv4-mapped IPv6 addresses as tunnel addresses, and a family check that accepts both `AF_INET` and `AF_INET6`.

Patch the upstream integration as follows:
- Control, DERP and STUN host resolution/socket creation remains dual-stack (do not force one family). IPv4 continues to work; when only AAAA/IPv6 is available, the resolver/connect loop must try IPv6 and connect. Never require an IPv4 result.
- `ml_wg_mgr.c` obtains the device tunnel address set via `ml_addr_select()`; install the IPv4 tunnel address only when `has_v4` is true and the IPv6 tunnel address only when `has_v6` is true. Remove the hard-coded `100.64.0.1` temporary fallback. If neither family is assigned, leave the VPN in ERROR.
- Configure each peer's IPv4 and IPv6 allowed IPs/routes independently. Install IPv6 peer `/128` routes regardless of `v6fwd_active`, exit-node or subnet-router state; retain the existing IPv4 peer path.
- Route/accept tunnel IPv6 through the existing IPv6 filter hooks for normal peers, and expose IPv6 (and IPv4) peer addresses in the fork's status/peer structures/API. Keep the existing ts2021/Headscale control URL/public-key and auth-key behavior.
- Enable `CONFIG_ML_ROUTER_IPV6` for the IPv6 hooks, but do not make normal IPv6 peer operation depend on router/exit-node mode. Do not disable or remove IPv4 support.

- [ ] **Step 4: Run policy tests to verify they pass**

Run: `bash scripts/fw_test.sh` (the new policy test is included with the other host tests)  
Then `python3 firmware/host_tests/check_v6_source.py`  
Expected: all policy assertions pass; source audit prints `OK` and exits 0.

- [ ] **Step 5: Checkpoint**

Record modified upstream paths and test output in `PATCHES.md`/checkpoint notes. This workspace is not a git repository; do not initialize one.

---

### Task 9: Station Wi-Fi, dual-stack VPN adapter, boot/demo orchestration

**Files:**
- Create: `firmware/components/mira_vpn/include/mira_vpn.h`, `src/mira_vpn.c`, `CMakeLists.txt`, `idf_component.yml`
- Create: `firmware/components/mira_net/src/wifi_sta.c`
- Create: `firmware/main/demo.c`, `include/demo.h` if needed
- Modify: `firmware/components/mira_net/include/mira_net.h`, `src/net_service.c`
- Modify: `firmware/main/app_main.c`, `firmware/main/CMakeLists.txt`
- Create: `firmware/dependencies.lock` (generated/locked)

**Interfaces:**
- Consumes: `mira_config_t`; `mira_ui` system/demo API; `microlink_v6` dual-stack API/policy from Task 8.
- Produces:
  - `typedef enum { MIRA_VPN_STOPPED, MIRA_VPN_CONNECTING, MIRA_VPN_CONNECTED, MIRA_VPN_ERROR } mira_vpn_state_t;`
  - `typedef void (*mira_vpn_state_cb_t)(mira_vpn_state_t state, const char *error, void *ctx);`
  - `esp_err_t mira_vpn_start(const mira_config_t *cfg, mira_vpn_state_cb_t cb, void *ctx);`
  - `void mira_vpn_stop(void);`
  - `mira_vpn_state_t mira_vpn_get_state(void);`
  - `bool mira_vpn_get_ipv4(char out[16]);` and `bool mira_vpn_get_ipv6(char out[64]);` (each false when that family is not assigned)
  - Network station API: `esp_err_t mira_net_start_station(const mira_config_t *cfg, uint32_t now_ms);`, `void mira_net_stop_station(void);`
  - `void mira_boot_request_setup(void);` (sets a volatile flag consumed by main loop).

- [ ] **Step 1: Wire the vendored dual-stack component**

Add `microlink_v6` as a local component dependency of `mira_vpn`; do not add a component-manager dependency on upstream `camm2325/microlink`. Confirm its CMake component builds with IDF and that no stock MicroLink package is fetched.

- [ ] **Step 2: Implement VPN adapter**

`mira_vpn_start()` validates VPN config, starts the patched MicroLink client in a dedicated task with config copied internally, maps callbacks to `MIRA_VPN_CONNECTING/CONNECTED/ERROR`, stores a short last error string and any assigned IPv4/IPv6 tunnel addresses via `mira_vpn_get_ipv4()`/`mira_vpn_get_ipv6()`, and `mira_vpn_stop()` cancels/stops cleanly. Empty control URL selects Tailscale; non-empty selects Headscale with optional public key. Config changes always reboot (no live reload). Never log auth key. IPv4-only, dual-stack and IPv6-only address sets are all valid connected outcomes; only an empty address set or failed control/tunnel setup is `MIRA_VPN_ERROR`.

- [ ] **Step 3: Implement station service and state orchestration**

Station service connects Wi-Fi with backoff; publishes `mira_net_status_t` through `mira_net_logic_map_state()` to `mira_ui_set_system_state()`. If VPN enabled, starts adapter after Wi-Fi; handles errors and maps states with Wi-Fi precedence. Track continuous failure; after 60 s call setup request path. Run a 1 s timer tick for recovery. BOOT button task (GPIO0 input, active low, internal pull-up) starts only after boot, calls `mira_boot_button_update()` every 50 ms, and on a 3 s hold stops station/VPN and enters setup mode (or reboots into setup via NVS flag). Setup mode auto-recovery should use the same reboot-to-setup path so mode ownership stays simple.

- [ ] **Step 4: Implement demo sequencer and main loop**

Kconfig `CONFIG_MIRA_DEMO_ENABLED` default `y`. Demo uses only `mira_ui_set_demo_state()`, cycling `BOOT`, `WIFI_CONNECTING`, `READY`, `VPN_CONNECTING`, `ONLINE`, `WIFI_ERROR`, `VPN_ERROR`, `IDLE` with 1.5–2.5 s pauses; it never calls public app API (so it cannot claim APP ownership). Normal boot starts BOOT then station/VPN; network states drive UI; system ownership remains with network, leaving APP priority free. `mira_boot_request_setup()` handler switches to setup and stops station/VPN; setup save/timeout reboots.

- [ ] **Step 5: Build both variants and check size**

Run: `bash scripts/fw_build.sh`  
Expected: default build with the vendored dual-stack/IPv6-only-capable VPN links and succeeds. Run `idf.py -C firmware size` and `idf.py -C firmware size-components`; record app binary size, free flash in factory partition, UI DRAM/flash and `microlink_v6` usage.  
Run with VPN disabled (e.g. `idf.py -C firmware -DCONFIG_MIRA_VPN_ENABLED=n build` or menuconfig override if that Kconfig exists) and confirm build also succeeds. Ensure merged image fits 4 MB. If the fork does not fit without PSRAM, report the exact size overage and do not substitute the stock upstream component.

---

### Task 10: Single-page hardware-build and firmware-flash site

**Files:**
- Create: `site/index.html`, `site/styles.css`, `site/app.js`
- Create: `site/vendor/esp-web-tools/` (vendored npm package browser files, no CDN)
- Create: `scripts/site_build.sh`, `scripts/check_site.py`, `scripts/test_check_site.py`
- Modify: `scripts/fw_build.sh` (emit merged binary + manifest data)
- Modify: `Makefile` (`site`, `fw-all`)
- Create after build: `site/assets/{hero,front,back,exploded}.png`, `site/firmware/mira_one-0.1.0.bin`, `site/firmware/manifest.json`

**Interfaces:**
- Consumes: `images/*.png`, `firmware/version.txt`, `firmware/build/flasher_args.json`, merged binary.
- Produces: `bash scripts/site_build.sh`; `python3 scripts/check_site.py site`; `make site`; `make fw-all`.

- [ ] **Step 1: Write failing site checker tests**

`scripts/test_check_site.py` uses temporary directories to assert `check_site.py` fails for: missing manifest, wrong `chipFamily`, part offset not 0, missing binary, missing referenced image, manifest version mismatch, nonexistent section anchors, and succeeds for a complete fixture. Run:
`python3 -m unittest scripts/test_check_site.py -v`
Expected: FAIL because `scripts/check_site.py` does not exist.

- [ ] **Step 2: Implement checker and build script**

`check_site.py site` checks:
- manifest JSON has `name`, `version` equal `firmware/version.txt`, one build with `chipFamily == "ESP32-S3"`, one part with `offset == 0`, relative `.bin` exists and is > 512 KB.
- every local `src`/`href` in `index.html` exists (except `#anchors`; all anchor targets exist).
- no external script/font/image URLs; vendored ESP Web Tools module file exists.
- required text/sections: hardware assembly, BOM, print settings, flashing, first-time setup, dual-stack IPv6-only-capable Headscale/VPN, BOOT 3 s while running, automatic recovery, plaintext credential warning, "not tested on hardware" limitation.
- no build paths or secrets.

`fw_build.sh` after build runs `idf.py -C firmware merge-bin -o build/mira_one_merged.bin` (or `esptool merge_bin` from `flasher_args.json` if needed), then copies the merged binary into `site/firmware/mira_one-${version}.bin` and writes `site/firmware/manifest.json` with `name: "MIRA ONE"`, version from `version.txt`, chip ESP32-S3, single part offset 0.  
`site_build.sh` runs `fw_build.sh` if needed, copies `images/{hero,front,back,exploded}.png` into `site/assets/`, then runs `python3 scripts/check_site.py site`.

- [ ] **Step 3: Build the single-page site**

One responsive page with sticky in-page nav and sections:
1. Hero: product name, one-line purpose, front/hero render, status badges (CAD verified, hardware tests pending).
2. Hardware build: BOM table from README, printing settings/orientation for both STLs, step-by-step assembly (CNC Kitchen M3 inserts, battery leads/B+/B− before seating, display wiring, foam pads, PWR+D1, close cover with alignment ribs), embedded exploded diagram and detail renders.
3. Wiring: display pin table (marked unverified), battery, optional top 5 V input with D1, combined power warning, polarity/safety notes.
4. Firmware overview: particle display, states, setup hotspot, WiFi/VPN (Tailscale/Headscale on IPv4, dual-stack or IPv6-only networks), recovery and BOOT re-entry (button inside rear cover; hold 3 s while running, not at power-up), plaintext NVS warning and revocable auth key recommendation.
5. Flash: ESP Web Tools `<esp-web-install-button manifest="firmware/manifest.json">`, desktop Chrome/Edge + HTTPS/localhost Web Serial note, unsupported-browser fallback text, firmware version.
6. Limitations: no physical hardware test; pending list (display init/colour, portal, BOOT, IPv4-only/dual-stack/IPv6-only Headscale control/DERP/tunnel and no-PSRAM memory, flashing).

Style: dark navy/graphite background, cyan/teal/violet accents, self-contained CSS, subtle CSS/SVG particle motif, responsive cards/tables, generous spacing, no external fonts/images. Optional small canvas particle decoration must respect `prefers-reduced-motion` and not block content.

`site/app.js`: mobile nav toggle, small copy-to-clipboard helpers if useful, no network requests except same-origin static assets. Do not log or prefill secrets.

- [ ] **Step 4: Vendor ESP Web Tools locally**

Use `npm pack esp-web-tools@10` (or install into a temporary directory), copy the browser module and all its relative chunks/assets into `site/vendor/esp-web-tools/`, update the `<script type="module" src="vendor/esp-web-tools/...">` path, rewrite or verify no CDN URL remains, and confirm the install button element is registered (static check plus browser load).

- [ ] **Step 5: Build, validate and inspect**

Run: `bash scripts/site_build.sh`  
Expected: merged bin + manifest generated, images copied, checker passes.  
Run: `python3 scripts/test_check_site.py -v`  
Expected: PASS.  
Serve `python3 -m http.server 8765 --directory site` and capture desktop (1440×1000) and mobile (390×844) screenshots with Playwright if available; inspect layout, no clipped text, images load, page has no console errors. If Playwright cannot be installed, record that in the final verification notes and rely on static checks plus a manual HTML review.

---

### Task 11: Integration, documentation and full verification

**Files:**
- Modify: `README.md`, `docs/design.md`, `docs/plan.md`, `Makefile`
- Create: `firmware/README.md`, `site/README.md`
- Modify: `docs/superpowers/specs/2026-12-21-firmware-portal-design.md` only if implementation discovers a corrected fact

**Interfaces:**
- Consumes: all prior tasks.
- Produces: final documented, reproducible build/test workflow.

- [ ] **Step 1: Update docs**

`README.md`: add firmware/site deliverables, Make targets (`fw-test`, `fw-build`, `site`, `fw-all`), hardware pinout note, setup/flash summary, links to site and docs, pending hardware tests, build size facts; fix current enclosure test count (`21`, not `20`).  
`firmware/README.md`: ESP-IDF v5.5.7 setup, host tests, build, size, VPN variant, merged binary, partition layout, source map, `microlink_v6` fork/patch and IPv6-only/dual-stack Headscale requirements (`prefixes.v4: ""` only for an IPv6-only test server), limitations.  
`site/README.md`: how to rebuild, local preview, Web Serial HTTPS requirement, vendored library license/version.  
`docs/design.md` / `docs/plan.md`: add firmware/portal architecture summary and implementation checkpoint history without altering enclosure design.

- [ ] **Step 2: Run complete verification**

Run and record output:
- `python3 firmware/tools/gen_glyphs.py`
- `bash scripts/fw_test.sh` (all C host tests, including dual-stack/IPv6-only VPN policy tests)
- `python3 firmware/host_tests/check_v6_source.py` (dual-stack/IPv6-only source audit)
- `python3 -m unittest scripts/test_check_site.py -v`
- `bash scripts/fw_build.sh`
- `source scripts/idf_env.sh && idf.py -C firmware size && idf.py -C firmware size-components`
- `bash scripts/site_build.sh`
- `make test` (enclosure regression; 21 tests)
- `python3 scripts/check.py --all`
Expected: every command passes; merged firmware fits 4 MB; site checker passes; enclosures unchanged.

- [ ] **Step 3: Final check of no false hardware claims**

Search docs/site for statements implying tested hardware and adjust to "expected / unverified on hardware". Confirm the site limitations section and README state hardware tests pending. No further code changes.
