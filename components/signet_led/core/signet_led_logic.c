#include "signet_led_logic.h"

#include <string.h>

static const signet_led_effect_t QUIET_EFFECT = {
    .r = 0, .g = 110, .b = 140,
    .pattern = SIGNET_LED_PATTERN_BREATHE,
    .period_ms = 5000,
    .on_ms = 0,
    .min_level = 0,
};

static const signet_led_effect_t UNKNOWN_EFFECT = {
    .r = 180, .g = 180, .b = 180,
    .pattern = SIGNET_LED_PATTERN_STEADY,
    .period_ms = 0,
    .on_ms = 0,
    .min_level = 0,
};

static const signet_led_effect_t STATE_EFFECTS[] = {
    [SIGNET_STATE_BOOT] = {
        .r = 130, .g = 180, .b = 255,
        .pattern = SIGNET_LED_PATTERN_PULSE,
        .period_ms = 1600, .min_level = 30,
    },
    [SIGNET_STATE_SETUP] = {
        .r = 0, .g = 120, .b = 255,
        .pattern = SIGNET_LED_PATTERN_BREATHE,
        .period_ms = 2800, .min_level = 12,
    },
    [SIGNET_STATE_WIFI_CONNECTING] = {
        .r = 255, .g = 150, .b = 0,
        .pattern = SIGNET_LED_PATTERN_PULSE,
        .period_ms = 1000, .min_level = 38,
    },
    [SIGNET_STATE_WIFI_ERROR] = {
        .r = 255, .g = 0, .b = 0,
        .pattern = SIGNET_LED_PATTERN_BLINK,
        .period_ms = 600, .on_ms = 250,
    },
    [SIGNET_STATE_READY] = {
        .r = 0, .g = 210, .b = 90,
        .pattern = SIGNET_LED_PATTERN_BREATHE,
        .period_ms = 2400, .min_level = 90,
    },
    [SIGNET_STATE_VPN_CONNECTING] = {
        .r = 170, .g = 60, .b = 255,
        .pattern = SIGNET_LED_PATTERN_PULSE,
        .period_ms = 1200, .min_level = 38,
    },
    [SIGNET_STATE_VPN_ERROR] = {
        .r = 255, .g = 0, .b = 0,
        .pattern = SIGNET_LED_PATTERN_BLINK,
        .period_ms = 600, .on_ms = 250,
    },
    [SIGNET_STATE_ONLINE] = {
        .r = 0, .g = 220, .b = 80,
        .pattern = SIGNET_LED_PATTERN_STEADY,
        .period_ms = 0,
    },
    [SIGNET_STATE_IDLE] = {
        .r = 0, .g = 150, .b = 110,
        .pattern = SIGNET_LED_PATTERN_BREATHE,
        .period_ms = 3600, .min_level = 12,
    },
    [SIGNET_STATE_AGENT_WAIT_KEY] = {
        .r = 255, .g = 170, .b = 0,
        .pattern = SIGNET_LED_PATTERN_BLINK,
        .period_ms = 1200, .on_ms = 300,
    },
    [SIGNET_STATE_AGENT_WAIT_TOUCH] = {
        .r = 255, .g = 0, .b = 190,
        .pattern = SIGNET_LED_PATTERN_PULSE,
        .period_ms = 500, .min_level = 50,
    },
    [SIGNET_STATE_AGENT_SIGNED] = {
        .r = 0, .g = 255, .b = 110,
        .pattern = SIGNET_LED_PATTERN_STEADY,
        .period_ms = 0,
    },
    [SIGNET_STATE_AGENT_ERROR] = {
        .r = 255, .g = 0, .b = 0,
        .pattern = SIGNET_LED_PATTERN_BLINK,
        .period_ms = 500, .on_ms = 200,
    },
    [SIGNET_STATE_OTA_UPDATING] = {
        .r = 0, .g = 220, .b = 255,
        .pattern = SIGNET_LED_PATTERN_PULSE,
        .period_ms = 450, .min_level = 50,
    },
    [SIGNET_STATE_OTA_SUCCESS] = {
        .r = 0, .g = 255, .b = 130,
        .pattern = SIGNET_LED_PATTERN_STEADY,
        .period_ms = 0,
    },
    [SIGNET_STATE_OTA_ERROR] = {
        .r = 255, .g = 0, .b = 0,
        .pattern = SIGNET_LED_PATTERN_BLINK,
        .period_ms = 400, .on_ms = 160,
    },
};

void signet_led_effect_for_state(signet_state_id_t state, bool quiet,
                                 signet_led_effect_t *out)
{
    if (out == NULL)
        return;
    if (quiet) {
        *out = QUIET_EFFECT;
        return;
    }
    if (state >= SIGNET_STATE_BOOT && state <= SIGNET_STATE_LAST_BUILTIN &&
        (size_t)state < sizeof STATE_EFFECTS / sizeof STATE_EFFECTS[0] &&
        STATE_EFFECTS[state].pattern != SIGNET_LED_PATTERN_OFF) {
        *out = STATE_EFFECTS[state];
        return;
    }
    *out = UNKNOWN_EFFECT;
}

static uint32_t scale_channel(uint8_t channel, uint32_t level_q8,
                              uint8_t max_brightness)
{
    uint32_t v = (uint32_t)channel * level_q8 * (uint32_t)max_brightness;
    return (v + 32512u) / 65025u; /* rounded / 255 / 255 */
}

static uint32_t animation_level(const signet_led_effect_t *effect,
                                uint32_t now_ms)
{
    if (effect->pattern == SIGNET_LED_PATTERN_OFF)
        return 0;
    if (effect->pattern == SIGNET_LED_PATTERN_STEADY)
        return SIGNET_LED_BRIGHTNESS_MAX;
    if (effect->period_ms == 0)
        return SIGNET_LED_BRIGHTNESS_MAX;

    uint32_t period = effect->period_ms;
    uint32_t phase = now_ms % period;

    if (effect->pattern == SIGNET_LED_PATTERN_BLINK)
        return phase < (uint32_t)effect->on_ms ? SIGNET_LED_BRIGHTNESS_MAX : 0;

    uint32_t half = period / 2u;
    if (half == 0)
        return SIGNET_LED_BRIGHTNESS_MAX;
    uint32_t tri;
    if (phase <= half)
        tri = (phase * 255u) / half;
    else
        tri = ((period - phase) * 255u) / half;
    if (tri > 255u)
        tri = 255u;
    uint32_t floor = effect->min_level;
    if (floor > 255u)
        floor = 255u;
    return floor + ((255u - floor) * tri + 127u) / 255u;
}

void signet_led_render(const signet_led_effect_t *effect, uint32_t now_ms,
                       uint8_t max_brightness, uint8_t out_rgb[3])
{
    if (out_rgb == NULL)
        return;
    if (effect == NULL || max_brightness == 0) {
        memset(out_rgb, 0, 3);
        return;
    }
    uint32_t level = animation_level(effect, now_ms);
    out_rgb[0] = (uint8_t)scale_channel(effect->r, level, max_brightness);
    out_rgb[1] = (uint8_t)scale_channel(effect->g, level, max_brightness);
    out_rgb[2] = (uint8_t)scale_channel(effect->b, level, max_brightness);
}

void signet_led_render_state(signet_state_id_t state, bool quiet,
                             uint32_t now_ms, uint8_t max_brightness,
                             uint8_t out_rgb[3])
{
    signet_led_effect_t effect;
    signet_led_effect_for_state(state, quiet, &effect);
    signet_led_render(&effect, now_ms, max_brightness, out_rgb);
}

uint8_t signet_led_brightness_from_percent(unsigned percent)
{
    if (percent >= 100u)
        return (uint8_t)SIGNET_LED_BRIGHTNESS_MAX;
    return (uint8_t)((percent * SIGNET_LED_BRIGHTNESS_MAX + 50u) / 100u);
}

bool signet_led_gpio_safe(int gpio)
{
    if (gpio < 0 || gpio > 48)
        return false;
    if (gpio == 0 || gpio == 3) /* BOOT strap / strapping */
        return false;
    if (gpio >= 8 && gpio <= 12) /* GC9A01 display SPI pins */
        return false;
    if (gpio == 19 || gpio == 20) /* USB OTG D-/D+ */
        return false;
    if (gpio >= 26 && gpio <= 37) /* SPI flash / octal PSRAM */
        return false;
    if (gpio >= 39 && gpio <= 46) /* JTAG, UART0 console, strapping */
        return false;
    return true;
}
