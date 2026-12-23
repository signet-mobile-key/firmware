# Battery Quiet Mode Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make MIRA ONE go quiet (display off, station/portal/VPN stopped, USB polling kept) when no YubiKey and no web/OTA/agent activity is present, and wake on YubiKey attach without hardware changes.

**Architecture:** A pure portable state machine (`mira_quiet_logic`) decides SLEEP/WAKE from grace timing and inputs. `mira_net` exposes accepted portal activity and busy state, `mira_ui` adds renderer-owned display blank/wake, `mira_agent` starts USB HID polling at boot, and `app_main` ties them together while preserving OTA confirmation and BOOT recovery.

**Tech Stack:** ESP-IDF v5.5.7 C (ESP32-S3), portable C11 host tests under ASan/UBSan, Kconfig.

**Spec:** `docs/superpowers/specs/2026-12-23-battery-quiet-mode-design.md`

## Global Constraints

- Quiet mode is not deep sleep; do not add `esp_sleep_*`, VBUS-sense assumptions, or hardware-mod requirements.
- ESP32-S3/current wiring has no USB wake from sleep; keep USB host task polling while quiet.
- `components/mira_net/core/*` and other core modules must stay ESP-IDF-free so host tests compile them.
- Host tests compile with `-std=c11 -Wall -Wextra -Werror` under ASan/UBSan via `make fw-test`.
- Do not stop SoftAP/setup mode; setup active always blocks quiet mode.
- Busy OTA/agent operations must not be interrupted by quiet mode.
- Preserve existing NVS namespaces, boot UI ownership, OTA health confirmation and BOOT 3 s setup recovery behavior.
- Never print or commit Wi-Fi/auth secrets, Headscale keys, ACME keys, YubiKey PINs, or private keys.
- Existing untracked `docs/superpowers/plans/2026-12-23-ui-and-ota.md` is pre-existing user work and must be left untouched.
- Hardware/tailnet verification is not available in this container; reports must state that honestly rather than claiming runtime verification.

## Review Focus

- A 32-bit millisecond clock wrap during the grace interval must still sleep after the correct elapsed time, not immediately or never.
- Portal activity arriving near the grace boundary or during OTA/agent work must reset grace and must never interrupt an in-flight operation.
- Repeated YubiKey plug/unplug cycles must emit exactly one WAKE on attach, reset grace after unplug, and never double-start the station.
- Display disable/resume while the 33 ms renderer is active must drain queued DMA transfers, avoid `vTaskDelayUntil` catch-up bursts, and preserve queued UI state requests.
- Setup mode and BOOT setup requests must keep working when otherwise quiet, without stopping the SoftAP/portal or losing the persistent setup flag.

---

### Task 1: Portable quiet-mode state machine

**Files:**
- Create: `components/mira_net/core/mira_quiet_logic.h`
- Create: `components/mira_net/core/mira_quiet_logic.c`
- Create: `host_tests/test_quiet_logic.c`
- Modify: `components/mira_net/CMakeLists.txt` (add `core/mira_quiet_logic.c` to SRCS)

**Interfaces:**
- Consumes: nothing (pure C, no ESP-IDF headers).
- Produces: `mira_quiet_state_t`, `mira_quiet_action_t`,
  `void mira_quiet_init(mira_quiet_state_t *st, uint32_t now_ms)`,
  `void mira_quiet_touch(mira_quiet_state_t *st, uint32_t now_ms)`,
  `mira_quiet_action_t mira_quiet_step(mira_quiet_state_t *st, uint32_t now_ms, uint32_t grace_ms, bool usb_present, bool portal_busy, bool setup_active)`,
  `bool mira_quiet_is_quiet(const mira_quiet_state_t *st)`.

- [ ] **Step 1: Write the failing host test**

Create `host_tests/test_quiet_logic.c` using the existing `host_tests/test_*.c` assertion style. Cover at least:
- `mira_quiet_init(&st, 1000)` is awake; stepping at `60999` with grace `60000` and all inputs false returns `NONE`; stepping at `61000` returns `SLEEP` and `mira_quiet_is_quiet(&st)` is true; stepping again returns `NONE`.
- `mira_quiet_touch(&st, 5000)` postpones sleep until `65000`.
- `usb_present`, `portal_busy`, and `setup_active` each keep an awake state awake and reset grace (test after a long idle interval).
- A quiet state stays quiet with all inputs false; with `usb_present == true` it returns `WAKE`, leaves quiet, and a next step at `now` does not return `WAKE` again; unplugged after wake sleeps only after a full grace interval.
- Wrap test: init at `0xFFFFFF00u`, step at `0x00000100u` with grace `500` sleeps (elapsed 512), while grace `513` does not.
- `grace_ms == 0` disables sleep even after huge elapsed; `mira_quiet_touch(NULL, ...)`, `mira_quiet_step(NULL, ...)`, `mira_quiet_is_quiet(NULL)` do not crash.

- [ ] **Step 2: Run test to verify it fails**

Run: `make fw-test`
Expected: FAIL because `mira_quiet_logic.h`/symbols do not exist yet.

- [ ] **Step 3: Implement header and state machine**

Create `mira_quiet_logic.h` with the exact types/signatures above (include guard, `<stdbool.h>`, `<stdint.h>`). Implement `.c`:
- `init`/`touch` guard null pointers; init sets `quiet=false` and `last_active_ms=now_ms`; touch only updates timestamp.
- `step` null-safe; `grace_ms == 0` returns `NONE`; when quiet only `usb_present` causes `quiet=false`, `last_active_ms=now_ms`, return `WAKE`; when awake reset `last_active_ms=now_ms` and return `NONE` while any of `usb_present || portal_busy || setup_active`; otherwise use `(uint32_t)(now_ms - st->last_active_ms) >= grace_ms` to set quiet and return `SLEEP`.
- Add `core/mira_quiet_logic.c` to `components/mira_net/CMakeLists.txt` SRCS.

- [ ] **Step 4: Run tests to verify pass**

Run: `make fw-test`
Expected: all host tests pass including `test_quiet_logic`.

- [ ] **Step 5: Commit**

```bash
git add components/mira_net/core/mira_quiet_logic.h components/mira_net/core/mira_quiet_logic.c components/mira_net/CMakeLists.txt host_tests/test_quiet_logic.c
git commit -m "feat(quiet): add portable quiet-mode state machine"
```

---

### Task 2: Portal activity timestamp and busy state exposure

**Files:**
- Modify: `components/mira_net/include/mira_net.h`
- Modify: `components/mira_net/src/http_portal.c`
- Modify: `components/mira_net/core/mira_portal_busy.c` (and `.h` only if needed)

**Interfaces:**
- Consumes: existing `mira_portal_busy_*` core API and `guard_request()` in `http_portal.c`.
- Produces:
  - `uint32_t mira_net_portal_last_activity_ms(void);`
  - `bool mira_net_portal_busy(void);`

- [ ] **Step 1: Add activity and busy APIs**

In `http_portal.c`, maintain a file-scope monotonic `uint32_t s_last_activity_ms` updated via GCC atomic store to `(uint32_t)(esp_timer_get_time() / 1000)` when `guard_request()` accepts a request (after all auth/tailnet checks pass, before returning true). Export `mira_net_portal_last_activity_ms()` using an atomic load. Include `esp_timer.h` if not already included. Implement `mira_net_portal_busy()` as `mira_portal_busy_active() != MIRA_PORTAL_OP_NONE` (public declarations in `mira_net.h`).

- [ ] **Step 2: Make busy guard cross-task safe**

Update `components/mira_net/core/mira_portal_busy.c` to use GCC `__atomic` builtins for the active operation state while preserving existing `begin`/`end`/`active` semantics and existing host test expectations (a second begin while active fails; end clears the active operation safely). Keep headers/exports unchanged unless required.

- [ ] **Step 3: Build and run tests**

Run: `make fw-test && make fw-build`
Expected: host tests (including `test_portal_busy`) pass and firmware builds.

- [ ] **Step 4: Commit**

```bash
git add components/mira_net/include/mira_net.h components/mira_net/src/http_portal.c components/mira_net/core/mira_portal_busy.c components/mira_net/core/mira_portal_busy.h
git commit -m "feat(quiet): expose portal activity and busy state"
```

---

### Task 3: Display enable/disable API and renderer suspend

**Files:**
- Modify: `components/mira_ui/include/mira_ui.h`
- Modify: `components/mira_ui/port/mira_ui_internal.h`
- Modify: `components/mira_ui/port/mira_ui_api.c`
- Modify: `components/mira_ui/port/mira_ui_esp.c`
- Modify: `host_tests/stubs/mira_ui_port_stub.c`

**Interfaces:**
- Consumes: existing `mira_ui_esp_start_task()` port pattern.
- Produces:
  - Public `void mira_ui_set_display_enabled(bool enabled);`
  - Internal port hook `void mira_ui_esp_set_display_enabled(bool enabled);`

- [ ] **Step 1: Add public API and stub**

Declare `void mira_ui_set_display_enabled(bool enabled);` in `mira_ui.h`; declare `void mira_ui_esp_set_display_enabled(bool enabled);` in `mira_ui_internal.h`; implement the public function in `mira_ui_api.c` by forwarding to the port hook. Add a no-op hook implementation in `host_tests/stubs/mira_ui_port_stub.c` so host tests link.

- [ ] **Step 2: Implement renderer-owned display blank/wake**

In `mira_ui_esp.c`, add an atomic desired-display flag (default enabled) written by `mira_ui_esp_set_display_enabled()`. In `render_task`, at the top of each loop:
- read the desired flag;
- when disabled and currently lit, ensure any in-flight/queued strip DMA transfers have completed, call `esp_lcd_panel_disp_on_off(s_panel, false)`, optionally call `esp_lcd_panel_disp_sleep(s_panel, true)` ignoring `ESP_ERR_NOT_SUPPORTED`, mark dark, delay ~50 ms, reset the loop wake tick, and continue without applying requests or stepping/rendering;
- when enabled and currently dark, call `esp_lcd_panel_disp_sleep(s_panel, false)` (ignore `ESP_ERR_NOT_SUPPORTED`), then `esp_lcd_panel_disp_on_off(s_panel, true)`, mark lit, reset the wake tick (`xTaskGetTickCount()`), and continue so the next iteration paints a fresh frame;
- never call panel APIs from the caller task; the render task remains the sole panel/DMA writer;
- init starts lit after the existing panel-on call.

- [ ] **Step 3: Build and run tests**

Run: `make fw-test && make fw-build`
Expected: host tests pass and firmware builds with no warnings/errors.

- [ ] **Step 4: Commit**

```bash
git add components/mira_ui/include/mira_ui.h components/mira_ui/port/mira_ui_internal.h components/mira_ui/port/mira_ui_api.c components/mira_ui/port/mira_ui_esp.c host_tests/stubs/mira_ui_port_stub.c
git commit -m "feat(ui): add renderer-owned display suspend and resume"
```

---

### Task 4: Boot-time agent USB HID initialization

**Files:**
- Modify: `components/mira_agent/src/mira_agent.c`
- Modify: `main/app_main.c`

**Interfaces:**
- Consumes: existing `mira_usb_hid_init()`, `mira_usb_hid_present()`, session HID binding in `mira_agent.c`.
- Produces: `mira_agent_init()` starts HID polling at boot so `mira_agent_present()` works before the first HTTP request; `app_main()` calls `mira_agent_init()`.

- [ ] **Step 1: Initialize HID in `mira_agent_init()`**

In `mira_agent.c`, make first-time `mira_agent_init()` call `mira_usb_hid_init()`; on success bind the session HID ops/context and set the existing HID-ready flag so `mira_agent_handle_http_request()` does not reinitialize it. On failure log a warning and leave the existing lazy retry path intact. Keep init idempotent and do not change the agent protocol/UI overlay behavior.

- [ ] **Step 2: Call from `app_main()`**

Call `mira_agent_init()` once during boot (after NVS/UI/network startup, before the main loop), logging a failure. Keep existing boot behavior intact.

- [ ] **Step 3: Build and run tests**

Run: `make fw-test && make fw-build`
Expected: host tests pass and firmware builds.

- [ ] **Step 4: Commit**

```bash
git add components/mira_agent/src/mira_agent.c main/app_main.c
git commit -m "feat(agent): start USB HID presence polling at boot"
```

---

### Task 5: Main quiet-mode integration, Kconfig and firmware docs

**Files:**
- Modify: `components/mira_net/Kconfig`
- Modify: `main/app_main.c`
- Modify: `README.md`

**Interfaces:**
- Consumes: Task 1 `mira_quiet_*` API, Task 2 `mira_net_portal_last_activity_ms()` / `mira_net_portal_busy()`, Task 3 `mira_ui_set_display_enabled()`, Task 4 boot `mira_agent_init()`.
- Produces: runtime quiet/wake loop and `CONFIG_MIRA_QUIET_GRACE_MS` (int, default `60000`, `0` disables quiet mode).

- [ ] **Step 1: Add Kconfig option**

Add `config MIRA_QUIET_GRACE_MS` to `components/mira_net/Kconfig` with default `60000` and help text explaining quiet mode sleeps after this many milliseconds with no attached YubiKey, portal activity, or OTA/agent operation; `0` disables quiet mode.

- [ ] **Step 2: Integrate quiet state machine in `app_main()`**

Include `mira_quiet_logic.h`; add a helper for `uint32_t` monotonic milliseconds (`esp_timer_get_time() / 1000`). After boot setup:
- initialize `mira_quiet_state_t` with current time and remember `portal_seen = mira_net_portal_last_activity_ms()`;
- each 100 ms loop iteration, handle existing OTA confirmation and boot setup request behavior first;
- read portal timestamp; if it differs from `portal_seen`, store it and, when non-zero, call `mira_quiet_touch(&quiet, now)`;
- call `mira_quiet_step(&quiet, now, CONFIG_MIRA_QUIET_GRACE_MS, mira_agent_present(), mira_net_portal_busy(), mira_net_setup_active())`;
- on `SLEEP`: log, call `mira_ui_set_display_enabled(false)`, then `mira_net_stop_station()`;
- on `WAKE`: log, call `mira_ui_set_display_enabled(true)`, resync `portal_seen`, and if setup is not active restart station with saved `cfg` and current time (on error log and fall back to `mira_net_start_setup(&cfg, CONFIG_MIRA_SETUP_TIMEOUT_MS)`);
- preserve the boot setup request branch (stop station, mark persistent setup flag, restart) and delay; ensure setup mode is never put to sleep.

- [ ] **Step 3: Document firmware behavior**

Add a concise quiet-mode section to `README.md` describing: 60 s default grace configurable via `CONFIG_MIRA_QUIET_GRACE_MS` (0 disables), display/station off while keeping USB polling, wake on YubiKey attach, setup mode exclusion, BOOT recovery remaining available, and honest limitations (not deep sleep; ESP32-S3 has no USB sleep wake; timing/current/hardware verification pending).

- [ ] **Step 4: Verify**

Run: `make fw-test && make fw-build && git diff --check`
Expected: host tests pass, firmware builds, diff whitespace clean. Scan changed files for accidental secrets before commit.

- [ ] **Step 5: Commit**

```bash
git add components/mira_net/Kconfig main/app_main.c README.md
git commit -m "feat(quiet): sleep when idle and wake on YubiKey attach"
```
