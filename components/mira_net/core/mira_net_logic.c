#include "mira_net_logic.h"

#include <stdio.h>

#define RECOVERY_FAILURE_MS 60000u
#define SETUP_TIMEOUT_MS 600000u
#define BOOT_HOLD_MS 3000u

static bool elapsed_ms(uint32_t now, uint32_t since, uint32_t span)
{
    return (int32_t)(now - since) >= (int32_t)span;
}

mira_state_id_t mira_net_logic_map_state(const mira_net_status_t *s)
{
    if (!s) {
        return MIRA_STATE_BOOT;
    }
    /* Wi-Fi takes precedence over every VPN phase. */
    switch (s->wifi) {
    case MIRA_WIFI_IDLE:
        return MIRA_STATE_BOOT;
    case MIRA_WIFI_CONNECTING:
        return MIRA_STATE_WIFI_CONNECTING;
    case MIRA_WIFI_ERROR:
        return MIRA_STATE_WIFI_ERROR;
    case MIRA_WIFI_CONNECTED:
        break;
    }
    switch (s->vpn) {
    case MIRA_VPN_DISABLED:
        return MIRA_STATE_READY;
    case MIRA_VPN_CONNECTING:
    case MIRA_VPN_NEEDS_LOGIN:
        return MIRA_STATE_VPN_CONNECTING;
    case MIRA_VPN_ERROR:
        return MIRA_STATE_VPN_ERROR;
    case MIRA_VPN_CONNECTED:
        return MIRA_STATE_ONLINE;
    }
    return MIRA_STATE_READY;
}

uint32_t mira_net_logic_backoff_ms(unsigned attempt)
{
    static const uint32_t schedule[] = {1000, 2000, 4000, 8000, 15000, 30000};
    if (attempt >= sizeof schedule / sizeof schedule[0]) {
        return 30000;
    }
    return schedule[attempt];
}

void mira_recovery_init(mira_recovery_t *r, uint32_t now_ms)
{
    r->fail_since_ms = now_ms;
    r->failing = false;
}

void mira_recovery_on_progress(mira_recovery_t *r)
{
    r->failing = false;
}

bool mira_recovery_on_failure(mira_recovery_t *r, uint32_t now_ms)
{
    if (!r->failing) {
        r->failing = true;
        r->fail_since_ms = now_ms;
    }
    return elapsed_ms(now_ms, r->fail_since_ms, RECOVERY_FAILURE_MS);
}

bool mira_recovery_setup_expired(uint32_t setup_started_ms, uint32_t now_ms)
{
    return elapsed_ms(now_ms, setup_started_ms, SETUP_TIMEOUT_MS);
}

void mira_boot_button_init(mira_boot_button_t *b)
{
    b->pressed = false;
    b->pressed_since_ms = 0;
    b->fired = false;
}

bool mira_boot_button_update(mira_boot_button_t *b, uint32_t now_ms, bool pressed)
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
    if (!b->fired && elapsed_ms(now_ms, b->pressed_since_ms, BOOT_HOLD_MS)) {
        b->fired = true;
        return true;
    }
    return false;
}

bool mira_boot_should_enter_setup(bool config_valid)
{
    return !config_valid;
}

void mira_net_format_setup_ssid(const uint8_t mac[6], char out[20])
{
    snprintf(out, 20, "MIRA-ONE-%02X%02X", mac[4], mac[5]);
}

bool mira_net_is_tailnet_v4(const uint8_t addr[4])
{
    return addr && addr[0] == 100 && (addr[1] & 0xC0) == 64;
}

bool mira_net_is_tailnet_v6(const uint8_t addr[16])
{
    static const uint8_t prefix[6] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0};
    if (!addr) return false;
    for (int i = 0; i < 6; i++) {
        if (addr[i] != prefix[i]) return false;
    }
    return true;
}
