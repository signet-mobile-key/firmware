# Live setup AP with concurrent WLAN and Tailscale onboarding — design

Approved on 2026-12-31 on the user's behalf under their explicit instruction:
"Go through the design doc process and approval gate on my behalf, approve it,
and return only questions that are truly necessary to me if necessary."

## Intent

During AP setup, Signet One should use the supplied WLAN credentials as a
station while the setup SoftAP and portal remain available. This gives the
device internet access for Tailscale/Headscale onboarding while the user is
still connected to the setup AP. Saving configuration must not reboot the
whole device. The setup AP closes in place only after WLAN connectivity and
Tailscale connectivity (when enabled) are established.

## Goals

- Apply setup-portal configuration live: save to NVS, then restart the station
  task with the new configuration without rebooting.
- Run the setup SoftAP and station concurrently (APSTA) while setup is active.
- Start Tailscale while the setup AP remains up so browser-login produces an
  AuthURL and pre-authentication-key onboarding can complete.
- Keep the setup AP/portal available while Wi-Fi is connecting, Tailscale is
  connecting, login is needed, or an error is present.
- Close the setup AP and setup portal in place when the device is online:
  WLAN has an IP and either VPN is disabled or Tailscale is connected. Never
  call `esp_wifi_stop()` for this handoff; leave the station, VPN, and driver
  alive and start normal certificate/HTTPS service without rebooting.
- Preserve the setup portal security guard, normal tailnet-only portal,
  recovery, OTA, reboot, and full-NVS factory-reset behavior.
- Update portal messaging, OpenAPI, README, and automated tests/source audits
  so reboot-based wording and assumptions are removed for setup applies.
- Account for ESP32-S3 resource limits: keep ACME/certificate startup and the
  normal HTTPS portal deferred until after the setup AP closes, and reduce the
  setup HTTP server socket allowance so Tailscale has lwIP sockets available.

## Non-goals / anti-goals

- No whole-device reboot on a setup configuration save (except OTA, explicit
  reboot, factory reset, or recovery entry).
- Do not route clients of the setup AP through the ESP to the WLAN; only the
  ESP itself needs internet/Tailscale access.
- Do not change normal-portal save semantics in this change: normal saves
  still acknowledge and schedule the existing delayed reboot because boot-time
  settings such as quiet timing are read by the main application at startup.
- Do not build an unrestricted AP + HTTP + HTTPS + ACME + OTA peak. Only the
  existing staged concurrency is widened: setup AP + setup HTTP + captive DNS +
  station + Tailscale. ACME/cert and HTTPS start after the AP closes.
- Do not touch live NVS/device identity, the HTTP copy of the project,
  `.superpowers/`, `build-debug/`, or push to GitHub.
- Do not require or claim hardware validation on a physical ESP32-S3; none is
  attached to this environment.

## Current behavior (root findings)

- `signet_net_start_setup()` starts APSTA SoftAP, captive DNS, HTTP setup
  portal, and a 600 s timeout that stops everything and calls `esp_restart()`.
  It starts a station probe only for an existing browser-login configuration.
- `config_post()` in `http_portal.c` saves setup configuration to NVS, then
  schedules an 800 ms reboot for all non-login setup saves; browser-login
  setup saves synchronously stop/start the station and return `reboot:false`.
- `softap.c` owns the started Wi-Fi driver and `signet_softap_stop()` calls
  `esp_wifi_stop()`, which would kill the station too.
- `wifi_sta.c` has an APSTA coexistence path, but a VPN-connected callback while
  setup is active schedules a 3 s reboot. Certificate/ACME and HTTPS are
  intentionally gated off while setup is active.
- The station task snapshots configuration at startup and has no live reload.
- The setup HTTP server uses the HTTPD default `max_open_sockets=7`; with
  ESP-IDF's three server overhead sockets this can consume all 10 lwIP sockets.

## Resource fit (ESP32-S3, current build/config)

- Target ESP32-S3, ESP-IDF v5.5.7, 4 MB flash, 2 MB PSRAM.
- App binary currently 1,656,464 B in a 2,031,616 B OTA slot: 366.4 KiB free
  per slot; no spare partition to enlarge slots.
- Static D/IRAM leaves 120,981 B for heap after static allocation. Wi-Fi and
  lwIP buffers remain internal RAM (`CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP` is
  not set); MicroLink uses PSRAM-backed 512 KiB H2 + 512 KiB JSON buffers.
- Direct task stacks in an all-concurrent mode total roughly 107 KiB before
  Wi-Fi/lwIP/system/TLS heap, so unrestricted AP + setup HTTP + Tailscale +
  ACME + HTTPS is not credible.
- `CONFIG_LWIP_MAX_SOCKETS=10`; setup HTTPD defaults to 7 open sockets (10 with
  overhead), while HTTPS uses `max_open_sockets=3` (6 with overhead). Both
  portals concurrently would exceed the pool.
- Feasible staged mode: setup AP + setup HTTP + captive DNS + station +
  Tailscale is the same class of peak already used by the existing login-probe
  path; it becomes substantially safer if the setup HTTPD socket allowance is
  reduced and ACME/HTTPS remain deferred until AP shutdown. Flash headroom is
  sufficient for the lifecycle changes, but the build size must be rechecked.

## Approaches considered

1. **Minimal live orchestration with AP-only handoff (chosen).**
   Keep the existing softap/station modules, add a deferred apply path in
   `net_service`, make softap able to disable only the AP while leaving the
   driver/STA running, make cleanup tolerate shared ownership, and let the
   main loop close setup once the readiness predicate is true. This preserves
   existing behavior and is testable with host logic plus source audits.
2. **Full shared Wi-Fi lifecycle refactor.**
   Move netif/driver/AP/STA ownership into a new single owner module used by
   both softap and station. Cleaner long-term, but touches all recovery,
   factory-reset, OTA, and boot flows at once and adds significantly more risk
   than required here.
3. **Keep reboot-based setup apply.**
   Rejected: directly contradicts the live-apply requirement and cannot show
   Tailscale onboarding while the user stays on the setup AP.

## Selected design

### Setup session state and auto-close latch

`net_service` owns a `setup_autoclose` latch:

- Fresh/invalid configuration setup: latch true, so after configuration is
  applied and WLAN/Tailscale readiness is reached, the AP closes.
- Existing browser-login configuration entered into setup: latch true, so
  completing login closes the AP as the user expects.
- Forced/startup-failure setup with an otherwise valid existing configuration:
  latch false initially. The station still starts alongside the AP using the
  existing config to provide internet/Tailscale while setup is active, but the
  AP stays open for recovery/settings changes until the user saves a setup
  config. Saving sets the latch true.
- After a successful apply, latch becomes true; after the AP closes it clears.

`signet_net_start_setup(existing, ...)` starts the existing station whenever
`existing` is valid, not only for browser login. Any task-start error is logged
and leaves the setup AP/portal up.

### Deferred live apply

- `config_post()` keeps validation and NVS save unchanged. On the setup portal
  it no longer stops/restarts station or schedules a reboot. It calls
  `signet_net_request_config_apply()` and returns:
  - browser-login mode: `{"ok":true,"reboot":false,"login":true}`;
  - otherwise: `{"ok":true,"reboot":false}`.
- The request records a pending flag and a short not-before timestamp (~250 ms)
  so the HTTP response can be sent before networking changes. The main loop
  calls `signet_net_service_step()` every 100 ms.
- `service_step()` loads/validates the saved config from NVS, then while setup
  is active:
  1. stops any current station task (VPN/cert/HTTPS teardown, without stopping
     the shared AP/driver);
  2. applies changed setup AP SSID/password/security live only when they
     actually changed (avoid kicking AP clients on ordinary WLAN/VPN saves);
  3. starts the station task with the saved config in APSTA coexistence;
  4. sets the auto-close latch and clears sensitive config copies.
- Station task startup in setup coexistence skips the one-shot `STA_START`
  wait because the already-started driver will not emit a fresh event.
- Apply errors keep the setup AP/portal up and are logged; no fallback reboot.

### Readiness and in-place AP shutdown

- Add a pure net-logic predicate:
  `signet_net_logic_setup_ready(wifi_phase, vpn_enabled, vpn_phase)` is true
  only when Wi-Fi is `CONNECTED` and either VPN is disabled or the VPN phase is
  `CONNECTED`; connecting, needs-login, error, idle, or disconnected keep the
  AP open.
- The VPN callback no longer schedules a reboot when connected during setup;
  it only updates status. The main loop decides the transition.
- When setup is active, auto-close latched, and readiness is true:
  1. disable only the AP with `esp_wifi_set_mode(WIFI_MODE_STA)` via a new
     softap API, leaving the Wi-Fi driver and station connected;
  2. clear setup active, stop the setup HTTP portal and captive DNS, and mark
     the setup session complete (no `esp_restart()` and no `esp_wifi_stop()`);
  3. publish the mapped normal UI/network state immediately;
  4. keep the station task and VPN running. The station loop notices setup is
     no longer active, starts certificate/ACME if enabled, and starts the
     normal HTTPS portal when certificate readiness allows.
- If AP-only mode switching fails, keep setup active and retry on later service
  steps rather than stranding an active flag with a dead portal.
- Setup timeout: remove the automatic 600 s stop/restart path so the AP is not
  disabled merely by timeout. While provisioned credentials are being retried
  or corrected, the AP remains available; BOOT 8 s factory reset, explicit
  reboot, and OTA remain the recovery/exit paths. The existing Kconfig option
  is retained only for compatibility and documented as no longer closing the
  AP; unused timeout callback code is removed.
- Softap ownership: `signet_softap_disable_ap()` stops AP-only operation and
  marks AP inactive while the shared driver stays initialized. Full
  `signet_softap_stop()` performs driver stop/deinit for startup-failure and
  factory-reset cleanup even if the AP was already disabled earlier in the
  session, and must not be called on the successful setup handoff.
- Setup AP fields are applied live only if changed; changing them can briefly
  disconnect the setup client, which must reconnect with the new SSID/password.
  Station configuration changes may briefly interrupt WLAN while the shared
  radio follows the station channel; single-radio APSTA cannot avoid that.

### Resource guards

- Set the setup HTTPD `max_open_sockets` to 3 (leaving more of the 10-socket
  lwIP pool for Tailscale/control/DNS) and do not raise `CONFIG_LWIP_MAX_SOCKETS`
  in this change.
- Keep certificate/ACME and HTTPS startup gated until setup is inactive; after
  live handoff, start them from the station loop without reboot.
- Apply LED brightness live from the deferred apply step; quiet timing and
  other boot-read settings remain applied on the next reboot (documented).
- Recheck app binary size against the 2 MB OTA slot after implementation.
- Note for deployment: current image relies on PSRAM; do not treat no-PSRAM
  runtime as supported for this concurrent onboarding mode.

### Status/UI/API updates

- `/api/status` keeps `login_probe` meaning "a browser-login probe is running"
  during setup: make it true only when the station is active and the saved
  configuration is in browser-login mode. Non-login concurrent station startup
  must not cause the login panel to appear.
- Setup portal messages stop saying setup saves reboot. They say the device is
  connecting to Wi-Fi/Tailscale and the setup AP stays open until connectivity
  is ready. Login completion says Wi-Fi and Tailscale are connected and the
  setup AP is closing, not that the device is rebooting.
- Update setup AP panel help to mention live apply/disconnect behavior when AP
  settings change, and login hint to describe AP closing after connectivity.
- `openapi.json` and README document live setup apply, readiness/AP-close gate,
  no timeout teardown, setup HTTPD socket cap/staged cert/HTTPS behavior, and
  updated response examples. Normal portal reboot behavior stays documented.
- `check_portal_ui.py`, `check_api_docs.py`, and `check_net_source.py` are
  updated to enforce the new text and lifecycle invariants, including no setup
  reboot scheduling, readiness gating, AP-only disable, no `esp_wifi_stop()` on
  the setup handoff, cert startup after setup close, and setup HTTP socket cap.

### Validation and tests

- Add host logic tests for the readiness matrix: Wi-Fi states, VPN disabled,
  connecting, needs-login, error, connected; verify AP only closes on the
  ready combinations.
- Add source audits for deferred live apply, no setup reboot, no timeout
  restart, AP-only mode switch, shared-driver preservation, station/VPN stay
  alive across handoff, certificate/HTTPS startup after setup close, status
  `login_probe` semantics, and setup HTTPD `max_open_sockets = 3`.
- Update/keep existing factory-reset, OTA, boot-button, API-doc, portal UI,
  V6, and no-ASan host suites passing; run `git diff --check` and rebuild with
  ESP-IDF v5.5.7, confirming OTA-slot fit.
- Use the local host Wi-Fi environment for a non-destructive scenario check if
  feasible (virtual radios/host AP profile without disturbing existing profiles
  or relying on an attached ESP), and document clearly that firmware network
  validation on physical ESP32-S3 hardware is still required.
