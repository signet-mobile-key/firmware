#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "signet_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Portable status-LED logic: maps UI/system states and quiet mode to a
 * colour/pattern descriptor and renders deterministic RGB for a timestamp.
 * The ESP-IDF port supplies the WS2812/RMT transport and hardware brightness
 * cap; no hardware APIs are used here so this can be host-tested. */

typedef enum {
    SIGNET_LED_PATTERN_OFF = 0,
    SIGNET_LED_PATTERN_STEADY,
    SIGNET_LED_PATTERN_BLINK,
    SIGNET_LED_PATTERN_PULSE,
    SIGNET_LED_PATTERN_BREATHE,
} signet_led_pattern_t;

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    signet_led_pattern_t pattern;
    uint16_t period_ms; /* full animation/blink period (0 -> steady) */
    uint16_t on_ms;     /* BLINK on-time within period_ms */
    uint8_t min_level;  /* 0..255 floor for PULSE/BREATHE relative to max */
} signet_led_effect_t;

#define SIGNET_LED_BRIGHTNESS_MAX 255u

/* Select the status effect for an active UI state; quiet overrides all
 * states with a very slow, very dim blue-green breath. */
void signet_led_effect_for_state(signet_state_id_t state, bool quiet,
                                 signet_led_effect_t *out);

/* Render deterministic RGB bytes for `now_ms` at a maximum channel cap
 * (0..255). All timing uses uint32 wrap-safe modulo arithmetic. */
void signet_led_render(const signet_led_effect_t *effect, uint32_t now_ms,
                       uint8_t max_brightness, uint8_t out_rgb[3]);

/* Convenience: effect lookup + render in one call. */
void signet_led_render_state(signet_state_id_t state, bool quiet,
                             uint32_t now_ms, uint8_t max_brightness,
                             uint8_t out_rgb[3]);

/* Convert a 0..100 brightness percentage to the 0..255 channel cap. */
uint8_t signet_led_brightness_from_percent(unsigned percent);

/* True when a GPIO is safe for the optional onboard LED on the ESP32-S3
 * dev-board wiring: rejects boot/strapping, display SPI (8-12), USB OTG
 * (19/20), SPI flash/PSRAM (26-37), JTAG (39-42), UART0 (43/44) and
 * out-of-range pins. GPIO48 (DevKitC-1 v1.0) and GPIO38 (v1.1) are safe. */
bool signet_led_gpio_safe(int gpio);

#ifdef __cplusplus
}
#endif
