#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "mira_config.h"
#include "mira_ui.h"

typedef struct {
    void (*on_state)(mira_state_id_t state, void *ctx);
} mira_net_callbacks_t;

void mira_net_set_callbacks(const mira_net_callbacks_t *cb, void *ctx);

/* Setup mode: WPA2 SoftAP + captive DNS + embedded HTTP configuration portal. */
esp_err_t mira_net_start_setup(const mira_config_t *existing, uint32_t timeout_ms);
void mira_net_stop_setup(void);
bool mira_net_setup_active(void);

/* Station Wi-Fi with indefinite backoff, VPN orchestration and recovery. */
esp_err_t mira_net_start_station(const mira_config_t *cfg, uint32_t now_ms);
void mira_net_stop_station(void);
bool mira_net_wifi_connected(void);
/* OTA health confirmation predicate: Wi-Fi has an IP and the boot is old enough. */
bool mira_net_ota_health_confirmed(uint32_t elapsed_ms);

/* Portal activity and busy state for quiet-mode tracking. The timestamp is
 * monotonic milliseconds at the last accepted portal request (0 before any),
 * and busy is true while an OTA or agent operation is in flight. */
uint32_t mira_net_portal_last_activity_ms(void);
bool mira_net_portal_busy(void);

/* BOOT-button / recovery setup entry. The volatile request is consumed by the
 * main loop; the persistent flag makes the next boot open setup mode. */
void mira_boot_request_setup(void);
bool mira_boot_setup_requested(void);
void mira_boot_clear_setup_request(void);
bool mira_net_consume_setup_boot_flag(void);
void mira_net_mark_setup_boot_flag(void);
void mira_net_start_boot_watch(void);
