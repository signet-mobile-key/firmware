#include <stdint.h>
#include <string.h>

#include "signet_led_logic.h"
#include "test_util.h"

static void test_state_effect_catalog(void)
{
    for (int id = SIGNET_STATE_BOOT; id <= SIGNET_STATE_LAST_BUILTIN; id++) {
        signet_led_effect_t e;
        signet_led_effect_for_state((signet_state_id_t)id, false, &e);
        CHECK(e.pattern != SIGNET_LED_PATTERN_OFF);
        CHECK(e.r != 0 || e.g != 0 || e.b != 0);
        if (e.pattern == SIGNET_LED_PATTERN_BLINK) {
            CHECK(e.period_ms > 0);
            CHECK(e.on_ms > 0 && e.on_ms < e.period_ms);
        } else if (e.pattern == SIGNET_LED_PATTERN_PULSE ||
                   e.pattern == SIGNET_LED_PATTERN_BREATHE) {
            CHECK(e.period_ms > 0);
        }
    }

    signet_led_effect_t e;
    signet_led_effect_for_state(SIGNET_STATE_BOOT, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_PULSE);
    CHECK(e.b > e.g && e.g > e.r);

    signet_led_effect_for_state(SIGNET_STATE_SETUP, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_BREATHE);
    CHECK(e.b > e.g && e.b > e.r);

    signet_led_effect_for_state(SIGNET_STATE_WIFI_CONNECTING, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_PULSE);
    CHECK(e.r > 200 && e.g > 100 && e.b == 0);

    signet_led_effect_for_state(SIGNET_STATE_READY, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_BREATHE);
    CHECK(e.g > e.r && e.g > e.b);

    signet_led_effect_for_state(SIGNET_STATE_ONLINE, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_STEADY);
    CHECK(e.g > e.r && e.g > e.b);

    signet_led_effect_for_state(SIGNET_STATE_VPN_CONNECTING, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_PULSE);
    CHECK(e.b > 200 && e.r > 100);

    const signet_state_id_t red_states[] = {
        SIGNET_STATE_WIFI_ERROR,
        SIGNET_STATE_VPN_ERROR,
        SIGNET_STATE_AGENT_ERROR,
        SIGNET_STATE_OTA_ERROR,
    };
    for (size_t i = 0; i < sizeof red_states / sizeof red_states[0]; i++) {
        signet_led_effect_for_state(red_states[i], false, &e);
        CHECK(e.pattern == SIGNET_LED_PATTERN_BLINK);
        CHECK(e.r == 255 && e.g == 0 && e.b == 0);
    }

    signet_led_effect_for_state(SIGNET_STATE_OTA_UPDATING, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_PULSE);
    CHECK(e.r == 0 && e.g > 200 && e.b > 200);

    signet_led_effect_for_state(SIGNET_STATE_AGENT_WAIT_TOUCH, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_PULSE);
    CHECK(e.r > 200 && e.g == 0 && e.b > 150);

    signet_led_effect_for_state(SIGNET_STATE_IDLE, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_BREATHE);
    CHECK(e.g > e.r && e.b > e.r);
}

static void test_quiet_and_fallback(void)
{
    signet_led_effect_t online, quiet, error, fallback;
    signet_led_effect_for_state(SIGNET_STATE_ONLINE, false, &online);
    signet_led_effect_for_state(SIGNET_STATE_ONLINE, true, &quiet);
    CHECK(quiet.pattern == SIGNET_LED_PATTERN_BREATHE);
    CHECK(quiet.period_ms >= 4000);
    CHECK(quiet.b > quiet.g && quiet.g > quiet.r);
    CHECK(quiet.pattern != online.pattern);

    signet_led_effect_for_state(SIGNET_STATE_OTA_ERROR, true, &quiet);
    signet_led_effect_for_state(SIGNET_STATE_OTA_ERROR, false, &error);
    CHECK(quiet.pattern == SIGNET_LED_PATTERN_BREATHE);
    CHECK(error.pattern == SIGNET_LED_PATTERN_BLINK);

    signet_led_effect_for_state(SIGNET_STATE_CUSTOM, false, &fallback);
    CHECK(fallback.pattern == SIGNET_LED_PATTERN_STEADY);
    signet_led_effect_t other;
    signet_led_effect_for_state((signet_state_id_t)0x7fff, false, &other);
    CHECK(memcmp(&fallback, &other, sizeof fallback) == 0);
}

static void test_brightness_and_steady_render(void)
{
    CHECK(signet_led_brightness_from_percent(0) == 0);
    CHECK(signet_led_brightness_from_percent(15) == 38);
    CHECK(signet_led_brightness_from_percent(50) == 128);
    CHECK(signet_led_brightness_from_percent(100) == 255);
    CHECK(signet_led_brightness_from_percent(255) == 255);

    uint8_t rgb[3];
    signet_led_render_state(SIGNET_STATE_ONLINE, false, 1234, 255, rgb);
    CHECK(rgb[0] == 0 && rgb[1] == 220 && rgb[2] == 80);

    signet_led_render_state(SIGNET_STATE_ONLINE, false, 1234, 0, rgb);
    CHECK(rgb[0] == 0 && rgb[1] == 0 && rgb[2] == 0);

    signet_led_render_state(SIGNET_STATE_ONLINE, false, 1234, 38, rgb);
    CHECK(rgb[0] == 0);
    CHECK(rgb[1] == (uint8_t)((220u * 38u + 127u) / 255u));
    CHECK(rgb[2] == (uint8_t)((80u * 38u + 127u) / 255u));

    signet_led_render_state(SIGNET_STATE_CUSTOM, false, 0, 255, rgb);
    CHECK(rgb[0] == 180 && rgb[1] == 180 && rgb[2] == 180);

    for (int id = SIGNET_STATE_BOOT; id <= SIGNET_STATE_LAST_BUILTIN; id++) {
        for (uint32_t t = 0; t < 5000; t += 137) {
            signet_led_render_state((signet_state_id_t)id, false, t, 31, rgb);
            CHECK(rgb[0] <= 31 && rgb[1] <= 31 && rgb[2] <= 31);
        }
    }
}

static void test_blink_timing(void)
{
    signet_led_effect_t e;
    signet_led_effect_for_state(SIGNET_STATE_WIFI_ERROR, false, &e);
    CHECK(e.pattern == SIGNET_LED_PATTERN_BLINK);
    uint8_t rgb[3];

    signet_led_render(&e, 0, 255, rgb);
    CHECK(rgb[0] == 255 && rgb[1] == 0 && rgb[2] == 0);
    signet_led_render(&e, e.on_ms - 1, 255, rgb);
    CHECK(rgb[0] == 255);
    signet_led_render(&e, e.on_ms, 255, rgb);
    CHECK(rgb[0] == 0 && rgb[1] == 0 && rgb[2] == 0);
    signet_led_render(&e, e.period_ms - 1, 255, rgb);
    CHECK(rgb[0] == 0);
    signet_led_render(&e, e.period_ms, 255, rgb);
    CHECK(rgb[0] == 255);

    /* Timestamp near the 32-bit boundary matches its modulo phase. */
    uint32_t near_wrap = 0xFFFFFFFFu;
    uint32_t phase = near_wrap % e.period_ms;
    signet_led_render(&e, near_wrap, 255, rgb);
    uint8_t expected_hi = phase < e.on_ms ? 255 : 0;
    CHECK(rgb[0] == expected_hi);
    uint8_t wrapped[3];
    signet_led_render(&e, phase, 255, wrapped);
    CHECK(memcmp(rgb, wrapped, 3) == 0);
}

static void test_animation_timing(void)
{
    signet_led_effect_t boot;
    signet_led_effect_for_state(SIGNET_STATE_BOOT, false, &boot);
    CHECK(boot.pattern == SIGNET_LED_PATTERN_PULSE);
    CHECK(boot.period_ms % 2 == 0);
    uint32_t half = boot.period_ms / 2u;
    uint8_t at_min[3], at_mid[3], at_end[3], at_again[3];
    signet_led_render(&boot, 0, 255, at_min);
    signet_led_render(&boot, half, 255, at_mid);
    signet_led_render(&boot, boot.period_ms, 255, at_end);
    signet_led_render(&boot, boot.period_ms * 3u, 255, at_again);
    CHECK(memcmp(at_min, at_end, 3) == 0);
    CHECK(memcmp(at_min, at_again, 3) == 0);
    CHECK(at_mid[2] == boot.b);
    CHECK(at_min[2] > 0 && at_min[2] < at_mid[2]);

    /* Monotonic rise then fall across the cycle. */
    uint8_t prev[3];
    signet_led_render(&boot, 0, 255, prev);
    for (uint32_t t = 20; t <= half; t += 20) {
        uint8_t rgb[3];
        signet_led_render(&boot, t, 255, rgb);
        CHECK(rgb[2] >= prev[2]);
        memcpy(prev, rgb, 3);
    }
    for (uint32_t t = half + 20; t < boot.period_ms; t += 20) {
        uint8_t rgb[3];
        signet_led_render(&boot, t, 255, rgb);
        CHECK(rgb[2] <= prev[2]);
        memcpy(prev, rgb, 3);
    }

    /* State render is deterministic and wrap-safe. */
    uint8_t a[3], b[3];
    uint32_t near_wrap = 0xFFFFFFFFu;
    uint32_t phase = near_wrap % boot.period_ms;
    signet_led_render_state(SIGNET_STATE_BOOT, false, near_wrap, 38, a);
    signet_led_render_state(SIGNET_STATE_BOOT, false, phase, 38, b);
    CHECK(memcmp(a, b, 3) == 0);
    signet_led_render_state(SIGNET_STATE_BOOT, false, 0, 38, a);
    CHECK(a[2] > 0);

    signet_led_effect_t setup;
    signet_led_effect_for_state(SIGNET_STATE_SETUP, false, &setup);
    uint32_t shalf = setup.period_ms / 2u;
    signet_led_render(&setup, 0, 255, at_min);
    signet_led_render(&setup, shalf, 255, at_mid);
    CHECK(at_mid[2] == setup.b);
    CHECK(at_min[2] < at_mid[2]);
}

static void test_quiet_render(void)
{
    uint8_t rgb[3];
    uint8_t quiet_lo[3], quiet_mid[3];
    signet_led_render_state(SIGNET_STATE_WIFI_ERROR, true, 0, 38, quiet_lo);
    CHECK(quiet_lo[0] == 0 && quiet_lo[1] == 0 && quiet_lo[2] == 0);

    signet_led_effect_t q;
    signet_led_effect_for_state(SIGNET_STATE_ONLINE, true, &q);
    signet_led_render(&q, q.period_ms / 2u, 38, quiet_mid);
    CHECK(quiet_mid[0] == 0);
    CHECK(quiet_mid[1] > 0 && quiet_mid[2] > quiet_mid[1]);
    CHECK(quiet_mid[1] <= 38 && quiet_mid[2] <= 38);

    for (uint32_t t = 0; t < q.period_ms; t += 211) {
        signet_led_render(&q, t, 38, rgb);
        CHECK(rgb[0] == 0);
        CHECK(rgb[1] <= 38 && rgb[2] <= 38);
    }
}

static void test_gpio_safety(void)
{
    const int safe[] = {1, 2, 4, 5, 6, 7, 13, 14, 18, 21, 25, 38, 47, 48};
    for (size_t i = 0; i < sizeof safe / sizeof safe[0]; i++)
        CHECK(signet_led_gpio_safe(safe[i]));
    CHECK(!signet_led_gpio_safe(-1));
    CHECK(!signet_led_gpio_safe(49));
    CHECK(!signet_led_gpio_safe(0));
    for (int pin = 8; pin <= 12; pin++)
        CHECK(!signet_led_gpio_safe(pin));
    CHECK(!signet_led_gpio_safe(19));
    CHECK(!signet_led_gpio_safe(20));
    for (int pin = 26; pin <= 37; pin++)
        CHECK(!signet_led_gpio_safe(pin));
    for (int pin = 39; pin <= 46; pin++)
        CHECK(!signet_led_gpio_safe(pin));
    CHECK(!signet_led_gpio_safe(3));
}

static void test_null_safety(void)
{
    signet_led_effect_for_state(SIGNET_STATE_BOOT, false, NULL);
    uint8_t rgb[3] = {1, 2, 3};
    signet_led_render(NULL, 0, 255, rgb);
    CHECK(rgb[0] == 0 && rgb[1] == 0 && rgb[2] == 0);
    uint8_t out[3];
    signet_led_effect_t e;
    signet_led_effect_for_state(SIGNET_STATE_ONLINE, false, &e);
    signet_led_render(&e, 0, 255, NULL);
    memset(out, 0xaa, sizeof out);
    signet_led_render_state(SIGNET_STATE_ONLINE, false, 0, 255, out);
    CHECK(out[1] == 220);
}

int main(void)
{
    RUN_TEST(test_state_effect_catalog);
    RUN_TEST(test_quiet_and_fallback);
    RUN_TEST(test_brightness_and_steady_render);
    RUN_TEST(test_blink_timing);
    RUN_TEST(test_animation_timing);
    RUN_TEST(test_quiet_render);
    RUN_TEST(test_gpio_safety);
    RUN_TEST(test_null_safety);
    printf("test_led_logic: all tests passed\n");
    return 0;
}
