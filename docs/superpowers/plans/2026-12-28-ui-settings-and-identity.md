# Firmware UI Settings and Identity Cleanup Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add persisted schema-v4 device display settings (LED brightness, quiet enabled, quiet duration), refresh the embedded portal to the clean light ESP-site design, animate only the ONLINE glyph particles, and remove Mira “legacy” API framing/aliases while preserving immutable storage/deployment identifiers.

**Architecture:** Extend the strict JSON/NVS configuration model with schema-4 defaults and an explicit schema-3 migration, expose the values through the existing `/api/config` contract, and apply them at boot to the LED and quiet state machine. Keep the UI descriptor model backward-compatible by adding an explicit color mode used only by ONLINE, and keep the portal self-hosted/CSP-safe with static tests guarding markup, tokens, payload fields, and request headers. Identity cleanup is enforced by source audits over active firmware/docs/tools, excluding vendored Microlink and historical plans/specs.

**Tech Stack:** ESP-IDF v5.5.7, C11, jsmn strict JSON, NVS blob storage, vanilla embedded HTML/CSS/JS, Python stdlib host validators, curl OTA over Tailscale HTTPS.

**Spec:** `docs/superpowers/specs/2026-12-28-ui-settings-and-identity-design.md`

## Global Constraints

- Scope is firmware only: edit files under `/workspace/esp32_firmware`; do not modify `signet-bridge`, `esp32_site`, `mira_test_client`, or other repos/standalone askpass state snapshots.
- Schema version is exactly `4`. New settings and defaults: `led_brightness` integer `0..100` default `15`; `quiet_enabled` boolean default `true`; `quiet_grace_seconds` integer `5..86400` default `60`.
- Preserve existing schema-1/2/3 NVS data through migration without erase; any schema-3 load must keep Wi-Fi/VPN/HTTPS/hostname fields and populate the three new fields with defaults.
- Immutable storage/deployment literals remain unchanged: `mira_cfg`, config magic `0x4d495241u`, `mira_cert`, `mira_net`, DRBG personalizations `mira_cert_pair`/`mira_cert_acme`, default/fallback hostname `mira-one`, and existing live DNS/tailnet identifiers. Remove “legacy” framing around them; call them preserved/stored identifiers where needed.
- Canonical request guard is only `X-Signet-Request: 1`; remove `X-MIRA-Request` and `MIRA_IDF_DIR` support everywhere in active firmware/clients/tests/docs/API assets.
- Quiet mode remains display-only/network-online. `quiet_enabled=false` or zero grace disables quiet transitions; USB/portal-busy/setup wake behavior stays unchanged.
- Keep `CONFIG_SIGNET_LED_MAX_BRIGHTNESS` as pre-config boot fallback only; schema-v4 `led_brightness` overrides it after config load. Remove unused `CONFIG_SIGNET_QUIET_GRACE_MS`.
- ONLINE palette remains `{0x07E0, 0x07FF, 0xA81F}`, uses the new `online` globe/network glyph, and keeps its static background equal to VPN_CONNECTING (`0x0841`, no green-tinted `0x0421`). Only ONLINE particles use the new deterministic color-flow mode; other states remain static.
- Portal stays self-hosted and compatible with the existing CSP: no external URLs/CDNs/fonts, no inline scripts/styles, no `innerHTML`/raw HTML injection, and no real secrets/credentials in examples.
- Use the clean light ESP-site visual tokens/layout from `/workspace/esp32_site/styles.css` as reference, but do not copy external URLs or dependencies.
- Do not erase NVS/flash partitions. Never print secrets, Wi-Fi credentials, keys, API keys, or `.mira-test-env.local.md`.
- **Do not commit or push** unless the user explicitly asks. Plan steps intentionally omit commit steps.
- Pi is headless and device/Pi may reboot: preserve recovery discipline and make live checks idempotent.

## Review Focus

- Invalid/malformed new JSON values (negative, float, string, overflow, bool-as-number, out-of-range, null) must not partially mutate live config.
- Schema-3 NVS blobs must migrate once and preserve all existing fields; corrupt/future-schema blobs must remain rejected without erasing data.
- Quiet-disabled UI must disable/dim its duration field and survive the existing busy() enable/disable loop without re-enabling it or dropping submitted values.
- ONLINE particle animation must be deterministic, bounded, clipped per strip, and must never alter background pixels or static-state particle colors.
- Unknown `/api/...` routes and all API docs/config endpoints must continue using canonical request guarding and return the documented JSON 404/error behavior.

---

### Task 1: Schema-4 config model, strict JSON, validation, and NVS migration

**Files:**
- Modify: `components/signet_config/include/signet_config.h`
- Modify: `components/signet_config/src/signet_config.c`
- Modify: `components/signet_config/src/signet_config_json.c`
- Modify: `components/signet_config/port/signet_config_nvs.c`
- Modify: `host_tests/test_config.c`
- Modify: `host_tests/test_config_nvs.c`

**Interfaces:**
- Consumes: existing `signet_config_defaults`, `signet_config_validate`, `signet_config_apply_json`, `signet_config_public_json`, NVS load/save helpers.
- Produces: `SIGNET_CFG_SCHEMA_VERSION == 4`; fields `uint8_t led_brightness`, `bool quiet_enabled`, `uint32_t quiet_grace_seconds` in `signet_config_t`; JSON keys `led_brightness`, `quiet_enabled`, `quiet_grace_seconds`.

- [ ] **Step 1: Add failing schema-4 config/JSON tests**

In `host_tests/test_config.c`, update schema expectations to 4 and add assertions for:
- defaults: `schema_version == 4`, `led_brightness == 15`, `quiet_enabled == true`, `quiet_grace_seconds == 60`;
- valid partial JSON updates each field independently and preserves omitted values; public JSON contains all three fields with the expected schema value;
- invalid JSON values leave the target config byte-for-byte unchanged: `led_brightness` `-1`, `101`, `"50"`, `50.5`, `true`; `quiet_enabled` `0`, `"true"`, `null`; `quiet_grace_seconds` `4`, `86401`, `-1`, `"60"`, `60.0`, and a huge overflowing integer; schema literal `3` is rejected.

In `host_tests/test_config_nvs.c`, rename schema-1/2 fixture identifiers/comments away from `legacy` (for example `stored_cfg_*`, `schema1_*`) while keeping the `mira_cfg` namespace/magic literals, and add:
- `test_schema3_blob_migrates_to_schema4_defaults`: build a schema-3 blob with non-default Wi-Fi/VPN/HTTPS/hostname values, load it, assert all old fields preserved and new fields are `15/true/60`, and assert the saved blob now reports schema 4;
- `test_schema4_roundtrip`: save/load new values (`0`, `false`, `86400`) and verify equality;
- update corrupt/future-schema test to use schema `5` and assert load fails without erasing/changing the stored blob;
- assert schema-1/2 migrations also populate `15/true/60`.

- [ ] **Step 2: Run tests to verify failure**

Run no-ASan runner for `test_config` and `test_config_nvs` (or recreate `/tmp/opencode/fw_test_noasan.sh` if missing). Expected: compile/test failures for missing schema 4/fields/defaults and migration cases.

- [ ] **Step 3: Implement schema-4 config/JSON/NVS**

- In `signet_config.h`, set schema macro to 4 and append the three fields to `signet_config_t` after existing fields.
- In `signet_config.c`, set defaults `15/true/60`; validate ranges (`led_brightness <= 100`, `quiet_grace_seconds >= 5 && <= 86400`) and return `ESP_ERR_INVALID_ARG` on invalid values. Reword the hostname comment away from “Legacy”.
- In `signet_config_json.c`, accept schema literal `'4'`, add a strict non-negative decimal integer parser (all digits, full token, bounds checked, reject leading sign/float/string/bool/null/overflow) and strict bool handling for the new keys. Keep atomic failure semantics: validate cloned config and only assign on success. Emit the fields in `signet_config_public_json` in stable order alongside hostname/VPN/web fields; preserve existing first-network convenience keys without calling them legacy.
- In `signet_config_nvs.c`, add `signet_config_v3_t` matching the prior schema-3 struct layout through `same_user_only`, add `cfg_blob_v3_t`, and extend `signet_config_nvs_load()` to try current schema-4 exact blob first, then migrate schema 3 after the schema-2/1 checks in a way that still detects corrupt/wrong-size blobs. Migrate field-by-field onto `signet_config_defaults()` so old fields are retained and new fields get defaults; validate and save the migrated blob. Ensure schema-1/2 migrations start from defaults. Rename `fill_legacy_network` and related comments to non-“legacy” wording such as `fill_single_network`.

- [ ] **Step 4: Run Task 1 tests**

Run the no-ASan runner; expected PASS for all C config/NVS tests and all existing config checks. Verify `test_config_nvs` still covers schema-1/2 migration and corrupt rejection.

---

### Task 2: Runtime LED brightness and config-driven quiet duration

**Files:**
- Modify: `components/signet_led/include/signet_led.h`
- Modify: `components/signet_led/src/signet_led_esp.c`
- Modify: `components/signet_led/Kconfig`
- Modify: `components/signet_net/core/signet_quiet_logic.h`
- Modify: `components/signet_net/core/signet_quiet_logic.c`
- Modify: `components/signet_net/Kconfig`
- Modify: `main/app_main.c`
- Modify: `host_tests/test_quiet_logic.c`
- Create: `host_tests/check_settings_source.py`
- Modify: `scripts/fw_test.sh`

**Interfaces:**
- Consumes: schema-4 fields from Task 1; `signet_quiet_step`, `signet_wifi`/boot flow in `app_main.c`.
- Produces: `uint32_t signet_quiet_grace_ms(bool quiet_enabled, uint32_t quiet_grace_seconds)`; `void signet_led_set_brightness_percent(unsigned percent)`; new source audit.

- [ ] **Step 1: Add failing host tests and audit**

In `host_tests/test_quiet_logic.c`, add `test_config_quiet_grace_ms`:
- `signet_quiet_grace_ms(true, 60) == 60000u`;
- `signet_quiet_grace_ms(false, 60) == 0u`;
- `signet_quiet_grace_ms(true, 5) == 5000u`, `signet_quiet_grace_ms(true, 86400) == 86400000u`.

Create `host_tests/check_settings_source.py` that strips C comments and asserts:
- `signet_led_set_brightness_percent` is declared in `signet_led.h` and implemented in `signet_led_esp.c`;
- runtime brightness storage uses atomic/qualified load/store (or equivalent thread-safe mechanism) and percent is clamped/converted through `signet_led_brightness_from_percent`;
- `app_main.c` calls `signet_led_set_brightness_percent` after config load/defaults and calls `signet_quiet_grace_ms(cfg.quiet_enabled, cfg.quiet_grace_seconds)` when computing quiet grace, with no `CONFIG_SIGNET_QUIET_GRACE_MS` reference;
- `components/signet_net/Kconfig` has no `SIGNET_QUIET_GRACE_MS` symbol;
- `signet_led.h` quiet wording says network online/display off rather than stopping station networking;
- LED Kconfig help states `CONFIG_SIGNET_LED_MAX_BRIGHTNESS` is the pre-config boot fallback overridden by schema-v4 `led_brightness`.

Add `python3 "$ROOT/host_tests/check_settings_source.py"` to `scripts/fw_test.sh` after `check_net_source.py`.

- [ ] **Step 2: Run tests to verify failure**

Run `test_quiet_logic` and `check_settings_source.py`. Expected: missing function/setter and audit failures.

- [ ] **Step 3: Implement runtime wiring**

- Add `signet_quiet_grace_ms` to quiet logic header/source with the exact signature above; multiply seconds by `1000u` when enabled, return `0` when disabled.
- Add `signet_led_set_brightness_percent(unsigned percent)` to `signet_led.h`; in `signet_led_esp.c` make the runtime max-brightness variable atomic (or protected consistently with atomics), clamp input above 100, convert through `signet_led_brightness_from_percent`, and make the setter a no-op in disabled builds. Keep LED task loading the cap safely each render pass. Update quiet/display comments.
- Update LED Kconfig help and remove `SIGNET_QUIET_GRACE_MS` from `components/signet_net/Kconfig`.
- In `app_main.c`, after `signet_config_defaults`/NVS load, apply `signet_led_set_brightness_percent(cfg.led_brightness)` (also for default config), compute quiet grace via `signet_quiet_grace_ms(cfg.quiet_enabled, cfg.quiet_grace_seconds)`, and pass that value into the existing quiet tick loop. Preserve wake behavior.

- [ ] **Step 4: Run Task 2 checks**

Run `test_quiet_logic.c` and `check_settings_source.py`; expected PASS. Re-run all quiet tests to confirm disabled grace and wake rules remain intact.

---

### Task 3: Deterministic ONLINE particle color flow with static background

**Files:**
- Modify: `components/signet_ui/include/signet_ui.h`
- Modify: `components/signet_ui/state_defs.c`
- Modify: `components/signet_ui/core/signet_ui_core.c`
- Modify: `host_tests/test_ui_core.c`
- Modify: `host_tests/test_ui_states.c` (only if descriptor expectations require it)

**Interfaces:**
- Consumes: built-in ONLINE descriptor, `signet_ui_core_t`, `signet_ui_core_apply_state`, `signet_ui_core_step`, `signet_ui_core_render_strip`, `signet_ui_core_particles`.
- Produces: `signet_ui_color_mode_t` with `SIGNET_UI_COLOR_STATIC = 0` and `SIGNET_UI_COLOR_FLOW`; `color_mode` field on `signet_ui_state_desc_t`; ONLINE uses FLOW, all other built-ins static.

- [ ] **Step 1: Add failing UI tests**

Add to `host_tests/test_ui_core.c`:
- `test_online_declares_flow_and_builtin_states_are_static`: ONLINE descriptor `color_mode == SIGNET_UI_COLOR_FLOW`; BOOT/IDLE/READY descriptors `== SIGNET_UI_COLOR_STATIC`.
- `test_online_particle_colors_flow_deterministically`: apply ONLINE at t=0, step at t=0/1000/2000/3000, collect particle colors and assert (a) at least two distinct non-background particle colors appear at steady state, (b) at least one particle changes color between t=0 and t=1000, and (c) two cores with same seed and same timestamp produce identical particle colors and rendered frame.
- `test_online_background_remains_static`: render ONLINE at t=0 and t=1500 and compare corner/background pixels that no particle covers (or render with `particle_count=0` clone) to the background vignette derived from `desc.bg`; assert equal across times and unchanged from static background.
- `test_static_state_particles_do_not_flow`: run IDLE/READY at multiple times and assert particle colors remain palette/transition-derived with no flow mode change.

- [ ] **Step 2: Run test_ui_core to verify failure**

Run no-ASan runner for `test_ui_core` and UI state tests. Expected: missing `color_mode`/flow assertions fail after compile updates are added.

- [ ] **Step 3: Implement descriptor mode and deterministic flow**

- Add `signet_ui_color_mode_t` and append `color_mode` to `signet_ui_state_desc_t` in `signet_ui.h`. Zero default is STATIC, preserving custom-state initialization.
- In `state_defs.c`, set `.color_mode = SIGNET_UI_COLOR_STATIC` for all existing states and `.color_mode = SIGNET_UI_COLOR_FLOW` for `s_online`; use the new `signet_glyph_online` glyph and `bg 0x0841` matching VPN_CONNECTING, keeping palette `{0x07E0,0x07FF,0xA81F}` and `SIGNET_MOTION_GLYPH`.
- In `signet_ui_core.c`, keep background rendering completely independent of particle flow. For FLOW states, compute each particle color deterministically from palette/index/position/time, e.g. cycle a 16-bit phase over a 4000 ms period with spatial offset from particle x/y and index, blending palette[0]→palette[1]→palette[2]→palette[0] using existing `blend565`/sine helpers. Apply flow with transition easing from the prior color so state changes remain smooth; for STATIC states retain existing from/target palette behavior. Keep per-layer stack within `check_ui_stack.py` limits and avoid non-deterministic RNG/float/time APIs.

- [ ] **Step 4: Run Task 3 checks**

Run `test_ui_core`, `test_ui_states`, `check_ui_stack.py`, and glyph checks. Expected PASS, including determinism/bounds/strip-clipping tests.

---

### Task 4: Clean light portal refresh and Device & display controls

**Files:**
- Modify: `components/signet_web/assets/index.html`
- Modify: `components/signet_web/assets/portal.css`
- Modify: `components/signet_web/assets/portal.js`
- Create: `host_tests/check_portal_ui.py`
- Modify: `scripts/fw_test.sh`

**Interfaces:**
- Consumes: schema-4 config fields through existing `GET/POST /api/config` and existing portal status/console/scan/config endpoints.
- Produces: light portal markup/CSS, `#led_brightness`, `#led_brightness_value`, `#quiet_enabled`, `#quiet_grace_seconds` controls, config submit payload with the three fields, canonical-only `X-Signet-Request` header.

- [ ] **Step 1: Add failing portal static checks**

Create `host_tests/check_portal_ui.py` validating embedded assets as text (no browser required):
- `index.html` links only `/portal.css` and `/portal.js`, contains no inline `<script>` body or `style=` attributes/external URLs, and retains existing functional IDs/panels (`form`, `scan`, `add-network`, `scan-list`, `wifi-networks`, `hostname`, VPN/HTTPS/console/login panels, `save`, `reboot`).
- Device & display section exists with `#led_brightness` range `0..100`, `#led_brightness_value` numeric output, `#quiet_enabled` checkbox, and `#quiet_grace_seconds` numeric input with `min=5`, `max=86400`, `step=1`.
- `portal.css` uses the light ESP-site tokens/values (`#edf1f3`/`#fbfdfd`/`#17618f` family, 6px radius, system/display/mono font stacks, subtle grid/header accent) and no external `url(http...)`/imports.
- `portal.js` references and submits `led_brightness`, `quiet_enabled`, `quiet_grace_seconds` with defaults `15/true/60`; updates the numeric brightness display; manages `quiet_grace_seconds.disabled` based on quiet state and re-applies it after `busy(false)`; uses only `X-Signet-Request` (assert no `X-MIRA-Request`); uses `textContent`/safe DOM APIs and no `innerHTML`/`insertAdjacentHTML`/`document.write`.

Add `check_portal_ui.py` to `scripts/fw_test.sh` after `check_api_docs.py`.

- [ ] **Step 2: Run audit to verify failure**

Run `python3 host_tests/check_portal_ui.py`. Expected: failures for dark-only tokens/missing controls/legacy header assertions.

- [ ] **Step 3: Implement portal redesign and controls**

- Rewrite `index.html` structure with the clean light ESP-site visual hierarchy while preserving every existing ID and behavior: sticky top header with subtle accent rule/brand mark, status/banner, concise cards for Node, Wi-Fi, VPN, HTTPS & access, new Device & display card, actions, Serial console, Browser login, footer. No inline CSS/JS/external assets.
- Rewrite `portal.css` with the reference light token palette (`--bg:#edf1f3`, `--bg-2:#e4eaed`, `--surface:#fbfdfd`, `--surface-2:#f2f6f8`, `--ink:#10191f`, `--text:#17232b`, `--muted:#485863`, `--faint:#586973`, line/line-strong/grid/accent/ok/warn/danger tokens), 6px radius, clean restrained cards/plates, focus states, responsive layout, and dimmed/disabled styling for quiet duration. Keep self-contained.
- Update `portal.js`: `jsonRequest` sends only `X-Signet-Request: 1`; remove Mira fallback commentary; add a display-settings sync function controlling `#led_brightness_value` text and disabling/dimming `#quiet_grace_seconds` when quiet is off; call it on load/change and after `busy(false)` alongside existing sync functions; populate defaults when fields are absent; include integer/bool fields in config POST; keep client validation aligned to server ranges but rely on server errors for authority.

- [ ] **Step 4: Run Task 4 checks**

Run `check_portal_ui.py` and existing `check_api_docs.py`; expected PASS. Ensure no inline style/script or forbidden API header remains.

---

### Task 5: Canonical request header and Mira “legacy” identity cleanup

**Files:**
- Modify: `components/signet_net/core/signet_portal_logic.h`
- Modify: `components/signet_net/core/signet_portal_logic.c`
- Modify: `components/signet_net/src/http_portal.c`
- Modify: `tools/device_web.py`
- Modify: `host_tests/test_portal_logic.c`
- Modify: `host_tests/test_device_web.py`
- Modify: `components/signet_web/assets/openapi.json`
- Modify: `host_tests/check_api_docs.py`
- Modify: `scripts/setup_esp_idf.sh`
- Modify: active identity comments/tests in `components/signet_config`, `components/signet_cert`, `components/signet_net`, `components/signet_web`, `README.md`, and active docs as needed
- Create: `host_tests/check_identity_source.py`
- Modify: `scripts/fw_test.sh`

**Interfaces:**
- Consumes: Task 1 schema-4 config JSON and Task 2/3 settings descriptors.
- Produces: `bool signet_portal_request_headers_ok(bool has_signet, const char *signet_value);` canonical-only guard, OpenAPI schema-v4 contract, identity audit.

- [ ] **Step 1: Add failing canonical-header/identity/spec tests**

- In `host_tests/test_portal_logic.c`, replace the dual-header test with `test_request_guard_requires_canonical_signet_header`: accepts only `has_signet=true`, value `"1"`; rejects absent, NULL, `""`, `"0"`, `"true"`, `" 1"`. Update all calls to the two-argument signature.
- In `host_tests/test_device_web.py`, assert mutating requests send canonical `X-Signet-Request: 1`; update tests for OTA/config/scan/reboot headers accordingly.
- In `host_tests/check_api_docs.py`, assert OpenAPI schema version/example is 4 and contains `led_brightness`, `quiet_enabled`, `quiet_grace_seconds` with bounds/defaults; assert embedded OpenAPI/spec/guide has no old-header or Mira “legacy” identity wording; require guide mention of the new settings and canonical header.
- Create `host_tests/check_identity_source.py` scanning shipped/API-facing active files only: non-vendored `components/signet_*`, `main`, `tools`, `scripts/setup_esp_idf.sh`, `README.md`, and active API-facing `docs/superpowers/specs/2026-12-28-*.md` (excluding `components/microlink_v6`, build dirs, historical plans/specs, and audit scripts/tests themselves to avoid matching the audit literals). Forbid case-insensitive `x-mira-request`, `mira_idf_dir`, and `legacy` framing in those files. It must assert preserved identifiers `mira_cfg`, `mira_cert`, `mira_net`, and `0x4d495241u` still exist where required, so cleanup does not rename persistence keys.
- Wire `check_identity_source.py` into `scripts/fw_test.sh`.

- [ ] **Step 2: Run tests to verify failure**

Run `test_portal_logic`, `test_device_web.py`, `check_api_docs.py`, and `check_identity_source.py`. Expected: compile failure for old signature/legacy header acceptance plus audit/spec failures.

- [ ] **Step 3: Implement canonical guard and cleanup**

- Simplify `signet_portal_request_headers_ok` to canonical header only; require exact `"1"`. Update `require_post_headers` in `http_portal.c` to read only `X-Signet-Request` (with existing present-but-invalid/overlong handling) and reject missing/old header.
- Remove `X-MIRA-Request` from `portal.js` and `tools/device_web.py`; update tests.
- Remove `MIRA_IDF_DIR` fallback/comment from `scripts/setup_esp_idf.sh`, using `${SIGNET_IDF_DIR:-$HOME/.local/esp-idf-v5.5.7}`.
- Update OpenAPI spec fully for schema 4/new settings and canonical header; reword first-network convenience fields without legacy framing; update guide/examples/curl payloads and config/public schemas.
- Rename comments/helpers/test identifiers away from “legacy” in active config/NVS/cert/net/portal/tool docs and tests, while preserving immutable storage/deployment literals and wording them as preserved/stored deployment identifiers. Do not edit vendored Microlink or historical plans/specs. Update the active API design spec to canonical header and schema-4/settings wording where it currently advertises the old header/schema.
- Update `README.md` sections for schema 4, settings controls, canonical header, preserved deployment identifiers, and host test coverage; remove old-header/MIRA env fallback claims. Ensure `check_api_docs.py` still validates routes/assets/guide.

- [ ] **Step 4: Run Task 5 checks**

Run `test_portal_logic`, `test_device_web.py`, `check_api_docs.py`, `check_identity_source.py`, and all existing Python audits. Expected PASS.

---

### Task 6: Documentation, full verification, production build, OTA deploy, and live schema-3 migration proof

**Files:**
- Modify: `README.md`
- Modify: `/workspace/SIGNET_NOTES.md`
- Build output: `/workspace/esp32_firmware/build/signet_one.bin`
- Modify only if verification reveals defects in prior tasks; otherwise no new source changes.

**Interfaces:**
- Consumes: completed Tasks 1–5 and existing live Tailscale HTTPS device `https://mira-one.head.js-head.nan.whka.de/` (staging cert, `curl -k`).
- Produces: updated docs, green full host/audit suite, production firmware image and live schema-3→4 migration/OTA verification.

- [ ] **Step 1: Update docs before final deploy**

Update `README.md` with schema-4 settings (`led_brightness` 0–100 default 15, `quiet_enabled` default true, `quiet_grace_seconds` 5–86400 default 60), Device & display controls, canonical `X-Signet-Request` examples, preserved deployment identifiers (not “legacy”), test coverage including `check_portal_ui.py`, `check_settings_source.py`, and `check_identity_source.py`, and no `X-MIRA-Request`/`MIRA_IDF_DIR` references. Update `/workspace/SIGNET_NOTES.md` with design decisions, migration/build/deploy evidence, and any environmental limitations (no Node/browser; ASan unavailable on Pi so no-ASan runner used).

- [ ] **Step 2: Run complete host/audit suite**

Use `/tmp/opencode/fw_test_noasan.sh` (recreate from `scripts/fw_test.sh` with sanitizer flags removed and fixed `ROOT=/workspace/esp32_firmware` if `/tmp` was wiped). Run:
- all C host tests (including config/NVS/quiet/UI),
- `test_device_web.py`,
- `check_nvs_security.py`,
- `check_ui_stack.py`,
- `check_boot_ui_owner.py`,
- `check_net_source.py`,
- `check_settings_source.py`,
- `check_portal_ui.py`,
- `check_api_docs.py`,
- `check_identity_source.py`,
- `tools/gen_glyphs.py --check`,
- `check_v6_source.py`.

Expected: all pass. Also run `git diff --check` and confirm only intended files changed; do not commit/push.

- [ ] **Step 3: Build production image**

Run with IDF v5.5.7: `. /root/.local/esp-idf-v5.5.7/export.sh && idf.py -B build build`. Confirm `build/signet_one.bin` fits OTA slot `0x1F0000` (2,031,616 bytes); record size and SHA-256. Do not erase NVS.

- [ ] **Step 4: Deploy over Tailscale HTTPS and prove schema-3 migration**

First record current live schema/status without printing secrets: `GET /api/status` and `GET /api/config` (`curl -k`) should show schema 3 and current active partition. Upload the new image with:
`curl -k --max-time 240 -X POST https://mira-one.head.js-head.nan.whka.de/api/ota -H 'X-Signet-Request: 1' -H 'Content-Type: application/octet-stream' --data-binary @build/signet_one.bin`
Confirm HTTP 200 JSON `ok:true` with `restarting:true`, then poll `/api/status` up to a couple of minutes for reboot/reconnect and a changed `active_partition`.
Verify after reboot:
- `GET /api/config` returns `schema_version: 4`, new fields with migrated/default values, and existing Wi-Fi/VPN/HTTPS/hostname configuration preserved (inspect non-secret summary only; do not print keys/passwords);
- `GET /api/status` reports Wi-Fi/VPN connected and expected active partition;
- `/api`, `/api/`, `/api/docs.css`, `/api/docs.js`, `/api/openapi.json` serve updated docs with canonical header and schema 4; unknown `/api/nope` still returns JSON 404;
- POST without `X-Signet-Request` (or with only old `X-MIRA-Request`) is rejected; a harmless canonical POST (for example `/api/scan` or config no-op only if appropriate) works, and quiet/LED settings survive reboot. Avoid destructive changes/printing secrets.

- [ ] **Step 5: Final verification report**

Run full host suite once more on final tree if any source changed after build; record exact pass/fail commands, image size/SHA prefix, active partition before/after, schema-4 config fields, and any unresolved environmental limits in `/workspace/SIGNET_NOTES.md`. Do not commit/push.
