# Device Settings, Portal Refresh, Online Glyph, and Identity Cleanup Design

## Intent

Complete the six queued firmware/UI items in `/workspace/TASKS.md` without changing the existing API's security model or dropping persisted device state:

1. Make the embedded portal use the cleaner light technical style of the ESP site.
2. Let the portal configure status-LED brightness.
3. Let the portal enable or disable display quiet mode.
4. Let the portal configure how long inactivity takes before quiet mode starts.
5. Give the ONLINE state a more expressive glyph and particle color movement while keeping the background consistent with the connecting state, not tinted or animated.
6. Remove old Mira API framing and aliases, retaining only persistence literals and identifiers that cannot change without losing existing configuration, certificates, or DNS identity.

This is a coordinated firmware, embedded-web, config-storage, and display-animation change. The live device is updated by the existing OTA path and must keep its stored Wi-Fi, VPN, certificate, and partition state.

## Goals

- A schema-v4 configuration atomically stores and validates:
  - `led_brightness`: integer percent, `0..100`, default `15`.
  - `quiet_enabled`: boolean, default `true`.
  - `quiet_grace_seconds`: integer seconds, `5..86400`, default `60`.
- Existing schema-3 (and older schema-1/schema-2) NVS blobs migrate to schema 4 without erasing NVS, certificates, Wi-Fi/VPN credentials, or hostname. Migrated configs get the defaults above.
- LED brightness is applied at boot from the loaded configuration, in addition to the existing boot-time fallback needed before config is loaded. Value `0` turns the LED output off; the existing quiet/state LED patterns otherwise keep their behavior scaled by this cap.
- Quiet mode uses the stored enable flag and grace duration:
  - `quiet_enabled == false` disables quiet mode entirely; the display remains on.
  - `quiet_enabled == true` enters display-only quiet mode after `quiet_grace_seconds` of inactivity, preserving the current network-online behavior and wake rules.
- The embedded portal keeps all current functionality (status, multi-network Wi-Fi editor/scan, VPN, HTTPS/access flags, console, browser login, save/reboot) and adds the three device/display settings. Saving them persists through the existing `POST /api/config` path and the normal save/reboot behavior.
- The portal adopts the light technical visual language of `/workspace/esp32_site/styles.css`: light grid-textured background, dark-blue/ink text, restrained plates/cards, accent blue controls, compact uppercase labels, accessible focus states, responsive layout. It remains fully self-hosted and compatible with the existing self-only CSP; no external fonts, scripts, styles, CDN assets, or inline handlers.
- The ONLINE state uses the same dark background (`0x0841`) as VPN_CONNECTING rather than a green-tinted `0x0421`, and replaces the solid cloud with an expressive globe/network glyph (`online`). Its particles use a deterministic, smooth palette flow across the glyph and over time so it reads as active without flashing or changing the background. Other UI states retain their existing behavior and determinism.
- Project-authored active code, API reference/playground/spec text, scripts, tests, and documentation stop presenting Mira as a current API identity or retaining Mira-named request aliases:
  - Stop sending and accepting the former Mira request header; only `X-Signet-Request: 1` is valid.
  - Remove the former Mira ESP-IDF directory environment fallback from setup tooling; only `SIGNET_IDF_DIR` is supported.
  - Rename project-authored migration helpers/tests/comments away from obsolete naming where practical (use "stored", "earlier schema", or explicit schema numbers).
  - Reword `wifi_ssid`/`has_wifi_password` as first-network convenience fields rather than old-schema fields; keep their API compatibility because existing clients and responses use them.
  - Rewrite active migration documentation so it describes earlier Signet configuration schemas without casting Mira as an API identity.

## Non-goals

- No new control API or new HTTP route. The existing config GET/POST, docs routes, authentication/guard rules, OTA, console, and agent endpoints keep their contracts.
- No change to quiet mode's core policy: quiet turns off the display while keeping Wi-Fi, VPN, and HTTPS online; it still wakes on USB, portal activity/busy state, and setup.
- No second independent quiet timing behavior (for example a post-wake hold timer) is introduced; the queued request was clarified as the single inactivity grace duration with a separate enable switch.
- No animated background. The ONLINE background stays static and matches VPN_CONNECTING; only glyph artwork and particle color motion change.
- No NVS namespace/magic/certificate DRBG literal renames, no certificate migration, no hostname rename of existing devices, and no change to the live device's DNS/ACM/Headscale identity.
- Vendored `microlink_v6` protocol-migration code and comments about older wire/NVS formats are out of scope for identity cleanup. Historical internal superpowers specs/plans are not rewritten as if history changed, except active/current references tied to shipped API docs/README should be corrected.

## Constraints

- ESP-IDF v5.5.7 target build, existing OTA app slot `0x1F0000` bytes; changes must stay comfortably below the slot limit.
- Existing `scripts/fw_test.sh` uses sanitizers that abort in the Pi/container environment; use the no-ASan host-test runner for verification and keep all portable C tests host-runnable.
- Portal remains self-contained under CSP `default-src 'self'`, no inline scripts/styles; all DOM rendering remains text-safe (`textContent`/DOM nodes, no raw HTML injection).
- Never print or commit secrets; do not erase NVS/flash or keys. Existing stored config schema 3 on the live board must migrate in place after OTA.
- No git commit/push unless the user explicitly asks.
- Preserve existing dirty/untracked files and unrelated branches; make targeted changes consistent with current component structure.

## Approaches Considered

### Device settings persistence

- **Chosen: schema-v4 single config blob.** Extend `signet_config_t`, define the previous schema-3 blob layout explicitly for migration, bump `SIGNET_CFG_SCHEMA_VERSION` to 4, expose the new fields in JSON, and validate them centrally. This preserves the existing atomic config/checksum/migration model and makes host testing straightforward.
- Rejected: separate NVS keys for UI settings. It splits validation/save semantics, complicates atomic rollback and tests, and introduces another persistence path.
- Rejected: keep schema 3 and append fields opportunistically. That makes old/new binary compatibility ambiguous and risks misreading a differently sized blob.

### Portal visual refresh

- **Chosen: rewrite `portal.css` and adjust `index.html` to the ESP site's light token system**, keeping the existing IDs/JS behavior and adding the new settings section. Self-hosted CSS, no build pipeline or external dependency.
- Rejected: vendor a CSS framework/CDN. It adds payload size, violates/weakens offline self-contained serving, and exceeds OTA headroom concerns.
- Rejected: iframe or separate page. It complicates status/config/console integration and does not give a cleaner native portal.

### ONLINE glyph animation

- **Chosen: add an explicit color mode to UI state descriptors and enable a deterministic palette-flow mode only for ONLINE.** Background stays `desc->bg`; particle colors cycle smoothly along a spatial/time phase. Existing states use static colors.
- Rejected: animate the background/vignette. Directly contradicts the request and distracts from the glyph.
- Rejected: add random particle sparkle. Non-deterministic and harder to test/verify on the small display; the flow should be smooth and repeatable.

### Mira identity cleanup

- **Chosen: remove non-persistence aliases and wording** while retaining immutable storage constants (`mira_cfg`, config magic, `mira_cert`, DRBG personalization, existing namespaces), fallback/default hostname `mira-one`, and live DNS identifiers. Update API docs/UI/tools/tests/scripts in the same change so clients and server agree.
- Rejected: keep the former Mira request header indefinitely "just in case." It perpetuates the identity the user wants removed; old firmware can still be updated through its own existing UI/CLI if needed.
- Rejected: rename NVS namespaces/magic/hostname. This would lose existing config/certificates or change device identity and is unsafe for deployed hardware.

## Detailed Design

### Config model and JSON

`signet_config_t` gains, after existing fields:

- `uint8_t led_brightness;`
- `bool quiet_enabled;`
- `uint32_t quiet_grace_seconds;`

Defaults in `signet_config_defaults()`: schema `4`, LED brightness `15`, quiet enabled `true`, quiet grace `60` seconds. Validation enforces brightness `0..100` and grace `5..86400`; rejects invalid JSON types/ranges with existing `SIGNET_CFG_ERR_*` behavior.

`signet_config_apply_json()` accepts `schema_version` literal `4`, and parses the new fields as strict JSON integer/boolean values using the existing strict-jsmn style. Omitted fields preserve existing values. `signet_config_public_json()` emits all three fields in addition to the existing public config fields. Existing first-network shorthand fields remain emitted/accepted under the names `wifi_ssid`/`has_wifi_password`, documented as first-network convenience fields.

### NVS migration

`sigconfig_nvs.c` keeps the current `mira_cfg` namespace, key, magic, and checksum. It defines an explicit schema-3 struct/blob layout (the previous `signet_config_t` layout) so a stored schema-3 blob can be validated and copied field-by-field into a schema-4 config with the new defaults; then it saves the migrated blob atomically using the existing save path. Schema-1 and schema-2 migrations continue to map to the current schema with the same defaults. Corrupt, oversized, or invalid blobs still fail safely and are not erased. Host tests cover schema-1/2/3 migration, schema-4 round-trip, validation boundaries, and preservation of corrupt/older data.

### LED brightness runtime

Add a runtime setter in `components/signet_led` (for example `signet_led_set_brightness_percent(unsigned percent)`) that clamps `0..100`, converts with existing `signet_led_brightness_from_percent()`, and atomically publishes the cap to the LED task. `signet_led_init()` keeps its compile-time fallback so boot progress is visible before config load; after `signet_config_nvs_load()` succeeds, `app_main` applies the persisted brightness. The LED task reads the cap atomically each frame. No new LED effect mapping is required; brightness `0` naturally yields an off frame.

### Quiet settings runtime

`app_main` derives the quiet grace passed to `signet_quiet_step()` from the loaded config:

- disabled -> `0` (existing quiet-disabled sentinel; display stays enabled and no sleep action is emitted)
- enabled -> `quiet_grace_seconds * 1000`, clamped by config validation

Existing wake rules and display-only quiet behavior remain unchanged. Missing/invalid config falls back to the config defaults already loaded before network startup.

### Portal layout and controls

Keep the existing page structure and IDs where practical, restyle to a clean light technical layout using the ESP site's tokens and typography principles, with no external assets. Add a "Device & display" form section containing:

- LED brightness control (`0..100`, displayed with current value; numeric/range control)
- Quiet mode enabled checkbox, with explanation that quiet turns off only the display while Wi-Fi/VPN/HTTPS stay reachable
- Quiet grace period in seconds (`5..86400`, default `60`), disabled/dimmed in the form when quiet mode is off
- Clear save/reboot note consistent with existing config behavior

`portal.js` loads saved values from `/api/config`, validates ranges client-side with server-side validation as authority, includes the three fields in `POST /api/config`, and keeps all existing fields/behavior. Remove the old Mira request header from requests so only `X-Signet-Request: 1` is sent.

### ONLINE particle color flow

Extend `signet_ui_state_desc_t` with an explicit color animation mode (default static for all existing descriptors). Set the ONLINE built-in descriptor to the flowing-palette mode with a new expressive `online` globe/network glyph (`signet_glyph_online`) and a standard static background `0x0841` matching VPN_CONNECTING. Remove the green-tinted `0x0421` background and solid cloud glyph from ONLINE. During `signet_ui_core_step()`, after transition easing, each particle's color for flowing mode is computed deterministically from the state palette, particle index, position, and `now_ms` using the existing fixed-point sine/blend helpers, producing smooth cyclic palette changes across the glyph. Background rendering and vignette remain static. Add host tests that ONLINE declares the new glyph, uses the same background as VPN_CONNECTING, particles take multiple palette-derived colors, vary over time, remain deterministic, and that static states/background stay unchanged; keep existing UI tests passing.

### Identity cleanup implementation

- Change `signet_portal_request_headers_ok` / callers to require exactly `X-Signet-Request: 1`; remove old header parsing and all client/test/doc references.
- Remove the former Mira ESP-IDF directory environment fallback from `scripts/setup_esp_idf.sh` and its documentation.
- Rename project code/test names/comments that call old config blocks by obsolete names into schema-numbered or "stored/earlier" terminology; keep immutable storage literals and comments explicitly stating they are preserved storage identifiers, not API aliases.
- Update `README.md`, OpenAPI `x-signet-guide`/descriptions/examples/schema to schema 4 and the new settings, with no old Mira header/identity wording. Update `tools/device_web.py`, `portal.js`, host tests, and `host_tests/check_api_docs.py` expectations accordingly. Update current active specs only where needed for consistency; do not rewrite unrelated historical plans.

## Verification and Rollout

- No-ASan host tests: all portable C tests including config JSON/validation/NVS migrations, portal guard rejects old header and accepts canonical header only, device web client sends only canonical header, quiet logic, LED brightness conversion/render, UI color-flow determinism/static behavior.
- Python audits/glyph checks (`check_api_docs.py`, `test_device_web.py`, `check_nvs_security.py`, `check_ui_stack.py`, `check_boot_ui_owner.py`, `check_net_source.py`, `check_v6_source.py`, `gen_glyphs.py --check`), plus focused schema-4/OpenAPI checks.
- Build production image with ESP-IDF v5.5.7; confirm OTA slot size/sha. Deploy over tailnet HTTPS OTA, verify schema-3 NVS migrates to schema 4 while config and cert remain valid, `/api/config` exposes new fields, `/api` docs show schema 4/new controls, `/api/status` stays healthy and `active_partition` switches. Update `README.md`/`SIGNET_NOTES.md` with behavior and verification. Do not erase NVS or commit/push without explicit user request.

## Builder-Check Decisions

- **Firmware scope only:** the user confirmed we are working in the firmware repo now. Do not modify `signet-bridge`, `esp32_site`, or `mira_test_client`, and do not mirror the ONLINE animation into the standalone askpass UI in this change.
- **Kconfig cleanup:** keep `CONFIG_SIGNET_LED_MAX_BRIGHTNESS` as the pre-config boot fallback only, with help text explaining that schema-v4 `led_brightness` overrides it at runtime. Remove the now-unused `CONFIG_SIGNET_QUIET_GRACE_MS` setting and update related README/Kconfig wording so config is the single runtime source of truth.
- **No-ASan verification:** use a temporary no-ASan host-test runner under `/tmp` (recreate it if `/tmp` is wiped) without adding committed sanitizer-bypass machinery; keep `scripts/fw_test.sh` unchanged unless a targeted test line is needed.
- **ONLINE flow implementation:** retain the current ONLINE palette `{0x07E0, 0x07FF, 0xA81F}`, use a deterministic smooth spatial/time phase with an explicit descriptor color-mode enum, and keep stack usage within `check_ui_stack.py`. Exact period/phase constants are builder choices.
- **Portal controls:** use a brightness range control with synchronized numeric display, place the three controls in a "Device & display" section, and compose the quiet-disabled state with existing busy-state form enabling so the grace input is visibly disabled when quiet mode is off while still submitting saved values.
- **JSON and migration details:** follow existing strict-jsmn error conventions and public field ordering. Define an explicit schema-3 struct/blob layout and copy existing fields, applying defaults for the three new fields; rename migration helpers away from obsolete naming where practical.
- **Header guard and LED guard:** simplify `signet_portal_request_headers_ok()` to canonical-header arguments and update tests. Keep `signet_led_set_brightness_percent()` linkable as a no-op when LED support is compiled out.
- **Active-doc cleanup:** update current API-facing specs/docs only where they describe the shipped interface (for example the API playground design's header mention); leave unrelated historical plans/specs unchanged.
