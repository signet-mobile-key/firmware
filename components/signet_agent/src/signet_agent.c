#include "signet_agent.h"

#include "signet_agent_session.h"
#include "signet_usb_hid.h"
#include "signet_ui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "mbedtls/sha256.h"

static const char *TAG = "signet_agent";

static signet_agent_session_t s_session;
static bool s_initialized;
static bool s_hid_ready;
static bool s_overlay_active;
static uint32_t s_epoch;
static uint32_t s_timer_epoch;
static esp_timer_handle_t s_release_timer;
static signet_agent_phase_t s_last_phase;

static bool runtime_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    return mbedtls_sha256(data, len, out, 0) == 0;
}

static void cancel_release_timer(void)
{
    if (s_release_timer != NULL) {
        (void)esp_timer_stop(s_release_timer);
    }
}

static void release_overlay(void)
{
    if (__atomic_exchange_n(&s_overlay_active, false, __ATOMIC_ACQ_REL)) {
        signet_ui_release_to_system();
    }
}

static void release_timer_cb(void *arg)
{
    (void)arg;
    uint32_t expected = __atomic_load_n(&s_timer_epoch, __ATOMIC_ACQUIRE);
    uint32_t current = __atomic_load_n(&s_epoch, __ATOMIC_ACQUIRE);
    if (expected == 0 || expected != current) {
        return;
    }
    __atomic_store_n(&s_timer_epoch, 0, __ATOMIC_RELEASE);
    release_overlay();
}

static void set_agent_overlay(signet_state_id_t state)
{
    __atomic_store_n(&s_overlay_active, true, __ATOMIC_RELEASE);
    signet_ui_set_state(state);
}

static void runtime_phase(void *ctx, signet_agent_phase_t phase)
{
    (void)ctx;
    s_last_phase = phase;
    switch (phase) {
    case SIGNET_AGENT_PHASE_WAIT_KEY:
        set_agent_overlay(SIGNET_STATE_AGENT_WAIT_KEY);
        break;
    case SIGNET_AGENT_PHASE_WAIT_TOUCH:
        set_agent_overlay(SIGNET_STATE_AGENT_WAIT_TOUCH);
        break;
    case SIGNET_AGENT_PHASE_SIGNED:
        set_agent_overlay(SIGNET_STATE_AGENT_SIGNED);
        break;
    case SIGNET_AGENT_PHASE_ERROR:
        set_agent_overlay(SIGNET_STATE_AGENT_ERROR);
        break;
    case SIGNET_AGENT_PHASE_IDLE:
        cancel_release_timer();
        __atomic_store_n(&s_timer_epoch, 0, __ATOMIC_RELEASE);
        release_overlay();
        break;
    default:
        break;
    }
}

static void schedule_release(uint32_t delay_ms, uint32_t epoch)
{
    if (s_release_timer == NULL) {
        const esp_timer_create_args_t args = {
            .callback = release_timer_cb,
            .name = "signet_agent_ui",
        };
        if (esp_timer_create(&args, &s_release_timer) != ESP_OK) {
            s_release_timer = NULL;
            ESP_LOGW(TAG, "UI release timer unavailable");
            return;
        }
    }
    cancel_release_timer();
    __atomic_store_n(&s_timer_epoch, epoch, __ATOMIC_RELEASE);
    if (esp_timer_start_once(s_release_timer,
                             (uint64_t)delay_ms * 1000ULL) != ESP_OK) {
        ESP_LOGW(TAG, "could not schedule UI release");
    }
}

esp_err_t signet_agent_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    signet_agent_session_init(&s_session, NULL, NULL, runtime_sha256,
                            runtime_phase, NULL);
    s_initialized = true;
    if (signet_usb_hid_init()) {
        s_session.hid = signet_usb_hid_ops();
        s_session.hid_ctx = signet_usb_hid_ctx();
        s_hid_ready = true;
    } else {
        ESP_LOGW(TAG, "USB HID init failed; will retry on agent request");
    }
    return ESP_OK;
}

bool signet_agent_handle_http_request(const uint8_t *req, size_t req_len,
                                    uint8_t *resp, size_t resp_cap,
                                    size_t *resp_len)
{
    if (req == NULL || req_len > SIGNET_AGENT_MAX_MESSAGE) {
        return false;
    }
    if (resp == NULL || resp_len == NULL || resp_cap < 5) {
        return false;
    }
    *resp_len = 0;

    if (!s_initialized && signet_agent_init() != ESP_OK) {
        return false;
    }

    uint32_t epoch = __atomic_add_fetch(&s_epoch, 1, __ATOMIC_ACQ_REL);
    __atomic_store_n(&s_timer_epoch, 0, __ATOMIC_RELEASE);
    cancel_release_timer();

    if (!s_hid_ready) {
        if (signet_usb_hid_init()) {
            s_session.hid = signet_usb_hid_ops();
            s_session.hid_ctx = signet_usb_hid_ctx();
            s_hid_ready = true;
        } else {
            s_session.hid = NULL;
            s_session.hid_ctx = NULL;
        }
    }

    s_last_phase = SIGNET_AGENT_PHASE_IDLE;
    bool ok = signet_agent_session_handle(&s_session, req, req_len, resp,
                                        resp_cap, resp_len);
    if (__atomic_load_n(&s_overlay_active, __ATOMIC_ACQUIRE)) {
        uint32_t delay_ms = 1500;
        if (s_last_phase == SIGNET_AGENT_PHASE_SIGNED) {
            delay_ms = 1200;
        }
        schedule_release(delay_ms, epoch);
    }
    return ok;
}

bool signet_agent_present(void)
{
    return signet_usb_hid_present();
}
