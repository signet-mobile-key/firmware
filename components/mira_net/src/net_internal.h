#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "mira_config.h"
#include "mira_ui.h"
#include "mira_net_logic.h"

esp_err_t mira_softap_start(const mira_config_t *existing, const char **ssid_out);
esp_err_t mira_softap_stop(void);
esp_err_t mira_captive_dns_start(void);
void mira_captive_dns_stop(void);
esp_err_t mira_http_portal_start(const mira_config_t *existing);
void mira_http_portal_stop(void);
esp_err_t mira_https_portal_start(void);
void mira_https_portal_stop(void);
bool mira_https_portal_active(void);
bool mira_portal_ota_active(void);
void mira_net_get_station_status(mira_net_status_t *out);
bool mira_net_station_active(void);
void mira_net_schedule_reboot(uint32_t delay_ms);
void mira_net_notify_state(mira_state_id_t state);
