# Fallback AP Settings and Factory Reset Design

## Goal

Make the fallback setup SoftAP configurable (SSID, write-only password, security mode) and provide a factory reset that wipes all stored device state without weakening the setup-portal security model.

## Decisions

- **Security modes:** WPA2-PSK (`wpa2-psk`), WPA2/WPA3 transitional (`wpa2-wpa3-psk`), WPA3-PSK (`wpa3-psk`). No open mode.
- **Defaults:** empty custom SSID auto-generates `SIGNET-ONE-XXXX` from the AP MAC; password `signetone-setup`; security `wpa2-psk`.
- **Password handling:** write-only; public API never returns it, only `has_setup_ap_password`; blank submitted password preserves the stored value.
- **Schema:** config schema version 5, migrating schema 4 blobs without erasing NVS and preserving every schema-4 setting.
- **Setup AP behavior:** softap resolves custom SSID when non-empty, otherwise the MAC-derived SSID; maps the three modes to ESP-IDF auth modes and requires PMF for WPA3/mixed modes.
- **Factory reset scope:** full NVS partition wipe (config, Wi-Fi/VPN credentials, display/AP settings, certificate/key, ACME account, VPN node/peer data, setup/recovery flags), then reboot into the default setup AP. eFuse is untouched.
- **Reset triggers:**
  - Setup portal: no software reset control or API. Holding BOOT for 8 seconds while setup mode is active triggers factory reset; show that instruction in the portal.
  - Normal HTTPS portal: `POST /api/factory-reset` with `{"confirm":"factory-reset"}`, canonical request and JSON protections, available only on the normal portal and only to a tailnet peer even if `web_tailnet_only=false`; UI exposes a strongly confirmed action only in normal mode.
  - Existing 3-second BOOT hold for entering setup when setup is inactive remains unchanged.
  - Reset response is sent first, then deferred reset request is consumed by the main loop to stop networking and erase NVS before restart.

## Non-goals

- No open fallback AP mode.
- No setup-portal software reset endpoint.
- No Wi-Fi credential exposure or changes to existing schema-4 behavior.
