#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "mira_ui.h"
#include "mira_vpn.h"

typedef enum {
    MIRA_WIFI_IDLE,
    MIRA_WIFI_CONNECTING,
    MIRA_WIFI_CONNECTED,
    MIRA_WIFI_ERROR,
} mira_wifi_phase_t;

typedef struct {
    mira_wifi_phase_t wifi;
    mira_vpn_phase_t vpn;
} mira_net_status_t;

mira_state_id_t mira_net_logic_map_state(const mira_net_status_t *s);
uint32_t mira_net_logic_backoff_ms(unsigned attempt);

typedef struct {
    uint32_t fail_since_ms;
    bool failing;
} mira_recovery_t;

void mira_recovery_init(mira_recovery_t *r, uint32_t now_ms);
void mira_recovery_on_progress(mira_recovery_t *r);
bool mira_recovery_on_failure(mira_recovery_t *r, uint32_t now_ms);
bool mira_recovery_setup_expired(uint32_t setup_started_ms, uint32_t now_ms);

typedef struct {
    bool pressed;
    uint32_t pressed_since_ms;
    bool fired;
} mira_boot_button_t;

void mira_boot_button_init(mira_boot_button_t *b);
bool mira_boot_button_update(mira_boot_button_t *b, uint32_t now_ms, bool pressed);
bool mira_boot_should_enter_setup(bool config_valid);
void mira_net_format_setup_ssid(const uint8_t mac[6], char out[20]);

/* True for Tailscale/Headscale tailnet addresses: 100.64.0.0/10 and
 * fd7a:115c:a1e0::/48. Used to keep the normal config UI tailnet-only. */
bool mira_net_is_tailnet_v4(const uint8_t addr[4]);
bool mira_net_is_tailnet_v6(const uint8_t addr[16]);
