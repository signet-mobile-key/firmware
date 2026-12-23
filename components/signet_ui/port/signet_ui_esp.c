#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_gc9a01.h"
#include "driver/spi_master.h"
#include "display_pins.h"
#include "signet_ui.h"
#include "signet_ui_internal.h"

static const char *TAG = "signet_ui";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_task_started;
static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_done;
static uint16_t *s_buf[2];
static atomic_bool s_display_enabled = true;
static bool s_display_lit;

/* The render task is the only writer to the core. Public API updates enter
 * through signet_ui_apply_requests(), which exchanges pending requests under
 * s_lock; the caller's mutex is only held for short copies. */
void signet_ui_port_lock(void) { portENTER_CRITICAL(&s_lock); }
void signet_ui_port_unlock(void) { portEXIT_CRITICAL(&s_lock); }
static void draw_strip(int strip, uint16_t *pixels)
{
    const int y0 = strip * SIGNET_LCD_STRIP_LINES;
    const size_t n = (size_t)SIGNET_UI_WIDTH * SIGNET_LCD_STRIP_LINES;
    for (size_t i = 0; i < n; i++)
        pixels[i] = (uint16_t)((pixels[i] >> 8) | (pixels[i] << 8));
    esp_lcd_panel_draw_bitmap(s_panel, 0, y0, SIGNET_UI_WIDTH,
                              y0 + SIGNET_LCD_STRIP_LINES, pixels);
}

void signet_ui_esp_set_display_enabled(bool enabled)
{
    atomic_store_explicit(&s_display_enabled, enabled, memory_order_release);
}

static void render_task(void *arg)
{
    (void)arg;
    const size_t bytes = (size_t)SIGNET_UI_WIDTH * SIGNET_LCD_STRIP_LINES * sizeof(uint16_t);
    int strips = SIGNET_UI_HEIGHT / SIGNET_LCD_STRIP_LINES;
    TickType_t wake = xTaskGetTickCount();
    int queued = 0;
    for (;;) {
        if (!atomic_load_explicit(&s_display_enabled, memory_order_acquire)) {
            if (s_display_lit) {
                while (queued > 0) {
                    xSemaphoreTake(s_done, portMAX_DELAY);
                    queued--;
                }
                esp_lcd_panel_disp_on_off(s_panel, false);
                esp_err_t err = esp_lcd_panel_disp_sleep(s_panel, true);
                if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED)
                    ESP_LOGW(TAG, "display sleep: %s", esp_err_to_name(err));
                s_display_lit = false;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            wake = xTaskGetTickCount();
            continue;
        }
        if (!s_display_lit) {
            esp_err_t err = esp_lcd_panel_disp_sleep(s_panel, false);
            if (err != ESP_OK && err != ESP_ERR_NOT_SUPPORTED)
                ESP_LOGW(TAG, "display wake: %s", esp_err_to_name(err));
            esp_lcd_panel_disp_on_off(s_panel, true);
            s_display_lit = true;
            wake = xTaskGetTickCount();
            continue;
        }
        /* Render and queue each strip into alternating DMA buffers. At most
         * two transfers are in flight; each completion frees its buffer. */
        signet_ui_owner_t *owner = signet_ui_api_owner();
        if (owner == NULL) { vTaskDelay(pdMS_TO_TICKS(33)); continue; }
        uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        signet_ui_apply_requests(now);
        signet_ui_owner_step(owner, now);
        for (int s = 0; s < strips; s++) {
            uint16_t *buf = s_buf[s & 1];
            if (queued == 2) {
                xSemaphoreTake(s_done, portMAX_DELAY);
                queued--;
            }
            memset(buf, 0, bytes);
            signet_ui_core_render_strip(&owner->core, s * SIGNET_LCD_STRIP_LINES, buf);
            draw_strip(s, buf);
            queued++;
        }
        while (queued > 0) {
            xSemaphoreTake(s_done, portMAX_DELAY);
            queued--;
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(33));
    }
}

static bool IRAM_ATTR on_color_done(esp_lcd_panel_io_handle_t io,
                                    esp_lcd_panel_io_event_data_t *edata,
                                    void *user_ctx)
{
    (void)io; (void)edata; (void)user_ctx;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &woken);
    return woken == pdTRUE;
}

esp_err_t signet_ui_esp_start_task(void)
{
    if (s_task_started) return ESP_OK;
    const size_t bytes = (size_t)SIGNET_UI_WIDTH * SIGNET_LCD_STRIP_LINES * sizeof(uint16_t);
    spi_bus_config_t bus = {
        .mosi_io_num = SIGNET_PIN_LCD_SDA,
        .miso_io_num = -1,
        .sclk_io_num = SIGNET_PIN_LCD_SCL,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = (int)bytes,
    };
    esp_err_t err = spi_bus_initialize(SIGNET_LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) { ESP_LOGE(TAG, "spi_bus_initialize: %s", esp_err_to_name(err)); return err; }
    s_done = xSemaphoreCreateCounting(4, 0);
    if (s_done == NULL) return ESP_ERR_NO_MEM;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = SIGNET_PIN_LCD_DC,
        .cs_gpio_num = SIGNET_PIN_LCD_CS,
        .pclk_hz = SIGNET_LCD_PCLK_HZ,
        .lcd_cmd_bits = 8, .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 4,
        .on_color_trans_done = on_color_done,
    };
    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SIGNET_LCD_SPI_HOST, &io_cfg, &s_io);
    if (err != ESP_OK) { ESP_LOGE(TAG, "panel io: %s", esp_err_to_name(err)); return err; }
    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = SIGNET_PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    err = esp_lcd_new_panel_gc9a01(s_io, &panel_cfg, &s_panel);
    if (err != ESP_OK) { ESP_LOGE(TAG, "gc9a01: %s", esp_err_to_name(err)); return err; }
    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_invert_color(s_panel, SIGNET_LCD_INVERT_COLOR != 0);
    esp_lcd_panel_mirror(s_panel, SIGNET_LCD_MIRROR_X != 0, SIGNET_LCD_MIRROR_Y != 0);
    esp_lcd_panel_swap_xy(s_panel, SIGNET_LCD_SWAP_XY != 0);
    esp_lcd_panel_disp_on_off(s_panel, true);
    s_display_lit = true;
    for (int i = 0; i < 2; i++) {
        s_buf[i] = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (s_buf[i] == NULL) return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(render_task, "signet_ui", 4096, NULL, 5, NULL) != pdPASS)
        return ESP_ERR_NO_MEM;
    s_task_started = true;
    ESP_LOGI(TAG, "GC9A01 strip renderer started (pins unverified on hardware)");
    return ESP_OK;
}
