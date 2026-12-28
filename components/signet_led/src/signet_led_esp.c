#include "signet_led.h"
#include "signet_led_logic.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sdkconfig.h"

#if CONFIG_SIGNET_LED_ENABLED
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "signet_ui.h"

static const char *TAG = "signet_led";

/* Task stack is bounded and fixed; the task never allocates after init. */
#define LED_TASK_STACK 3072u
#define LED_TASK_PRIORITY 2u
#define LED_FRAME_MS 20u

#define LED_RMT_RESOLUTION_HZ 10000000u /* 0.1 us per tick */
#define LED_T0H_TICKS 4u /* 0.4 us */
#define LED_T0L_TICKS 8u /* 0.8 us */
#define LED_T1H_TICKS 8u /* 0.8 us */
#define LED_T1L_TICKS 4u /* 0.4 us */
#define LED_RESET_TICKS 400u /* two halves = 80 us low latch */
#define LED_SYMBOLS 25u /* 24 bits + reset */
#define LED_RMT_MEM_SYMBOLS 64u
#define LED_TX_TIMEOUT_MS 50

static rmt_channel_handle_t s_chan;
static rmt_encoder_handle_t s_encoder;
static rmt_symbol_word_t s_frame[LED_SYMBOLS];
static bool s_started;
static bool s_tx_error_logged;
static volatile uint8_t s_max_brightness;
#endif

static volatile bool s_quiet;

#if CONFIG_SIGNET_LED_ENABLED
static void put_symbol(size_t index, bool one)
{
    rmt_symbol_word_t sym;
    sym.duration0 = one ? LED_T1H_TICKS : LED_T0H_TICKS;
    sym.level0 = 1;
    sym.duration1 = one ? LED_T1L_TICKS : LED_T0L_TICKS;
    sym.level1 = 0;
    s_frame[index] = sym;
}

static void encode_frame(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t wire[3];
#if CONFIG_SIGNET_LED_ORDER_RGB
    wire[0] = r; wire[1] = g; wire[2] = b;
#elif CONFIG_SIGNET_LED_ORDER_BRG
    wire[0] = b; wire[1] = r; wire[2] = g;
#elif CONFIG_SIGNET_LED_ORDER_BGR
    wire[0] = b; wire[1] = g; wire[2] = r;
#elif CONFIG_SIGNET_LED_ORDER_RBG
    wire[0] = r; wire[1] = b; wire[2] = g;
#elif CONFIG_SIGNET_LED_ORDER_GBR
    wire[0] = g; wire[1] = b; wire[2] = r;
#else /* GRB default for WS2812/WS2812B */
    wire[0] = g; wire[1] = r; wire[2] = b;
#endif
    size_t idx = 0;
    for (size_t byte = 0; byte < 3; byte++) {
        for (int bit = 7; bit >= 0; bit--) {
            put_symbol(idx++, ((wire[byte] >> (unsigned)bit) & 1u) != 0);
        }
    }
    rmt_symbol_word_t reset;
    reset.duration0 = LED_RESET_TICKS;
    reset.level0 = 0;
    reset.duration1 = LED_RESET_TICKS;
    reset.level1 = 0;
    s_frame[idx] = reset;
}

static void led_task(void *arg)
{
    (void)arg;
    uint8_t last[3] = {0};
    bool have_last = false;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000LL);
        bool quiet = __atomic_load_n(&s_quiet, __ATOMIC_ACQUIRE);
        uint8_t max_brightness =
            __atomic_load_n(&s_max_brightness, __ATOMIC_ACQUIRE);
        signet_state_id_t state = signet_ui_get_state();
        uint8_t rgb[3];
        signet_led_render_state(state, quiet, now_ms, max_brightness, rgb);

        if (!have_last || rgb[0] != last[0] || rgb[1] != last[1] ||
            rgb[2] != last[2]) {
            encode_frame(rgb[0], rgb[1], rgb[2]);
            rmt_transmit_config_t tx_cfg = {
                .loop_count = 0,
                .flags = { .eot_level = 0 },
            };
            esp_err_t err = rmt_transmit(s_chan, s_encoder, s_frame,
                                         sizeof s_frame, &tx_cfg);
            if (err == ESP_OK)
                err = rmt_tx_wait_all_done(s_chan, LED_TX_TIMEOUT_MS);
            if (err != ESP_OK) {
                if (!s_tx_error_logged) {
                    ESP_LOGW(TAG, "WS2812 transmit failed: %s",
                             esp_err_to_name(err));
                    s_tx_error_logged = true;
                }
            } else {
                s_tx_error_logged = false;
                memcpy(last, rgb, sizeof last);
                have_last = true;
            }
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(LED_FRAME_MS));
    }
}
#endif

esp_err_t signet_led_init(void)
{
#if CONFIG_SIGNET_LED_ENABLED
    if (s_started)
        return ESP_OK;

    __atomic_store_n(
        &s_max_brightness,
        signet_led_brightness_from_percent(CONFIG_SIGNET_LED_MAX_BRIGHTNESS),
        __ATOMIC_RELEASE);

    if (!signet_led_gpio_safe(CONFIG_SIGNET_LED_GPIO)) {
        ESP_LOGW(TAG, "GPIO%d is reserved or invalid for the status LED; disabled",
                 (int)CONFIG_SIGNET_LED_GPIO);
        return ESP_ERR_INVALID_ARG;
    }

    rmt_tx_channel_config_t chan_cfg = {
        .gpio_num = (gpio_num_t)CONFIG_SIGNET_LED_GPIO,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = LED_RMT_RESOLUTION_HZ,
        .mem_block_symbols = LED_RMT_MEM_SYMBOLS,
        .trans_queue_depth = 2,
    };
    esp_err_t err = rmt_new_tx_channel(&chan_cfg, &s_chan);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RMT channel init failed: %s; status LED disabled",
                 esp_err_to_name(err));
        return err;
    }
    rmt_copy_encoder_config_t enc_cfg;
    memset(&enc_cfg, 0, sizeof enc_cfg);
    err = rmt_new_copy_encoder(&enc_cfg, &s_encoder);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RMT encoder init failed: %s; status LED disabled",
                 esp_err_to_name(err));
        rmt_del_channel(s_chan);
        s_chan = NULL;
        return err;
    }
    err = rmt_enable(s_chan);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "RMT enable failed: %s; status LED disabled",
                 esp_err_to_name(err));
        rmt_del_encoder(s_encoder);
        s_encoder = NULL;
        rmt_del_channel(s_chan);
        s_chan = NULL;
        return err;
    }

    if (xTaskCreate(led_task, "signet_led", LED_TASK_STACK, NULL,
                    LED_TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGW(TAG, "status LED task creation failed; LED disabled");
        rmt_disable(s_chan);
        rmt_del_encoder(s_encoder);
        s_encoder = NULL;
        rmt_del_channel(s_chan);
        s_chan = NULL;
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    ESP_LOGI(TAG, "status LED on GPIO%d (%d%% brightness)",
             (int)CONFIG_SIGNET_LED_GPIO, (int)CONFIG_SIGNET_LED_MAX_BRIGHTNESS);
    return ESP_OK;
#else
    return ESP_OK;
#endif
}

void signet_led_set_quiet(bool quiet)
{
    __atomic_store_n(&s_quiet, quiet, __ATOMIC_RELEASE);
}

bool signet_led_is_quiet(void)
{
    return __atomic_load_n(&s_quiet, __ATOMIC_ACQUIRE);
}

void signet_led_set_brightness_percent(unsigned percent)
{
#if CONFIG_SIGNET_LED_ENABLED
    if (percent > 100u)
        percent = 100u;
    __atomic_store_n(&s_max_brightness,
                     signet_led_brightness_from_percent(percent),
                     __ATOMIC_RELEASE);
#else
    (void)percent;
#endif
}
