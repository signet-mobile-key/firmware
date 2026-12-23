#include "signet_ota_health.h"

#define OTA_HEALTH_CONFIRM_MS 30000u

bool signet_ota_health_should_confirm(uint32_t elapsed_ms, bool wifi_connected)
{
    return wifi_connected && elapsed_ms >= OTA_HEALTH_CONFIRM_MS;
}
