#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "demo.h"
#include "signet_agent.h"
#include "signet_config.h"
#include "signet_console.h"
#include "signet_led.h"
#include "signet_net.h"
#include "signet_quiet_logic.h"
#include "signet_ui.h"
#include "signet_ui_system.h"
#include "signet_vpn.h"
#include "sdkconfig.h"

static const char *TAG = "signet";

static uint32_t monotonic_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void quiet_display(bool quiet)
{
    signet_led_set_quiet(quiet);
    signet_ui_set_display_enabled(!quiet);
}

void app_main(void)
{
    signet_console_init();
    ESP_LOGI(TAG, "Signet One 0.2.0");
    ESP_LOGW(TAG, "display pins and GC9A01 orientation are unverified on hardware");

    /* Start the status LED as early as possible so boot progress is visible
     * during NVS/config init; failures are logged and non-fatal. */
    (void)signet_led_init();

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));

    bool force_setup = signet_net_consume_setup_boot_flag();

    static signet_config_t cfg;
    signet_config_defaults(&cfg);
    bool have_cfg = (signet_config_nvs_load(&cfg) == ESP_OK);
    signet_led_set_brightness_percent(cfg.led_brightness);

    if (signet_ui_init() == ESP_OK) {
        /* Boot uses the system-state API (network owner), not the app owner,
         * so network/OTA system states can paint from the start. */
        signet_ui_set_system_state(SIGNET_STATE_BOOT);
        if (signet_ui_start() != ESP_OK)
            ESP_LOGE(TAG, "display task failed to start");
    }

    signet_net_start_boot_watch();

    if (!have_cfg || force_setup) {
        ESP_LOGI(TAG, "starting setup portal%s", force_setup ? " (BOOT/recovery request)" : "");
        err = signet_net_start_setup(&cfg, CONFIG_SIGNET_SETUP_TIMEOUT_MS);
        if (err != ESP_OK) ESP_LOGE(TAG, "setup mode failed: %s", esp_err_to_name(err));
    } else {
        err = signet_net_start_station(&cfg, 0);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "station startup failed: %s; entering setup", esp_err_to_name(err));
            err = signet_net_start_setup(&cfg, CONFIG_SIGNET_SETUP_TIMEOUT_MS);
            if (err != ESP_OK) ESP_LOGE(TAG, "setup mode failed: %s", esp_err_to_name(err));
        } else {
#if CONFIG_SIGNET_DEMO_ENABLED
            signet_demo_start();
#endif
        }
    }

    err = signet_agent_init();
    if (err != ESP_OK) ESP_LOGE(TAG, "agent init failed: %s", esp_err_to_name(err));

    int64_t boot_us = esp_timer_get_time();
    bool ota_confirmed = false;

    signet_quiet_state_t quiet;
    signet_quiet_init(&quiet, monotonic_ms());
    uint32_t quiet_grace_ms =
        signet_quiet_grace_ms(cfg.quiet_enabled, cfg.quiet_grace_seconds);
    uint32_t portal_seen = signet_net_portal_last_activity_ms();

    for (;;) {
        if (!ota_confirmed) {
            uint32_t elapsed_ms = (uint32_t)((esp_timer_get_time() - boot_us) / 1000LL);
            if (signet_net_ota_health_confirmed(elapsed_ms)) {
                signet_vpn_confirm_ota();
                ota_confirmed = true;
                ESP_LOGI(TAG, "Wi-Fi healthy; OTA image confirmed");
            }
        }
        /* Service live setup apply and AP auto-close; skipped internally once
         * factory reset or boot-request restart paths are pending. */
        signet_net_service_step();
        if (signet_net_factory_reset_requested()) {
            signet_net_clear_factory_reset_request();
            ESP_LOGW(TAG, "factory reset requested; erasing NVS and restarting");
            signet_net_perform_factory_reset();
        }
        if (signet_boot_setup_requested()) {
            signet_boot_clear_setup_request();
            ESP_LOGW(TAG, "entering setup mode after reboot");
            signet_net_stop_station();
            signet_net_mark_setup_boot_flag();
            vTaskDelay(pdMS_TO_TICKS(100));
            esp_restart();
        }

        uint32_t now = monotonic_ms();
        uint32_t portal_now = signet_net_portal_last_activity_ms();
        if (portal_now != portal_seen) {
            portal_seen = portal_now;
            if (portal_now != 0) {
                bool was_quiet = signet_quiet_is_quiet(&quiet);
                signet_quiet_touch(&quiet, now);
                if (was_quiet && !signet_quiet_is_quiet(&quiet)) {
                    ESP_LOGI(TAG, "portal activity; leaving quiet mode");
                    quiet_display(false);
                }
            }
        }

        signet_quiet_action_t action = signet_quiet_step(
            &quiet, now, quiet_grace_ms, signet_agent_present(),
            signet_net_portal_busy(), signet_net_setup_active());
        if (action == SIGNET_QUIET_ACTION_SLEEP) {
            ESP_LOGI(TAG, "entering quiet mode (display off; network online)");
            quiet_display(true);
        } else if (action == SIGNET_QUIET_ACTION_WAKE) {
            ESP_LOGI(TAG, "leaving quiet mode");
            quiet_display(false);
            portal_seen = signet_net_portal_last_activity_ms();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
