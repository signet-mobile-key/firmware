#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "signet_ui.h"
#include "signet_ui_owner.h"

void signet_ui_port_lock(void);
void signet_ui_port_unlock(void);
signet_ui_owner_t *signet_ui_port_owner(void);

esp_err_t signet_ui_esp_start_task(void);
void signet_ui_esp_set_display_enabled(bool enabled);
signet_ui_owner_t *signet_ui_api_owner(void);
void signet_ui_apply_requests(uint32_t now_ms);
