#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "signet_config.h"
#include "signet_ui.h"

typedef struct {
    void (*on_state)(signet_state_id_t state, void *ctx);
} signet_net_callbacks_t;

void signet_net_set_callbacks(const signet_net_callbacks_t *cb, void *ctx);

/* Setup mode: WPA2 SoftAP + captive DNS + embedded HTTP configuration portal. */
esp_err_t signet_net_start_setup(const signet_config_t *existing, uint32_t timeout_ms);
void signet_net_stop_setup(void);
bool signet_net_setup_active(void);
/* Deferred live apply of saved setup config and setup AP auto-close step. */
void signet_net_request_config_apply(void);
void signet_net_service_step(void);

/* Station Wi-Fi with indefinite backoff, VPN orchestration and recovery. */
esp_err_t signet_net_start_station(const signet_config_t *cfg, uint32_t now_ms);
void signet_net_stop_station(void);
bool signet_net_wifi_connected(void);
/* OTA health confirmation predicate: Wi-Fi has an IP and the boot is old enough. */
bool signet_net_ota_health_confirmed(uint32_t elapsed_ms);

/* Portal activity and busy state for quiet-mode tracking. The timestamp is
 * monotonic milliseconds at the last accepted portal request (0 before any),
 * and busy is true while an OTA or agent operation is in flight. */
uint32_t signet_net_portal_last_activity_ms(void);
bool signet_net_portal_busy(void);

/* BOOT-button / recovery setup entry. The volatile request is consumed by the
 * main loop; the persistent flag makes the next boot open setup mode. */
void signet_boot_request_setup(void);
bool signet_boot_setup_requested(void);
void signet_boot_clear_setup_request(void);
bool signet_net_consume_setup_boot_flag(void);
void signet_net_mark_setup_boot_flag(void);
void signet_net_start_boot_watch(void);

/* Factory reset: a deferred timer/BOOT request is consumed once by the main
 * loop, which stops networking, erases the full NVS partition, and restarts. */
void signet_net_request_factory_reset(void);
bool signet_net_factory_reset_requested(void);
void signet_net_clear_factory_reset_request(void);
void signet_net_schedule_factory_reset(uint32_t delay_ms);
void signet_net_perform_factory_reset(void);
