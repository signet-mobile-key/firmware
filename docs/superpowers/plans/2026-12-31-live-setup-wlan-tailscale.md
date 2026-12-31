# Live Setup WLAN and Tailscale Handoff Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Apply setup-portal configuration live without rebooting, run station Wi-Fi and Tailscale alongside the setup SoftAP, and close only the AP in place once WLAN and Tailscale connectivity are ready.

**Architecture:** Keep the existing `softap`/`wifi_sta` modules and make `net_service` the lifecycle coordinator. A deferred main-loop apply restarts the station task while preserving the setup AP; a pure readiness predicate gates AP-only shutdown via `esp_wifi_set_mode(WIFI_MODE_STA)`; the station/VPN/driver stay alive and certificate/HTTPS service starts after setup becomes inactive.

**Tech Stack:** C11 / ESP-IDF v5.5.7 / FreeRTOS / esp_wifi APSTA / esp_http_server / Python source-audit tests.

**Spec:** `docs/superpowers/specs/2026-12-31-live-setup-wlan-tailscale-design.md`

## Global Constraints

- Never reboot the whole device for a setup configuration save; OTA, explicit reboot, factory reset, and recovery entry keep their existing reboot behavior.
- Keep the setup AP open while Wi-Fi is not `CONNECTED`, or while VPN is enabled and its phase is not `CONNECTED`.
- Do not call `esp_wifi_stop()` or `esp_wifi_deinit()` during successful setup AP handoff; stop only the AP with `WIFI_MODE_STA`.
- Defer ACME/certificate and HTTPS portal startup until after the setup AP is closed; setup HTTPD uses `max_open_sockets = 3`.
- Preserve the setup portal 192.168.4.1 + 192.168.4.0/24 guard, normal-portal reboot semantics, OTA, factory reset, and BOOT 3 s/8 s behavior.
- Preserve live NVS/device identity; never print secrets; no GitHub/push; leave `/workspace/esp32_firmware-http`, `.superpowers/`, and `build-debug/` untouched.
- Use the no-ASan host runner because ASan/UBSan is broken in this environment. Build with `. /root/.local/esp-idf-v5.5.7/export.sh && idf.py -B build build`.
- Do not touch existing host NetworkManager profiles or disconnect `wlan0` during local Wi-Fi checks.

## Review Focus

- Repeated/rapid setup saves while a station restart is pending must not overlap, lose the apply request, or strand setup active.
- Changing setup AP settings with a connected setup client must apply only changed fields, may briefly disconnect that client, and must not drop the station/VPN.
- VPN disabled/connecting/needs-login/error/connected matrix must keep the AP up until WLAN and (when enabled) Tailscale are actually connected.
- Factory reset/BOOT/OTA after a live setup handoff must still stop/deinit the shared Wi-Fi driver and clean setup state even though the AP is already disabled.
- Setup portal polling plus Tailscale must fit within the 10-socket lwIP pool and must not create an AP+HTTP+ACME+HTTPS peak.

---

### Task 1: Readiness predicate and host logic tests

**Files:**
- Modify: `components/signet_net/core/signet_net_logic.h`
- Modify: `components/signet_net/core/signet_net_logic.c`
- Test: `host_tests/test_net_logic.c`

**Interfaces:**
- Produces: `bool signet_net_logic_setup_ready(signet_wifi_phase_t wifi, bool vpn_enabled, signet_vpn_phase_t vpn);`

- [ ] **Step 1: Write the failing test** in `host_tests/test_net_logic.c` as `test_setup_ready_matrix()` and register it in `main()`:

```c
static void test_setup_ready_matrix(void)
{
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_IDLE, false, SIGNET_VPN_DISABLED));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTING, false, SIGNET_VPN_DISABLED));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_ERROR, false, SIGNET_VPN_DISABLED));
    CHECK(signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTED, false, SIGNET_VPN_DISABLED));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTED, false, SIGNET_VPN_CONNECTED));

    const signet_vpn_phase_t not_ready[] = {
        SIGNET_VPN_DISABLED, SIGNET_VPN_CONNECTING, SIGNET_VPN_NEEDS_LOGIN, SIGNET_VPN_ERROR
    };
    for (size_t i = 0; i < sizeof not_ready / sizeof not_ready[0]; i++)
        CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTED, true, not_ready[i]));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTING, true, SIGNET_VPN_CONNECTED));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_ERROR, true, SIGNET_VPN_CONNECTED));
    CHECK(signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTED, true, SIGNET_VPN_CONNECTED));
}
```

- [ ] **Step 2: Run tests to verify failure.** Use the no-ASan runner (`sed 's/ -fsanitize=address,undefined -fno-omit-frame-pointer//' scripts/fw_test.sh > /tmp/opencode/fw_test_noasan.sh && chmod +x /tmp/opencode/fw_test_noasan.sh`, then `bash /tmp/opencode/fw_test_noasan.sh`). Expected: compile/FAIL for missing `signet_net_logic_setup_ready`.

- [ ] **Step 3: Implement the predicate** in `signet_net_logic.h` and `signet_net_logic.c`: true only when `wifi == SIGNET_WIFI_CONNECTED && (!vpn_enabled || vpn == SIGNET_VPN_CONNECTED)`.

- [ ] **Step 4: Run the focused/full no-ASan suite.** Expected: `test_net_logic: all tests passed`.

- [ ] **Step 5: Commit.**

```bash
git add components/signet_net/core/signet_net_logic.h components/signet_net/core/signet_net_logic.c host_tests/test_net_logic.c
git commit -m "add setup readiness predicate"
```

---

### Task 2: SoftAP AP-only disable and live AP settings apply

**Files:**
- Modify: `components/signet_net/src/net_internal.h`
- Modify: `components/signet_net/src/softap.c`
- Test: `host_tests/check_net_source.py`

**Interfaces:**
- Produces:
  - `esp_err_t signet_softap_apply_ap_config(const signet_config_t *cfg);`
  - `esp_err_t signet_softap_disable_ap(void);`
  - existing `esp_err_t signet_softap_stop(void);` becomes full cleanup usable after AP-only disable.

- [ ] **Step 1: Add failing source-audit checks** in `host_tests/check_net_source.py`:
  - `softap.c` defines `signet_softap_disable_ap` and that function calls `esp_wifi_set_mode(WIFI_MODE_STA)` but not `esp_wifi_stop`/`esp_wifi_deinit`.
  - `softap.c` defines `signet_softap_apply_ap_config`, compares applied SSID/password/security before calling `esp_wifi_set_config(WIFI_IF_AP, ...)`, and does not disable AP or stop the driver.
  - `signet_softap_stop` performs driver stop/deinit cleanup once `s_wifi_ready` is true even if the AP was already disabled (`s_ap_started` false); do not use an early `if (!s_ap_started) return ESP_OK;` that skips cleanup.

- [ ] **Step 2: Run `python3 host_tests/check_net_source.py`** and verify failure on missing APIs.

- [ ] **Step 3: Implement in `net_internal.h` and `softap.c`:**
  - Track the last applied setup AP SSID/password/security fields in softap state.
  - `signet_softap_apply_ap_config(cfg)` validates AP fields, builds the same `wifi_config_t` AP config used by start, and if AP is started and any field changed calls `esp_wifi_set_config(WIFI_IF_AP, &wc)` (and updates the snapshot). Return `ESP_OK` when unchanged or AP not started; return the ESP-IDF error on failure.
  - `signet_softap_disable_ap()` stops `esp_netif_dhcps_stop(s_ap_netif)` when available, sets `WIFI_MODE_STA`, and sets `s_ap_started = false`; it must leave `s_wifi_ready`, `s_netif_ready`, netifs, and the STA connection intact. Return `ESP_OK` if already disabled.
  - `signet_softap_stop()` must stop/deinit the Wi-Fi driver whenever `s_wifi_ready` is true (even if AP was disabled), clear flags, and remain safe for startup-failure/factory-reset cleanup. Do not call it on successful live handoff.

- [ ] **Step 4: Run `python3 host_tests/check_net_source.py`.** Expected: OK.

- [ ] **Step 5: Commit.**

```bash
git add components/signet_net/src/net_internal.h components/signet_net/src/softap.c host_tests/check_net_source.py
git commit -m "add live setup AP handoff controls"
```

---

### Task 3: Deferred live apply and setup auto-close in net_service

**Files:**
- Modify: `components/signet_net/src/net_internal.h`
- Modify: `components/signet_net/src/net_service.c`
- Modify: `main/app_main.c`
- Modify: `components/signet_net/CMakeLists.txt` only if `signet_led` must be added for live brightness apply
- Test: `host_tests/check_net_source.py`

**Interfaces:**
- Produces:
  - `void signet_net_request_config_apply(void);`
  - `void signet_net_service_step(void);`
- Consumes: `signet_softap_apply_ap_config`, `signet_softap_disable_ap`, `signet_net_logic_setup_ready`, `signet_net_publish_status` (implemented in Task 4).
- Internal state: `s_apply_requested` (volatile), `s_apply_not_before_ms`, `s_setup_autoclose`, `s_setup_vpn_enabled`.

- [ ] **Step 1: Add failing source checks** in `check_net_source.py` for `net_service.c`/`app_main.c`:
  - no setup timeout callback/timer creation or timeout-triggered `esp_restart`; `signet_net_start_setup` still accepts `timeout_ms` but does not arm a teardown timer;
  - defines `signet_net_request_config_apply` and `signet_net_service_step`;
  - `app_main` calls `signet_net_service_step()` in its 100 ms loop;
  - start_setup starts station for any valid existing config (not only browser-login), sets autoclose for fresh/invalid or browser-login setup and leaves it false for forced valid non-login setup;
  - service step uses `signet_net_logic_setup_ready`, calls `signet_softap_disable_ap` only on success, calls `signet_net_publish_status` after clearing setup state, and never calls `esp_restart`/`esp_wifi_stop` on the successful handoff;
  - factory reset/stop paths remain and full `signet_softap_stop()` remains reachable for cleanup.

- [ ] **Step 2: Run `python3 host_tests/check_net_source.py`** and verify failure.

- [ ] **Step 3: Implement in `net_service.c` and `app_main.c`:**
  - Remove `s_timeout_timer`, `setup_timeout_cb`, and start/stop timer handling; retain the `timeout_ms` parameter as unused compatibility (`(void)timeout_ms`).
  - `signet_net_request_config_apply()`: set `s_apply_not_before_ms = now_ms() + 250`, then atomically/release-store `s_apply_requested = true`. Clear pending apply on `stop_setup`/factory reset.
  - `signet_net_start_setup()`: after portal starts, determine `existing_valid` via `signet_config_validate(existing, ...)`; set `s_setup_autoclose = !existing_valid || (existing->vpn_enabled && existing->vpn_auth_key[0] == '\0')`; if valid, start station regardless of login mode and set `s_setup_vpn_enabled = existing->vpn_enabled`; log errors but keep setup up. `s_active` is set before starting station.
  - `signet_net_service_step()`: if setup active and an apply is pending and due, clear pending, load+validate config from NVS, stop station, call `signet_softap_apply_ap_config(&cfg)` if changed, start station, update `s_setup_vpn_enabled`, set `s_setup_autoclose = true`, apply `signet_led_set_brightness_percent(cfg.led_brightness)` (add component dependency if needed), and log failures without rebooting. If setup active and autoclose is latched, read station status and call `signet_net_logic_setup_ready(status.wifi, s_setup_vpn_enabled, status.vpn)`; when true call `signet_softap_disable_ap()`; only if that succeeds: set `s_active=false`, clear autoclose/pending, stop setup HTTP portal and captive DNS, then call `signet_net_publish_status()`. If disable fails, leave setup active for a later retry.
  - `stop_setup()` clears active/autoclose/vpn flag/pending and keeps portal/DNS/full softap stop; factory reset path unchanged otherwise.
  - `app_main` calls `signet_net_service_step()` once per loop before/after its existing checks but never after a factory-reset/boot-request restart path.

- [ ] **Step 4: Run `python3 host_tests/check_net_source.py`.** Expected: OK (compile/build may await Task 4 symbol).

- [ ] **Step 5: Commit.**

```bash
git add components/signet_net/src/net_internal.h components/signet_net/src/net_service.c main/app_main.c host_tests/check_net_source.py components/signet_net/CMakeLists.txt
git commit -m "apply setup config live and auto-close AP on readiness"
```

---

### Task 4: Station live transitions, cert startup, and status publish

**Files:**
- Modify: `components/signet_net/src/wifi_sta.c`
- Modify: `components/signet_net/src/net_internal.h`
- Test: `host_tests/check_net_source.py`

**Interfaces:**
- Produces: `void signet_net_publish_status(void);` (public internal wrapper for the existing static `publish_status`).
- Consumes: `signet_net_setup_active()` lifecycle changes from Task 3.

- [ ] **Step 1: Add failing source checks** in `check_net_source.py`:
  - VPN connected callback while setup active does not call `signet_net_schedule_reboot`;
  - setup coexistence skips the one-shot `STA_START` wait;
  - station loop starts certificate service (`signet_cert_start(true)`) after setup becomes inactive when VPN and `web_https` are enabled;
  - `signet_net_publish_status` wrapper exists and is used for setup handoff UI/state refresh.

- [ ] **Step 2: Run `python3 host_tests/check_net_source.py`** and verify failure.

- [ ] **Step 3: Implement in `wifi_sta.c`:**
  - In VPN `CONNECTED` callback, only set phase; remove the setup reboot schedule because main loop owns AP shutdown.
  - Guard the `xEventGroupWaitBits(WIFI_BIT_START | WIFI_BIT_STOP, ...)` wait with `if (!setup_coexist)`; keep stop-bit checks before first connect where needed.
  - Add `bool cert_started` initialized from existing pre-loop condition; inside the station loop, if `!cert_started && !signet_net_setup_active() && s_cfg.vpn_enabled && s_cfg.web_https`, call `signet_cert_start(true)` and set `cert_started = true`. Keep HTTPS gating unchanged (now it can start live in normal mode).
  - Add `void signet_net_publish_status(void) { publish_status(); }` and declare it in `net_internal.h`.
  - Keep `sta_cleanup` ownership behavior so setup live apply/stop does not stop the shared driver; ensure factory-reset cleanup still reaches `signet_softap_stop` full cleanup.

- [ ] **Step 4: Run `python3 host_tests/check_net_source.py`.** Expected: OK.

- [ ] **Step 5: Commit.**

```bash
git add components/signet_net/src/wifi_sta.c components/signet_net/src/net_internal.h host_tests/check_net_source.py
git commit -m "start station cert live after setup handoff"
```

---

### Task 5: HTTP portal live responses, login probe status, and socket cap

**Files:**
- Modify: `components/signet_net/src/http_portal.c`
- Test: `host_tests/check_net_source.py`

**Interfaces:**
- Consumes: `signet_net_request_config_apply()` from Task 3.
- Produces: setup config response `{"ok":true,"reboot":false}` / `{"ok":true,"reboot":false,"login":true}`; setup HTTP portal `max_open_sockets = 3`.

- [ ] **Step 1: Add failing source checks** in `check_net_source.py`:
  - `signet_http_portal_start` sets `cfg.max_open_sockets = 3` (HTTPS portal keeps its existing 3);
  - setup `config_post` calls `signet_net_request_config_apply` and returns `reboot:false` (and `login:true` for login mode), with no `signet_net_schedule_reboot`, `signet_net_stop_station`, or `signet_net_start_station` in the setup branch; normal-portal `reboot:true`/setup_login behavior remains;
  - `status_get` computes `login_probe` only for setup portal, station active, and saved config with VPN enabled and empty auth key; no raw secret in status.

- [ ] **Step 2: Run `python3 host_tests/check_net_source.py`** and verify failure.

- [ ] **Step 3: Implement in `http_portal.c`:**
  - Set `cfg.max_open_sockets = 3` in `signet_http_portal_start`.
  - In `config_post`, keep validation/NVS save and normal branch unchanged. In setup branch compute `login_mode`; send the live JSON response first, then call `signet_net_request_config_apply()` and return the response result. Do not stop/start station synchronously and do not schedule reboot/fallback reboot.
  - In `status_get`, compute `bool setup = !is_normal_request(req);` before probe; `bool probe = setup && signet_net_station_active() && s_base.vpn_enabled && s_base.vpn_auth_key[0] == '\0';`.

- [ ] **Step 4: Run `python3 host_tests/check_net_source.py`.** Expected: OK.

- [ ] **Step 5: Commit.**

```bash
git add components/signet_net/src/http_portal.c host_tests/check_net_source.py
git commit -m "return live setup config apply responses"
```

---

### Task 6: Portal UI, OpenAPI, README, and documentation audits

**Files:**
- Modify: `components/signet_web/assets/portal.js`
- Modify: `components/signet_web/assets/index.html`
- Modify: `components/signet_web/assets/openapi.json`
- Modify: `README.md`
- Modify: `host_tests/check_portal_ui.py`
- Modify: `host_tests/check_api_docs.py` if required by updated examples/terms

**Interfaces:**
- Consumes: setup config response shape + status login_probe semantics from Task 5; readiness/AP-close/no-timeout behavior from Tasks 1–4.

- [ ] **Step 1: Add failing UI/doc audit checks** first:
  - `check_portal_ui.py`: setup save path must not say it is rebooting/closing immediately; it must mention setup AP staying open until Wi-Fi/Tailscale connectivity; login completion must mention closing the setup AP and normal mode, not rebooting; poll error must not claim setup AP closure means reboot; setup AP panel/hint must mention live apply and possible brief client disconnect; login hint must say AP closes after Wi-Fi and Tailscale connect.
  - `check_api_docs.py`/OpenAPI checks: setup POST response examples include `{ok:true,reboot:false}` and login variant `{ok:true,reboot:false,login:true}`; setup description must state live apply/no reboot and AP close gating; normal reboot semantics stay documented.

- [ ] **Step 2: Run `python3 host_tests/check_portal_ui.py` and `python3 host_tests/check_api_docs.py`** and verify failure on old text/docs.

- [ ] **Step 3: Update `portal.js`:**
  - For `data.login`: say saving connects Wi-Fi and requests a login link; setup AP stays open until Wi-Fi and Tailscale are connected.
  - For setup non-login save: say saved/connecting to Wi-Fi (and Tailscale when enabled); setup AP stays open until Wi-Fi (and Tailscale) are connected. Keep normal-mode `rebooting` messaging and normal `setup_login` messaging.
  - Login completion message: `Login complete. Wi-Fi and Tailscale are connected; Signet One is closing the setup access point and switching to normal mode.`
  - Poll failure message: waiting for device; setup access point closes after Wi-Fi and Tailscale connect; reconnect to Wi-Fi if it closed.
- [ ] **Step 4: Update `index.html`:**
  - Login hint: Signet One closes the setup access point and switches to normal mode when Wi-Fi and Tailscale are connected; open AuthURL on an internet-connected device (AP clients may have no internet route).
  - Setup AP panel hint: applying AP settings takes effect live without rebooting the device and may briefly disconnect setup clients so they reconnect with the new SSID/password.
- [ ] **Step 5: Update `openapi.json` and `README.md`:**
  - Setup config POST: live apply via deferred main-loop step, no reboot, `reboot:false` examples, login variant `login:true`; setup AP stays open until WLAN connected and (VPN disabled or Tailscale connected); timeout no longer tears down/reboots setup; cert/HTTPS deferred until AP closes; setup HTTPD max 3 open sockets; station starts with existing valid config during forced/recovery setup; AP settings applied live only if changed; normal portal saves still schedule delayed reboot; quiet/hostname boot-read settings apply next reboot.
  - README provisioning section updated for BOOT 8 s reset, no setup timeout restart, 60 s recovery suppression while setup active, PSRAM/staged resource note, and local hardware limitation if relevant.
- [ ] **Step 6: Update `check_api_docs.py` required guide terms if new docs introduce required phrases; run both Python checks.** Expected: OK.
- [ ] **Step 7: Commit.**

```bash
git add components/signet_web/assets/portal.js components/signet_web/assets/index.html components/signet_web/assets/openapi.json README.md host_tests/check_portal_ui.py host_tests/check_api_docs.py
git commit -m "document live setup WLAN and Tailscale handoff"
```

---

### Task 7: Full verification, build/resource check, and local Wi-Fi scenario check

**Files:** no product edits unless verification finds a bug; update tests/docs as needed and commit any fix separately.

**Interfaces:** consumes all prior tasks.

- [ ] **Step 1: Run full no-ASan host suite** (`bash /tmp/opencode/fw_test_noasan.sh`) and Python audits `python3 host_tests/check_net_source.py`, `check_portal_ui.py`, `check_api_docs.py`, `check_v6_source.py`, `tools/gen_glyphs.py --check`; fix failures and rerun.
- [ ] **Step 2: Run `git diff --check`.** Expected: clean.
- [ ] **Step 3: Build with ESP-IDF v5.5.7** (`. /root/.local/esp-idf-v5.5.7/export.sh && idf.py -B build build`). Expected: successful `build/signet_one.bin`; record size and confirm it remains below the 2,031,616 B OTA slot and at least ~300 KiB headroom.
- [ ] **Step 4: Local Wi-Fi scenario check without disturbing `wlan0`/profiles:** verify `wlan0` AP+STA same-channel capability with `iw list`/`nmcli`; optionally use `mac80211_hwsim` virtual radios (load module, separate names) with hostapd/wpa_supplicant if available to validate APSTA association + stopping only AP keeps STA associated. Do not modify existing NetworkManager profiles or disconnect `wlan0`; if virtual-radio test tools are unavailable, record the capability output and hardware limitation.
- [ ] **Step 5: Commit any verification fix; final `git status`/log check.** Do not push. Report resource numbers, test commands/results, local Wi-Fi scenario limitation (no physical ESP attached), and any truly necessary questions (expected none).
