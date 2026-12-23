#include "mira_ui.h"
#include "mira_ui_internal.h"

void mira_ui_port_lock(void) {}
void mira_ui_port_unlock(void) {}

esp_err_t mira_ui_esp_start_task(void) { return ESP_OK; }
void mira_ui_esp_set_display_enabled(bool enabled) { (void)enabled; }
