#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* Onboard status RGB LED (single addressable WS2812-style pixel). The LED
 * task polls the active UI state and quiet flag and renders a colour/pattern
 * from the portable core logic. Hardware configuration lives in menuconfig
 * (Component config -> Signet One RGB status LED). */
esp_err_t signet_led_init(void);

/* Quiet mode (display off, station stopped) shows a very slow, dim breath
 * instead of the current UI state. Controlled by the main loop. */
void signet_led_set_quiet(bool quiet);
bool signet_led_is_quiet(void);
