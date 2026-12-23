# Battery quiet mode design

**Status:** Approved 2026-12-23 (user selected quiet mode, option 1).

## Problem

MIRA ONE runs on a 1000 mAh battery and has no external buttons. Even when no
USB YubiKey is attached and no browser is using the HTTPS portal, the display
and Wi-Fi/Headscale/DERP stack stay active indefinitely. The device should go
quiet in that situation and wake up when a YubiKey is plugged in.

## Decision and hardware limit

Use **quiet mode**, not deep or light sleep:

- after a grace period with no YubiKey, no accepted HTTPS portal request, and no
  OTA/agent operation, turn the display off, stop the station Wi-Fi/VPN/HTTPS
  portal stack, and keep the CPU idle with the USB host task polling;
- when a FIDO2 USB HID interface appears (`mira_agent_present()` becomes true),
  wake the display and restart station networking/portal;
- reset the grace period whenever YubiKey presence, portal activity, or a busy
  OTA/agent operation is observed.

ESP32-S3 does not support USB wakeup from sleep
(`SOC_PM_SUPPORT_USB_WAKEUP` is not defined for S3;
`esp_sleep_enable_usb_wakeup()` returns `ESP_ERR_NOT_SUPPORTED`), and the
current wiring has no VBUS-sense GPIO. True deep/light sleep with immediate USB
plug wake would require a hardware VBUS-sense modification and is out of scope.
Quiet mode is the lowest-risk behavior that preserves instant plug detection on
the current hardware.

## Behavior

### Awake

- The device is awake at boot and while any of the following holds:
  - a YubiKey FIDO2 HID interface is present (`mira_agent_present()`);
  - an accepted HTTPS/HTTP portal request was seen within the grace period
    (default `CONFIG_MIRA_QUIET_GRACE_MS = 60000`, 0 disables quiet mode);
  - an OTA or agent operation is active (`mira_net_portal_busy()`);
  - setup mode is active (`mira_net_setup_active()`).
- While any of those hold, the grace timer is continuously reset to now.
- Portal activity is tracked by the accepted-request timestamp
  `mira_net_portal_last_activity_ms()`. It updates after `guard_request()`
  accepts a request, so the normal portal page's `/api/status` polling keeps
  the device awake while a browser page is open. Rejected requests do not count.
- Setup mode always keeps quiet mode disabled so the SoftAP/portal cannot be
  stopped by quiet mode.

### Going quiet

When none of the above is true for the full grace period:

1. turn the display off (`mira_ui_set_display_enabled(false)`);
2. stop the station stack with `mira_net_stop_station()`, which stops HTTPS
   portal/certificate, VPN, Wi-Fi and the station netif;
3. keep the USB host task running so `mira_agent_present()` continues to poll.

The main loop must not sleep/gate on OTA confirmation: if Wi-Fi is unhealthy the
device still goes quiet after the grace period. OTA health confirmation resumes
normally whenever station networking is running.

### Waking

Quiet mode wakes only when `mira_agent_present()` becomes true (a YubiKey/FIDO2
HID interface is attached):

1. turn the display back on (`mira_ui_set_display_enabled(true)`);
2. restart station networking via `mira_net_start_station()` with the saved
   configuration (fall back to `mira_net_start_setup()` if restart fails);
3. reset/resync portal-activity tracking and start a fresh grace period.

If the YubiKey remains attached the device stays awake. Once it is unplugged,
the grace period expires and the device becomes quiet again. Existing BOOT
recovery continues to work: a long BOOT press requests setup mode and the main
loop restarts into setup mode even when currently quiet.

## Interfaces

### Portable quiet state machine

`components/mira_net/core/mira_quiet_logic.h` (and `.c`):

```c
typedef enum {
    MIRA_QUIET_ACTION_NONE = 0,
    MIRA_QUIET_ACTION_SLEEP,
    MIRA_QUIET_ACTION_WAKE,
} mira_quiet_action_t;

typedef struct {
    bool quiet;
    uint32_t last_active_ms;
} mira_quiet_state_t;

void mira_quiet_init(mira_quiet_state_t *st, uint32_t now_ms);
void mira_quiet_touch(mira_quiet_state_t *st, uint32_t now_ms);
mira_quiet_action_t mira_quiet_step(mira_quiet_state_t *st, uint32_t now_ms,
                                    uint32_t grace_ms, bool usb_present,
                                    bool portal_busy, bool setup_active);
bool mira_quiet_is_quiet(const mira_quiet_state_t *st);
```

Semantics:

- `init`: awake with `last_active_ms = now_ms`.
- `touch`: update `last_active_ms = now_ms` without changing quiet state.
- `step` with `grace_ms == 0`: quiet mode disabled; return `NONE`.
- awake: if USB present, portal busy, or setup active, reset `last_active_ms` and
  stay awake. Otherwise when unsigned wrap-safe `(now_ms - last_active_ms) >=
  grace_ms`, enter quiet and return `SLEEP` once.
- quiet: if USB becomes present, leave quiet, reset `last_active_ms`, return
  `WAKE` once; otherwise return `NONE`.
- repeated steps return `NONE` after a transition; no duplicate `SLEEP`/`WAKE`.

### Portal activity and busy

In `mira_net.h` / `http_portal.c`:

```c
uint32_t mira_net_portal_last_activity_ms(void);
bool mira_net_portal_busy(void);
```

- Activity timestamp is updated with monotonic milliseconds
  (`esp_timer_get_time() / 1000`, stored as `uint32_t`) when
  `guard_request()` accepts a request; reads use atomic builtins.
- `mira_net_portal_busy()` reports whether the shared OTA/agent busy guard is
  active. The busy guard core uses GCC atomic builtins so the main task can read
  it safely across tasks.

### Display enable/disable

Public API in `mira_ui.h`:

```c
void mira_ui_set_display_enabled(bool enabled);
```

Forwarded from `mira_ui_api.c` to port hook
`mira_ui_esp_set_display_enabled(bool)` (stubbed in host test port). The render
task is the only writer to the panel/DMA and owns the actual panel sequence:

- when disabled, wait for any queued strip transfers to finish, then blank/sleep
  the panel (`esp_lcd_panel_disp_on_off(s_panel, false)` and panel sleep when
  supported) and pause UI stepping/rendering;
- while dark, keep polling the desired state with a bounded delay; queued UI
  requests remain queued;
- when re-enabled, wake the panel, turn it on, and reset the render loop's wake
  tick so it does not catch up with a burst of missed frames.

### Agent boot-time HID

`mira_agent_init()` initializes the USB HID host at boot (idempotently), binding
the session HID ops when successful so `mira_agent_present()` can detect a
YubiKey before the first HTTP agent request. If boot HID init fails, existing
lazy retry in `mira_agent_handle_http_request()` remains. `app_main()` calls
`mira_agent_init()` at startup.

### Main loop

`main/app_main.c` initializes quiet state at boot, polls
`mira_net_portal_last_activity_ms()` for changes and calls `mira_quiet_touch()`,
then each 100 ms loop iteration calls `mira_quiet_step()` with
`mira_agent_present()`, `mira_net_portal_busy()`, `mira_net_setup_active()` and
`CONFIG_MIRA_QUIET_GRACE_MS`, performing `SLEEP`/`WAKE` actions described above.
Existing OTA confirmation and BOOT setup-request handling remain.

## Testing and verification

- Portable host tests cover grace timing, touch activity, USB/busy/setup gating,
  sleep/wake transitions, wake grace reset, wrap-safe elapsed time, disabled
  mode, and no duplicate actions.
- Existing host tests keep passing (`make fw-test`), including portal busy guard
  and UI stack/boot-owner checks.
- Firmware builds (`make fw-build`).
- Hardware/tailnet verification of USB HID boot presence, station stop/restart
  on wake, battery current, and the physical quiet/wake cycle remains pending
  hardware availability and is documented honestly.

## Limitations

- Quiet mode is not deep sleep: CPU and USB host polling remain active, so
  battery runtime is improved but not equivalent to deep sleep. Current draw
  and runtime are unmeasured on hardware.
- ESP32-S3 cannot wake from sleep on USB attach without additional VBUS-sense
  hardware; current wiring has no such wire.
- Setup mode (unconfigured device) does not go quiet and retains its existing
  setup timeout/reboot behavior.
- Station stop/restart on wake relies on existing Wi-Fi/VPN stop/start paths and
  needs hardware validation.
