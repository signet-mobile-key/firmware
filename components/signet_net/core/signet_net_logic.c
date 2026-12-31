#include "signet_net_logic.h"

#include <stdio.h>

#define RECOVERY_FAILURE_MS 60000u
#define SETUP_TIMEOUT_MS 600000u

static bool elapsed_ms(uint32_t now, uint32_t since, uint32_t span)
{
    return (int32_t)(now - since) >= (int32_t)span;
}

signet_state_id_t signet_net_logic_map_state(const signet_net_status_t *s)
{
    if (!s) {
        return SIGNET_STATE_BOOT;
    }
    /* Wi-Fi takes precedence over every VPN phase. */
    switch (s->wifi) {
    case SIGNET_WIFI_IDLE:
        return SIGNET_STATE_BOOT;
    case SIGNET_WIFI_CONNECTING:
        return SIGNET_STATE_WIFI_CONNECTING;
    case SIGNET_WIFI_ERROR:
        return SIGNET_STATE_WIFI_ERROR;
    case SIGNET_WIFI_CONNECTED:
        break;
    }
    switch (s->vpn) {
    case SIGNET_VPN_DISABLED:
        return SIGNET_STATE_READY;
    case SIGNET_VPN_CONNECTING:
    case SIGNET_VPN_NEEDS_LOGIN:
        return SIGNET_STATE_VPN_CONNECTING;
    case SIGNET_VPN_ERROR:
        return SIGNET_STATE_VPN_ERROR;
    case SIGNET_VPN_CONNECTED:
        return SIGNET_STATE_ONLINE;
    }
    return SIGNET_STATE_READY;
}

uint32_t signet_net_logic_backoff_ms(unsigned attempt)
{
    static const uint32_t schedule[] = {1000, 2000, 4000, 8000, 15000, 30000};
    if (attempt >= sizeof schedule / sizeof schedule[0]) {
        return 30000;
    }
    return schedule[attempt];
}

bool signet_net_logic_setup_ready(signet_wifi_phase_t wifi, bool vpn_enabled,
                                  signet_vpn_phase_t vpn)
{
    if (wifi != SIGNET_WIFI_CONNECTED) {
        return false;
    }
    if (vpn_enabled) {
        return vpn == SIGNET_VPN_CONNECTED;
    }
    return vpn == SIGNET_VPN_DISABLED;
}

void signet_recovery_init(signet_recovery_t *r, uint32_t now_ms)
{
    r->fail_since_ms = now_ms;
    r->failing = false;
}

void signet_recovery_on_progress(signet_recovery_t *r)
{
    r->failing = false;
}

bool signet_recovery_on_failure(signet_recovery_t *r, uint32_t now_ms)
{
    if (!r->failing) {
        r->failing = true;
        r->fail_since_ms = now_ms;
    }
    return elapsed_ms(now_ms, r->fail_since_ms, RECOVERY_FAILURE_MS);
}

bool signet_recovery_setup_expired(uint32_t setup_started_ms, uint32_t now_ms)
{
    return elapsed_ms(now_ms, setup_started_ms, SETUP_TIMEOUT_MS);
}

void signet_boot_button_init(signet_boot_button_t *b)
{
    b->pressed = false;
    b->pressed_since_ms = 0;
    b->fired = false;
}

bool signet_boot_button_update_hold(signet_boot_button_t *b, uint32_t now_ms,
                                    bool pressed, uint32_t hold_ms)
{
    if (!pressed) {
        b->pressed = false;
        b->fired = false;
        return false;
    }
    if (!b->pressed) {
        b->pressed = true;
        b->pressed_since_ms = now_ms;
        b->fired = false;
    }
    if (!b->fired && elapsed_ms(now_ms, b->pressed_since_ms, hold_ms)) {
        b->fired = true;
        return true;
    }
    return false;
}

bool signet_boot_button_update(signet_boot_button_t *b, uint32_t now_ms, bool pressed)
{
    return signet_boot_button_update_hold(b, now_ms, pressed,
                                          SIGNET_BOOT_SETUP_HOLD_MS);
}

void signet_factory_reset_retry_init(signet_factory_reset_retry_t *r)
{
    if (r) r->failed_attempts = 0;
}

bool signet_factory_reset_ready_to_restart(signet_factory_reset_retry_t *r,
                                           bool erase_ok, bool verify_ok)
{
    if (erase_ok && verify_ok) {
        if (r) r->failed_attempts = 0;
        return true;
    }
    if (r && r->failed_attempts < UINT32_MAX) r->failed_attempts++;
    return false;
}

uint32_t signet_factory_reset_retry_delay_ms(const signet_factory_reset_retry_t *r)
{
    static const uint32_t delays[] = {100, 250, 500, 1000};
    unsigned attempt = r ? r->failed_attempts : 0;
    if (attempt == 0) return delays[0];
    unsigned index = attempt - 1u;
    if (index >= sizeof delays / sizeof delays[0]) {
        index = sizeof delays / sizeof delays[0] - 1u;
    }
    return delays[index];
}

bool signet_boot_should_enter_setup(bool config_valid)
{
    return !config_valid;
}

void signet_net_format_setup_ssid(const uint8_t mac[6], char out[20])
{
    snprintf(out, 20, "SIGNET-ONE-%02X%02X", mac[4], mac[5]);
}

void signet_net_format_mac(const uint8_t mac[6], char out[18])
{
    if (!out) {
        return;
    }
    if (!mac) {
        out[0] = '\0';
        return;
    }
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void signet_net_resolve_setup_ssid(const uint8_t mac[6], const char *custom_ssid,
                                   char out[SIGNET_WIFI_SSID_MAX + 1])
{
    if (!out) {
        return;
    }
    if (!custom_ssid || custom_ssid[0] == '\0') {
        if (!mac) {
            out[0] = '\0';
            return;
        }
        snprintf(out, SIGNET_WIFI_SSID_MAX + 1, "SIGNET-ONE-%02X%02X",
                 mac[4], mac[5]);
        return;
    }
    size_t i = 0;
    while (i < SIGNET_WIFI_SSID_MAX && custom_ssid[i] != '\0') {
        out[i] = custom_ssid[i];
        i++;
    }
    out[i] = '\0';
}

bool signet_net_is_tailnet_v4(const uint8_t addr[4])
{
    return addr && addr[0] == 100 && (addr[1] & 0xC0) == 64;
}

bool signet_net_is_tailnet_v6(const uint8_t addr[16])
{
    static const uint8_t prefix[6] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0};
    if (!addr) return false;
    for (int i = 0; i < 6; i++) {
        if (addr[i] != prefix[i]) return false;
    }
    return true;
}
