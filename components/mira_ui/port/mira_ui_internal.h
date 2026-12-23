#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "mira_ui.h"
#include "mira_ui_owner.h"

void mira_ui_port_lock(void);
void mira_ui_port_unlock(void);
mira_ui_owner_t *mira_ui_port_owner(void);

esp_err_t mira_ui_esp_start_task(void);
void mira_ui_esp_set_display_enabled(bool enabled);
mira_ui_owner_t *mira_ui_api_owner(void);
void mira_ui_apply_requests(uint32_t now_ms);
