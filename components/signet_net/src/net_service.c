#include "signet_net.h"
#include "net_internal.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "signet_cert.h"
#include "signet_led.h"
#include "signet_net_logic.h"
#include "signet_portal_logic.h"
#include "signet_ui_system.h"
#include "sdkconfig.h"

static const char *TAG = "signet_net";
static signet_net_callbacks_t s_cb;
static void *s_ctx;
static bool s_active;
static esp_timer_handle_t s_reboot_timer;
static esp_timer_handle_t s_factory_reset_timer;
static volatile bool s_setup_requested;
static volatile bool s_factory_reset_requested;
static volatile bool s_factory_reset_priority;
static bool s_boot_watch_started;
static volatile bool s_apply_requested;
static uint32_t s_apply_not_before_ms;
static bool s_setup_autoclose;
static bool s_setup_vpn_enabled;
static portMUX_TYPE s_lifecycle_lock = portMUX_INITIALIZER_UNLOCKED;
static int s_config_updates;
static bool s_handoff_in_progress;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static bool factory_reset_takes_priority(void)
{
    return s_factory_reset_priority || s_factory_reset_requested;
}

static void cancel_reboot_timer(void)
{
    if (s_reboot_timer) {
        esp_timer_stop(s_reboot_timer);
        esp_timer_delete(s_reboot_timer);
        s_reboot_timer = NULL;
    }
}

static void cancel_factory_reset_timer(void)
{
    if (s_factory_reset_timer) {
        esp_timer_stop(s_factory_reset_timer);
        esp_timer_delete(s_factory_reset_timer);
        s_factory_reset_timer = NULL;
    }
}

/* Preserved NVS namespace for the setup-boot flag; kept so a pending
 * recovery request survives OTA to this firmware. */
#define NET_NVS_NAMESPACE "mira_net"
#define NET_NVS_SETUP_KEY "setup_boot"

void signet_net_set_callbacks(const signet_net_callbacks_t *cb, void *ctx)
{
    if (cb) s_cb = *cb;
    else memset(&s_cb, 0, sizeof s_cb);
    s_ctx = ctx;
}

static void notify(signet_state_id_t st)
{
    if (s_cb.on_state) s_cb.on_state(st, s_ctx);
}

void signet_net_notify_state(signet_state_id_t st)
{
    notify(st);
}

void signet_boot_request_setup(void)
{
    s_setup_requested = true;
}

bool signet_boot_setup_requested(void)
{
    return s_setup_requested;
}

void signet_boot_clear_setup_request(void)
{
    s_setup_requested = false;
}

void signet_net_request_factory_reset(void)
{
    /* Latch priority before posting the request so any pending normal reboot
     * callback or setup timeout cannot preempt the reset. */
    s_factory_reset_priority = true;
    s_factory_reset_requested = true;
}

bool signet_net_factory_reset_requested(void)
{
    return s_factory_reset_requested;
}

void signet_net_clear_factory_reset_request(void)
{
    s_factory_reset_requested = false;
}

bool signet_net_consume_setup_boot_flag(void)
{
    nvs_handle_t h;
    if (nvs_open(NET_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return false;
    uint8_t flag = 0;
    bool requested = (nvs_get_u8(h, NET_NVS_SETUP_KEY, &flag) == ESP_OK && flag != 0);
    if (requested) {
        nvs_erase_key(h, NET_NVS_SETUP_KEY);
        nvs_commit(h);
    }
    nvs_close(h);
    return requested;
}

void signet_net_mark_setup_boot_flag(void)
{
    nvs_handle_t h;
    if (nvs_open(NET_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, NET_NVS_SETUP_KEY, 1);
    nvs_commit(h);
    nvs_close(h);
}

static void boot_watch_task(void *arg)
{
    (void)arg;
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << GPIO_NUM_0,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&io) != ESP_OK) {
        ESP_LOGW(TAG, "BOOT button GPIO configuration failed");
        vTaskDelete(NULL);
    }
    signet_boot_button_t button;
    signet_boot_button_init(&button);
    bool active = signet_net_setup_active();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(50));
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
        bool now_active = signet_net_setup_active();
        if (now_active != active) {
            /* Mode changed mid-press: require a fresh full hold. */
            active = now_active;
            signet_boot_button_init(&button);
        }
        bool pressed = gpio_get_level(GPIO_NUM_0) == 0;
        uint32_t hold_ms =
            active ? SIGNET_BOOT_RESET_HOLD_MS : SIGNET_BOOT_SETUP_HOLD_MS;
        if (signet_boot_button_update_hold(&button, now, pressed, hold_ms)) {
            if (active) {
                ESP_LOGW(TAG, "BOOT held 8 s; requesting factory reset");
                signet_net_request_factory_reset();
            } else {
                ESP_LOGW(TAG, "BOOT held 3 s; requesting setup mode");
                signet_boot_request_setup();
            }
        }
    }
}

void signet_net_start_boot_watch(void)
{
    if (s_boot_watch_started) return;
    if (xTaskCreate(boot_watch_task, "signet_boot", 2048, NULL, 4, NULL) == pdPASS)
        s_boot_watch_started = true;
}

static void reboot_timer_cb(void *arg)
{
    (void)arg;
    if (factory_reset_takes_priority()) return;
    esp_restart();
}

void signet_net_schedule_reboot(uint32_t delay_ms)
{
    if (factory_reset_takes_priority()) return;
    if (!s_reboot_timer) {
        const esp_timer_create_args_t args = {
            .callback = reboot_timer_cb,
            .name = "signet_reboot",
        };
        if (esp_timer_create(&args, &s_reboot_timer) != ESP_OK) {
            if (!factory_reset_takes_priority()) esp_restart();
            return;
        }
    }
    esp_timer_stop(s_reboot_timer);
    if (factory_reset_takes_priority()) return;
    if (esp_timer_start_once(s_reboot_timer, (uint64_t)delay_ms * 1000ULL) != ESP_OK &&
        !factory_reset_takes_priority())
        esp_restart();
}

static void factory_reset_timer_cb(void *arg)
{
    (void)arg;
    signet_net_request_factory_reset();
}

void signet_net_schedule_factory_reset(uint32_t delay_ms)
{
    s_factory_reset_priority = true;
    cancel_reboot_timer();
    if (!s_factory_reset_timer) {
        const esp_timer_create_args_t args = {
            .callback = factory_reset_timer_cb,
            .name = "signet_factory_reset",
        };
        if (esp_timer_create(&args, &s_factory_reset_timer) != ESP_OK) {
            signet_net_request_factory_reset();
            return;
        }
    }
    esp_timer_stop(s_factory_reset_timer);
    if (esp_timer_start_once(s_factory_reset_timer,
                             (uint64_t)delay_ms * 1000ULL) != ESP_OK) {
        signet_net_request_factory_reset();
    }
}

void signet_net_request_config_apply(void)
{
    __atomic_store_n(&s_apply_not_before_ms, now_ms() + 250,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&s_apply_requested, true, __ATOMIC_RELEASE);
}

bool signet_net_begin_config_update(void)
{
    bool ok = false;
    portENTER_CRITICAL(&s_lifecycle_lock);
    if (!s_handoff_in_progress) {
        s_config_updates++;
        ok = true;
    }
    portEXIT_CRITICAL(&s_lifecycle_lock);
    return ok;
}

void signet_net_end_config_update(void)
{
    portENTER_CRITICAL(&s_lifecycle_lock);
    if (s_config_updates > 0) s_config_updates--;
    portEXIT_CRITICAL(&s_lifecycle_lock);
}

static bool config_update_in_progress(void)
{
    portENTER_CRITICAL(&s_lifecycle_lock);
    bool busy = s_handoff_in_progress || s_config_updates > 0;
    portEXIT_CRITICAL(&s_lifecycle_lock);
    return busy;
}

static bool setup_handoff_claim(void)
{
    bool ok = false;
    portENTER_CRITICAL(&s_lifecycle_lock);
    if (!s_handoff_in_progress && s_config_updates == 0 &&
        !__atomic_load_n(&s_apply_requested, __ATOMIC_ACQUIRE)) {
        s_handoff_in_progress = true;
        ok = true;
    }
    portEXIT_CRITICAL(&s_lifecycle_lock);
    return ok;
}

static void setup_handoff_release(bool completed)
{
    portENTER_CRITICAL(&s_lifecycle_lock);
    s_handoff_in_progress = completed;
    portEXIT_CRITICAL(&s_lifecycle_lock);
}

esp_err_t signet_net_start_setup(const signet_config_t *existing, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (s_active) return ESP_OK;
    esp_err_t err = signet_softap_start(existing, NULL);
    if (err != ESP_OK) goto fail;
    err = signet_captive_dns_start();
    if (err != ESP_OK) goto fail;
    err = signet_http_portal_start(existing);
    if (err != ESP_OK) goto fail;

    s_active = true;
    char cfg_err[48];
    bool existing_valid = existing &&
        signet_config_validate(existing, cfg_err, sizeof cfg_err) == SIGNET_CFG_OK;
    /* Fresh/invalid configs and browser-login configs auto-close the AP once
     * online; forced/recovery setup with a valid non-login config keeps the AP
     * open until the user saves a new configuration. */
    s_setup_autoclose = !existing_valid ||
        (existing->vpn_enabled && existing->vpn_auth_key[0] == '\0');
    s_setup_vpn_enabled = false;
    __atomic_store_n(&s_apply_requested, false, __ATOMIC_RELEASE);
    portENTER_CRITICAL(&s_lifecycle_lock);
    s_handoff_in_progress = false;
    portEXIT_CRITICAL(&s_lifecycle_lock);
    signet_ui_set_system_state(SIGNET_STATE_SETUP);
    notify(SIGNET_STATE_SETUP);
    ESP_LOGI(TAG, "setup portal active at http://192.168.4.1");

    if (existing_valid) {
        s_setup_vpn_enabled = existing->vpn_enabled;
        esp_err_t serr = signet_net_start_station(existing, 0);
        if (serr != ESP_OK) {
            ESP_LOGW(TAG, "setup station start failed: %s", esp_err_to_name(serr));
        }
    }
    return ESP_OK;

fail:
    signet_http_portal_stop();
    signet_captive_dns_stop();
    signet_softap_stop();
    return err;
}

void signet_net_stop_setup(void)
{
    if (!s_active) return;
    s_active = false;
    s_setup_autoclose = false;
    s_setup_vpn_enabled = false;
    __atomic_store_n(&s_apply_requested, false, __ATOMIC_RELEASE);
    portENTER_CRITICAL(&s_lifecycle_lock);
    s_handoff_in_progress = false;
    portEXIT_CRITICAL(&s_lifecycle_lock);
    signet_http_portal_stop();
    signet_captive_dns_stop();
    signet_softap_stop();
}

void signet_net_service_step(void)
{
    if (!s_active) return;
    if (factory_reset_takes_priority() || s_setup_requested) return;
    bool pending = __atomic_exchange_n(&s_apply_requested, false,
                                       __ATOMIC_ACQ_REL);
    if (pending &&
        (int32_t)(now_ms() -
                  __atomic_load_n(&s_apply_not_before_ms, __ATOMIC_ACQUIRE)) < 0) {
        /* A newer request arrived with a later not-before time; keep the
         * pending flag latched and skip auto-close in this step. */
        __atomic_store_n(&s_apply_requested, true, __ATOMIC_RELEASE);
        return;
    }
    if (pending) {
        signet_config_t cfg;
        char cfg_err[48];
        esp_err_t err = signet_config_nvs_load(&cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "live apply: config load failed: %s",
                     esp_err_to_name(err));
            return;
        }
        if (signet_config_validate(&cfg, cfg_err, sizeof cfg_err) != SIGNET_CFG_OK) {
            ESP_LOGE(TAG, "live apply: invalid saved config: %s", cfg_err);
            signet_portal_secure_zero(&cfg, sizeof cfg);
            return;
        }
        signet_net_stop_station();
        err = signet_softap_apply_ap_config(&cfg);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "live apply: setup AP config failed: %s",
                     esp_err_to_name(err));
        }
        err = signet_net_start_station(&cfg, 0);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "live apply: station start failed: %s",
                     esp_err_to_name(err));
        }
        signet_http_portal_set_base_config(&cfg);
        s_setup_vpn_enabled = cfg.vpn_enabled;
        s_setup_autoclose = true;
        signet_led_set_brightness_percent(cfg.led_brightness);
        signet_portal_secure_zero(&cfg, sizeof cfg);
    }

    if (s_setup_autoclose &&
        !__atomic_load_n(&s_apply_requested, __ATOMIC_ACQUIRE) &&
        !config_update_in_progress()) {
        signet_net_status_t status;
        signet_net_get_station_status(&status);
        if (signet_net_logic_setup_ready(status.wifi, s_setup_vpn_enabled,
                                         status.vpn)) {
            if (!setup_handoff_claim()) return;
            esp_err_t derr = signet_softap_disable_ap();
            if (derr == ESP_OK) {
                s_active = false;
                s_setup_autoclose = false;
                s_setup_vpn_enabled = false;
                __atomic_store_n(&s_apply_requested, false, __ATOMIC_RELEASE);
                signet_http_portal_stop();
                signet_captive_dns_stop();
                signet_net_publish_status();
                setup_handoff_release(true);
            } else {
                setup_handoff_release(false);
                ESP_LOGW(TAG, "setup AP disable failed: %s; retrying",
                         esp_err_to_name(derr));
            }
        }
    }
}

bool signet_net_setup_active(void)
{
    return s_active;
}

static bool nvs_partition_is_erased(void)
{
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NULL);
    if (!part) return false;
    uint8_t buf[256];
    for (size_t off = 0; off < part->size; off += sizeof buf) {
        size_t chunk = part->size - off;
        if (chunk > sizeof buf) chunk = sizeof buf;
        if (esp_partition_read(part, off, buf, chunk) != ESP_OK) return false;
        for (size_t i = 0; i < chunk; i++) {
            if (buf[i] != 0xFF) return false;
        }
    }
    return true;
}

void signet_net_perform_factory_reset(void)
{
    ESP_LOGW(TAG, "factory reset: stopping networking and erasing NVS");
    s_factory_reset_priority = true;
    cancel_reboot_timer();
    cancel_factory_reset_timer();
    signet_net_stop_station();
    signet_net_stop_setup();
    signet_http_portal_stop();
    signet_https_portal_stop();
    signet_captive_dns_stop();
    signet_softap_stop();
    signet_cert_quiesce_for_reset();
    signet_factory_reset_retry_t retry;
    signet_factory_reset_retry_init(&retry);
    for (;;) {
        esp_err_t err = nvs_flash_erase();
        bool erase_ok = (err == ESP_OK);
        bool verify_ok = false;
        if (erase_ok) {
            verify_ok = nvs_partition_is_erased();
            if (!verify_ok) {
                ESP_LOGE(TAG, "factory reset NVS erase verification failed");
            }
        } else {
            ESP_LOGE(TAG, "factory reset NVS erase failed: %s",
                     esp_err_to_name(err));
        }
        if (signet_factory_reset_ready_to_restart(&retry, erase_ok, verify_ok))
            break;
        uint32_t delay_ms = signet_factory_reset_retry_delay_ms(&retry);
        ESP_LOGE(TAG, "factory reset incomplete; retrying NVS erase in %u ms",
                 (unsigned)delay_ms);
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}
