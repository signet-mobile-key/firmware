#include "signet_ui.h"
#include "signet_ui_internal.h"

void signet_ui_port_lock(void) {}
void signet_ui_port_unlock(void) {}

esp_err_t signet_ui_esp_start_task(void) { return ESP_OK; }
void signet_ui_esp_set_display_enabled(bool enabled) { (void)enabled; }
