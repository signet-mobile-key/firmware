#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "signet_config.h"
#include "signet_ui.h"
#include "signet_vpn.h"

typedef enum {
    SIGNET_WIFI_IDLE,
    SIGNET_WIFI_CONNECTING,
    SIGNET_WIFI_CONNECTED,
    SIGNET_WIFI_ERROR,
} signet_wifi_phase_t;

typedef struct {
    signet_wifi_phase_t wifi;
    signet_vpn_phase_t vpn;
} signet_net_status_t;

signet_state_id_t signet_net_logic_map_state(const signet_net_status_t *s);
uint32_t signet_net_logic_backoff_ms(unsigned attempt);
bool signet_net_logic_setup_ready(signet_wifi_phase_t wifi, bool vpn_enabled,
                                  signet_vpn_phase_t vpn);

typedef struct {
    uint32_t fail_since_ms;
    bool failing;
} signet_recovery_t;

void signet_recovery_init(signet_recovery_t *r, uint32_t now_ms);
void signet_recovery_on_progress(signet_recovery_t *r);
bool signet_recovery_on_failure(signet_recovery_t *r, uint32_t now_ms);
bool signet_recovery_setup_expired(uint32_t setup_started_ms, uint32_t now_ms);

#define SIGNET_BOOT_SETUP_HOLD_MS 3000u
#define SIGNET_BOOT_RESET_HOLD_MS 8000u

typedef struct {
    bool pressed;
    uint32_t pressed_since_ms;
    bool fired;
} signet_boot_button_t;

void signet_boot_button_init(signet_boot_button_t *b);
bool signet_boot_button_update_hold(signet_boot_button_t *b, uint32_t now_ms,
                                    bool pressed, uint32_t hold_ms);
bool signet_boot_button_update(signet_boot_button_t *b, uint32_t now_ms, bool pressed);

/* Factory-reset erase retry gate: restart is allowed only after both the full
 * NVS erase and its erased-partition verification succeed. Failures keep the
 * device in the reset path with a bounded retry delay and never restart. */
typedef struct {
    unsigned failed_attempts;
} signet_factory_reset_retry_t;

void signet_factory_reset_retry_init(signet_factory_reset_retry_t *r);
bool signet_factory_reset_ready_to_restart(signet_factory_reset_retry_t *r,
                                           bool erase_ok, bool verify_ok);
uint32_t signet_factory_reset_retry_delay_ms(const signet_factory_reset_retry_t *r);
bool signet_boot_should_enter_setup(bool config_valid);
void signet_net_format_setup_ssid(const uint8_t mac[6], char out[20]);
void signet_net_format_mac(const uint8_t mac[6], char out[18]);
void signet_net_resolve_setup_ssid(const uint8_t mac[6], const char *custom_ssid,
                                   char out[SIGNET_WIFI_SSID_MAX + 1]);

/* True for Tailscale/Headscale tailnet addresses: 100.64.0.0/10 and
 * fd7a:115c:a1e0::/48. Used to keep the normal config UI tailnet-only. */
bool signet_net_is_tailnet_v4(const uint8_t addr[4]);
bool signet_net_is_tailnet_v6(const uint8_t addr[16]);
