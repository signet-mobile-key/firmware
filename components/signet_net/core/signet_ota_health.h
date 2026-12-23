#pragma once

#include <stdbool.h>
#include <stdint.h>

bool signet_ota_health_should_confirm(uint32_t elapsed_ms, bool wifi_connected);
