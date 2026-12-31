#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "signet_config.h"
#include "signet_ui.h"
#include "signet_net_logic.h"

esp_err_t signet_softap_start(const signet_config_t *existing, const char **ssid_out);
esp_err_t signet_softap_apply_ap_config(const signet_config_t *cfg);
esp_err_t signet_softap_disable_ap(void);
esp_err_t signet_softap_stop(void);
esp_err_t signet_captive_dns_start(void);
void signet_captive_dns_stop(void);
esp_err_t signet_http_portal_start(const signet_config_t *existing);
void signet_http_portal_stop(void);
void signet_http_portal_set_base_config(const signet_config_t *cfg);
esp_err_t signet_https_portal_start(void);
void signet_https_portal_stop(void);
bool signet_https_portal_active(void);
bool signet_portal_ota_active(void);
void signet_net_get_station_status(signet_net_status_t *out);
bool signet_net_station_active(void);
void signet_net_schedule_reboot(uint32_t delay_ms);
void signet_net_notify_state(signet_state_id_t state);
void signet_net_request_config_apply(void);
bool signet_net_begin_config_update(void);
void signet_net_end_config_update(void);
void signet_net_service_step(void);
void signet_net_publish_status(void);
