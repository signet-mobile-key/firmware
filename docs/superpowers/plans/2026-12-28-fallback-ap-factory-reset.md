# Fallback AP Settings and Factory Reset Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add configurable setup-AP SSID/password/security and full-NVS factory reset with physical reset from setup mode and tailnet-only software reset from the normal portal.

**Architecture:** Bump the portable config schema to 5 with AP fields and an explicit schema-4→5 NVS migration. Apply the config in the ESP-IDF SoftAP layer, extend portable BOOT-hold logic for the setup-active 8-second reset gesture, defer full NVS erase to the main loop, and expose a tailnet-only normal-portal reset endpoint plus setup/normal UI behavior. OpenAPI/checkers/tests document and audit the same interfaces.

**Tech Stack:** C (portable config/logic cores with host tests), ESP-IDF v5.5.7 SoftAP/HTTP/NVS, embedded HTML/CSS/JS portal, Python source/API checkers.

**Spec:** `docs/superpowers/specs/2026-12-28-fallback-ap-factory-reset-design.md`

## Global Constraints

- No open setup AP mode; supported values are exactly `wpa2-psk`, `wpa2-wpa3-psk`, `wpa3-psk`; defaults are auto `SIGNET-ONE-XXXX`, password `signetone-setup`, security `wpa2-psk`.
- Never expose AP, Wi-Fi, VPN, certificate, or other secrets in public JSON, UI, logs, docs, tests, or errors; public AP output is limited to configured SSID (empty = auto), security, and `has_setup_ap_password`.
- Schema version 5; migration from schema 4 must preserve all existing fields and never erase NVS automatically. Live schema-4 settings/identity must survive OTA.
- Factory reset is a full `nvs_flash_erase()` after response delivery, then reboot; no partial namespace-only reset. Do not touch eFuse.
- Setup portal must not register or expose a factory-reset endpoint/button. Physical 8-second BOOT hold only while setup is active; 3-second hold while inactive still enters setup.
- Normal software reset requires normal HTTPS portal + tailnet peer (`tailnet_peer_allowed`) even when `web_tailnet_only=false`, canonical `X-Signet-Request: 1`, JSON content type, and exact `{"confirm":"factory-reset"}` body.
- Work in `/workspace/esp32_firmware` on `main`; do not push or modify GitHub; leave `/workspace/esp32_firmware-http`, `.superpowers/`, and `build-debug/` untouched. Preserve existing `/workspace/TASKS.md` edits.
- Use the no-ASan host runner `/tmp/opencode/fw_test_noasan.sh`; stock ASan is broken on this Pi/container. Build with ESP-IDF v5.5.7 `. /root/.local/esp-idf-v5.5.7/export.sh && idf.py -B build build`.

## Review Focus

- A schema-4 device upgrades without losing settings/certificate identity and gets AP defaults.
- AP password never appears in public output/logs and blank updates preserve it; open/invalid modes cannot be configured.
- BOOT 3-second setup entry and 8-second setup-active reset cannot accidentally cross-trigger; release/wrap behavior is safe.
- Non-tailnet normal portal clients are denied factory reset even when tailnet-only web mode is off; setup portal cannot invoke software reset.
- Reset response reaches the client before full NVS erase, and the wipe covers every NVS namespace before reboot.

---

### Task 1: Schema-5 AP config, JSON, and schema-4 migration

**Files:**
- Modify: `components/signet_config/include/signet_config.h`
- Modify: `components/signet_config/src/signet_config.c`
- Modify: `components/signet_config/src/signet_config_json.c`
- Modify: `components/signet_config/port/signet_config_nvs.c`
- Modify: `host_tests/test_config.c`
- Modify: `host_tests/test_config_nvs.c`

**Interfaces:**
- Produces: `#define SIGNET_CFG_SCHEMA_VERSION 5`, `#define SIGNET_SETUP_AP_DEFAULT_PASSPHRASE "signetone-setup"`, AP SSID/password buffers sized with existing SSID/password limits, `typedef enum { SIGNET_AP_SECURITY_WPA2_PSK = 0, SIGNET_AP_SECURITY_WPA2_WPA3_PSK, SIGNET_AP_SECURITY_WPA3_PSK } signet_ap_security_t;`, fields `char setup_ap_ssid[SIGNET_WIFI_SSID_MAX + 1]`, `char setup_ap_password[SIGNET_WIFI_PASS_MAX + 1]`, `uint8_t setup_ap_security`, helpers `const char *signet_ap_security_name(uint8_t security)` and `bool signet_ap_security_parse(const char *name, uint8_t *out)`.

- [ ] **Step 1: Add failing config tests** in `host_tests/test_config.c`: defaults have empty `setup_ap_ssid`, `signetone-setup` password, WPA2 security; validation accepts printable 1–32-char custom SSID or empty and printable 8–63-char password and rejects `open`, >32 SSID, short/long/non-printable password; JSON accepts `schema_version: 5`, `setup_ap_ssid`, `setup_ap_security`, blank-keeps-existing and replacement `setup_ap_password`, rejects unsupported/open security and schema 4; public JSON includes `setup_ap_ssid`, `setup_ap_security`, `has_setup_ap_password` and never contains the password.
- [ ] **Step 2: Add failing migration tests** in `host_tests/test_config_nvs.c`: define an exact schema-4 blob snapshot, store one with non-default schema-4 values (including `led_brightness=1`, `quiet_enabled=true`, `quiet_grace_seconds=60`), load, assert schema 5 and all prior fields preserved plus AP defaults; update existing schema expectations/future-schema corruption case to schema 6; assert corrupt/future blobs still fail without erase.
- [ ] **Step 3: Run host tests and confirm new assertions fail** (`test_config` and `test_config_nvs` via the no-ASan runner or direct host builds).
- [ ] **Step 4: Implement schema-5 model/defaults/validation/helpers** in `signet_config.h/.c`.
- [ ] **Step 5: Implement strict JSON apply/public output** in `signet_config_json.c` (only schema `5`; reject invalid AP security/password/SSID; write-only password with blank preserve; never emit password).
- [ ] **Step 6: Implement schema-4→5 NVS migration** in `signet_config_nvs.c` using an explicit schema-4 snapshot struct, defaults for new AP fields, validation, and saved migrated blob without erase.
- [ ] **Step 7: Run config/NVS tests and confirm PASS**; commit Task 1 changes.

### Task 2: Apply configured SSID/security/password to SoftAP

**Files:**
- Modify: `components/signet_net/src/softap.c`
- Modify: `components/signet_net/core/signet_net_logic.h`
- Modify: `components/signet_net/core/signet_net_logic.c`
- Modify: `host_tests/test_net_logic.c`
- Modify: `host_tests/check_net_source.py` (if needed for source audit)

**Interfaces:**
- Consumes: schema-5 `signet_config_t` AP fields and `SIGNET_WIFI_SSID_MAX`.
- Produces: portable `void signet_net_resolve_setup_ssid(const uint8_t mac[6], const char *custom_ssid, char out[SIGNET_WIFI_SSID_MAX + 1]);` (empty/NULL custom → MAC `SIGNET-ONE-%02X%02X`, otherwise copy custom; include `signet_config.h` for the size constant).

- [ ] **Step 1: Add failing logic tests** in `host_tests/test_net_logic.c`: empty/NULL custom SSID yields MAC-based `SIGNET-ONE-XXXX`; custom 32-char SSID is copied and truncated safely at destination capacity; existing 3-second setup tests remain passing after refactor.
- [ ] **Step 2: Run `test_net_logic` and confirm new test fails.**
- [ ] **Step 3: Implement `signet_net_resolve_setup_ssid`** in portable `signet_net_logic.c` using bounded copy/formatting.
- [ ] **Step 4: Wire `softap.c` to config**: replace hardcoded passphrase and `char s_ssid[20]`; if `existing` validates or AP fields are valid, use its SSID/password/security; otherwise use schema defaults (`signet_config_defaults`); resolve custom vs auto SSID into `SIGNET_WIFI_SSID_MAX + 1`; defend with 8–63 printable password validation. Map WPA2 → `WIFI_AUTH_WPA2_PSK`, transitional → `WIFI_AUTH_WPA2_WPA3_PSK`, WPA3 → `WIFI_AUTH_WPA3_PSK`; set PMF `capable=true` and `required=true` for transitional/WPA3 (`required=false` for WPA2).
- [ ] **Step 5: Extend `check_net_source.py`/`check_settings_source.py`** to assert SoftAP uses config fields, all three modes, and PMF requirements; keep Kconfig default/documentation consistent with `signetone-setup` if checked.
- [ ] **Step 6: Run net logic and source checks; confirm PASS**; commit Task 2 changes.

### Task 3: 8-second setup BOOT reset and deferred full-NVS factory reset

**Files:**
- Modify: `components/signet_net/core/signet_net_logic.h`
- Modify: `components/signet_net/core/signet_net_logic.c`
- Modify: `components/signet_net/include/signet_net.h`
- Modify: `components/signet_net/src/net_service.c`
- Modify: `main/app_main.c`
- Modify: `host_tests/test_net_logic.c`
- Modify: `host_tests/check_net_source.py` (if needed)

**Interfaces:**
- Consumes: existing `signet_boot_button_t`, 3-second setup entry, `signet_net_schedule_reboot`.
- Produces: `bool signet_boot_button_update_hold(signet_boot_button_t *b, uint32_t now_ms, bool pressed, uint32_t hold_ms);` with existing `signet_boot_button_update` delegating to 3000 ms; constants `#define SIGNET_BOOT_SETUP_HOLD_MS 3000u` and `#define SIGNET_BOOT_RESET_HOLD_MS 8000u`; net APIs `void signet_net_request_factory_reset(void)`, `bool signet_net_factory_reset_requested(void)`, `void signet_net_clear_factory_reset_request(void)`, `void signet_net_schedule_factory_reset(uint32_t delay_ms)`, `void signet_net_perform_factory_reset(void)`.

- [ ] **Step 1: Add failing timing tests** in `host_tests/test_net_logic.c`: 8000 ms threshold fires once (not at 7999), release resets, and 3000 ms behavior remains unchanged, including tick-wrap safety.
- [ ] **Step 2: Run `test_net_logic` and confirm new tests fail.**
- [ ] **Step 3: Implement threshold helper/wrappers** in `signet_net_logic.h/.c` and update existing `signet_boot_button_update`.
- [ ] **Step 4: Implement boot-watch mode logic** in `net_service.c`: local button state resets when setup-active state changes; inactive uses 3 s → `signet_boot_request_setup()`; active uses 8 s → `signet_net_request_factory_reset()` (never requests setup/re-entry while active).
- [ ] **Step 5: Implement deferred reset** in `net_service.c` and consume it in `app_main.c`: schedule timer only posts request; main loop checks factory-reset request before setup request, clears it, calls `signet_net_perform_factory_reset()` which stops setup/station/portals, calls `nvs_flash_erase()`, waits briefly, and `esp_restart()`. Ensure no NVS save occurs after erase.
- [ ] **Step 6: Extend source audit** to verify full-partition `nvs_flash_erase()` (not namespace-only reset), 3 s/8 s thresholds tied to active mode, and main-loop consumption.
- [ ] **Step 7: Run net logic/source checks and confirm PASS**; commit Task 3 changes.

### Task 4: Normal-portal factory-reset endpoint and API docs

**Files:**
- Modify: `components/signet_net/src/http_portal.c`
- Modify: `components/signet_web/assets/openapi.json`
- Modify: `components/signet_web/assets/api.html` / `api.js` only if endpoint presentation/guide requires it
- Modify: `host_tests/check_api_docs.py`
- Modify: `host_tests/check_net_source.py` (if route/guard audit belongs there)

**Interfaces:**
- Consumes: `guard_request`, `require_post_protection`, `is_normal_request`, `tailnet_peer_allowed`, `signet_net_schedule_factory_reset`, schema-5 public config fields.
- Produces: normal-only route `POST /api/factory-reset`; success JSON `{"ok":true,"factory_reset":true,"reboot":true}`; updated OpenAPI paths/schemas/guide with schema version 5 and AP public/write fields.

- [ ] **Step 1: Update API-doc checker tests first** (`check_api_docs.py`) to require schema version 5, AP fields/public flag, `POST /api/factory-reset` operation with setup/normal availability wording, canonical header, tailnet-only restriction, exact confirmation body, and guide terms; run checker and confirm it fails against current docs/code.
- [ ] **Step 2: Implement `factory_reset_post`** in `http_portal.c`: reject if setup request, reject if `!tailnet_peer_allowed(httpd_req_to_sockfd(req))` with 403 even when `web_tailnet_only=false`, use `guard_request` + `require_post_protection`, reject busy operations, read body and require exact `{"confirm":"factory-reset"}` (no trailing/extra bytes), send success, then `signet_net_schedule_factory_reset(500)`. Register route only as normal-only before `/api/*`.
- [ ] **Step 3: Update OpenAPI schema to 5** with `setup_ap_ssid`, `setup_ap_security` enum, `has_setup_ap_password` public field, write-only `setup_ap_password` in update schema/examples, guide text that password is write-only/blank preserves and no open mode; document factory-reset endpoint and result schema with setup portal unavailable/physical BOOT recovery and normal-portal tailnet requirement.
- [ ] **Step 4: Extend route/security source audit** to assert reset route is normal-only, tailnet check is independent of `web_tailnet_only`, body confirmation is exact, and response schedules deferred reset rather than erasing in handler.
- [ ] **Step 5: Run API-doc and net/source checks; confirm PASS**; commit Task 4 changes.

### Task 5: Portal UI settings/reset UX, remaining audits, full verification

**Files:**
- Modify: `components/signet_web/assets/index.html`
- Modify: `components/signet_web/assets/portal.js`
- Modify: `components/signet_web/assets/portal.css` only if needed for existing classes
- Modify: `host_tests/check_portal_ui.py`
- Modify: `host_tests/check_settings_source.py` / `host_tests/check_api_docs.py` as needed
- Modify: `README.md` or API guide text only where schema/setup defaults are documented

**Interfaces:**
- Consumes: `GET/POST /api/config` schema-5 fields and normal-only `POST /api/factory-reset`.
- Produces: portal ids `setup_ap_ssid`, `setup_ap_security`, `setup_ap_password`, normal-only reset action (e.g. `factory-reset`), setup-only BOOT-hold instruction; no setup reset request path.

- [ ] **Step 1: Extend `check_portal_ui.py`** to require fallback AP labels/section/fields/security options, write-only password handling using `has_setup_ap_password`, safe DOM/textContent patterns, normal-mode-only reset button/confirmation posting `/api/factory-reset`, and setup-mode 8-second BOOT instruction with no software reset button; run checker and confirm it fails.
- [ ] **Step 2: Update `index.html`** with a light-styled fallback AP section (custom SSID optional auto hint, security select with WPA2/transitional/WPA3, password input with blank-keeps-existing hint) and reset section (normal-only confirmed button; setup-only physical 8-second BOOT-hold explanation; update setup notice to mention configurable setup AP/password status without exposing secrets).
- [ ] **Step 3: Update `portal.js`** to populate/submit AP fields, preserve password when blank, validate allowed values/client rules, toggle reset visibility by `normalMode`, confirm reset strongly before POSTing `{"confirm":"factory-reset"}` to `/api/factory-reset`, and show rebooting state; ensure setup mode never invokes reset endpoint.
- [ ] **Step 4: Update README/OpenAPI guide/source wording** for schema 5, AP settings/defaults, reset behavior, and any hardcoded schema references/wording in `check_settings_source.py`/`check_api_docs.py`.
- [ ] **Step 5: Run full no-ASan host suite** (`/tmp/opencode/fw_test_noasan.sh` plus `python3 host_tests/check_v6_source.py` if not included), fixing all failures and preserving existing tests.
- [ ] **Step 6: Build firmware** (`idf.py -B build build`) and verify compile/link; do not deploy/OTA or erase live NVS unless explicitly requested. Check `git status` preserves `.superpowers/`, `build-debug/`, `/workspace/esp32_firmware-http`, and existing TASKS edits.
- [ ] **Step 7: Commit Task 5 changes locally** (no push).
