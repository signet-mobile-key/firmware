#include "signet_vpn.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "microlink.h"

/* MicroLink's OTA rollback guard (declared in microlink_internal.h). */
void ml_ota_confirm(void);

static const char *TAG = "signet_vpn";

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
/* s_ml_mutex serialises access to the MicroLink handle against teardown. */
static SemaphoreHandle_t s_ml_mutex;
static TaskHandle_t s_task;
static microlink_t *s_ml;
static signet_config_t s_cfg;
static signet_vpn_state_cb_t s_cb;
static void *s_cb_ctx;
static volatile bool s_stop_req;
static volatile signet_vpn_state_t s_state = SIGNET_VPN_STOPPED;
static char s_v4[16];
static char s_v6[64];
static char s_login_url[SIGNET_VPN_LOGIN_URL_MAX];
static char s_fqdn[SIGNET_VPN_FQDN_MAX];
static char s_cert_domain[SIGNET_VPN_FQDN_MAX];

/* Kept alive for the lifetime of microlink_init(). */
static char s_device_name[65];
static char s_ctrl_host[96];
static uint8_t s_ctrl_key[32];
static bool s_has_ctrl_key;

static void clear_addresses_locked(void)
{
    s_v4[0] = '\0';
    s_v6[0] = '\0';
}

static void clear_login_url_locked(void)
{
    s_login_url[0] = '\0';
}

static bool login_url_pending(void)
{
    portENTER_CRITICAL(&s_lock);
    bool pending = s_login_url[0] != '\0';
    portEXIT_CRITICAL(&s_lock);
    return pending;
}

static void update_state(signet_vpn_state_t state, const char *error)
{
    char errbuf[96];
    signet_vpn_state_cb_t cb;
    void *ctx;

    snprintf(errbuf, sizeof errbuf, "%s", error ? error : "");
    portENTER_CRITICAL(&s_lock);
    s_state = state;
    if (state != SIGNET_VPN_CONNECTED) {
        clear_addresses_locked();
    }
    if (state == SIGNET_VPN_ERROR || state == SIGNET_VPN_STOPPED) {
        clear_login_url_locked();
    }
    cb = s_cb;
    ctx = s_cb_ctx;
    portEXIT_CRITICAL(&s_lock);

    if (cb) {
        if (state == SIGNET_VPN_ERROR) cb(state, errbuf, ctx);
        else cb(state, NULL, ctx);
    }
}

static void vpn_state_cb(microlink_t *ml, microlink_state_t state, void *user_data)
{
    (void)user_data;
    switch (state) {
    case ML_STATE_CONNECTED: {
        uint32_t v4 = microlink_get_vpn_ip(ml);
        uint8_t v6[16];
        bool has_v6 = microlink_get_vpn_ip6(ml, v6);
        char v4buf[16] = {0};
        char v6buf[64] = {0};
        if (v4 != 0) {
            snprintf(v4buf, sizeof v4buf, "%u.%u.%u.%u",
                     (unsigned)((v4 >> 24) & 0xff), (unsigned)((v4 >> 16) & 0xff),
                     (unsigned)((v4 >> 8) & 0xff), (unsigned)(v4 & 0xff));
        }
        if (has_v6 && !inet_ntop(AF_INET6, v6, v6buf, sizeof v6buf)) {
            has_v6 = false;
        }
        if (v4 == 0 && !has_v6) {
            update_state(SIGNET_VPN_ERROR, "No tunnel address (IPv4 or IPv6) assigned");
            return;
        }
        portENTER_CRITICAL(&s_lock);
        snprintf(s_v4, sizeof s_v4, "%s", v4buf);
        snprintf(s_v6, sizeof s_v6, "%s", v6buf);
        clear_login_url_locked();
        s_state = SIGNET_VPN_CONNECTED;
        signet_vpn_state_cb_t cb = s_cb;
        void *ctx = s_cb_ctx;
        portEXIT_CRITICAL(&s_lock);
        if (cb) cb(SIGNET_VPN_CONNECTED, NULL, ctx);
        return;
    }
    case ML_STATE_ERROR:
        update_state(SIGNET_VPN_ERROR, "VPN connection failed");
        return;
    case ML_STATE_AUTH_FAILED:
        update_state(SIGNET_VPN_ERROR, "VPN authentication failed (revoked or expired key)");
        return;
    case ML_STATE_NEEDS_LOGIN: {
        char url[SIGNET_VPN_LOGIN_URL_MAX];
        if (microlink_get_auth_url(ml, url, sizeof url) == ESP_OK) {
            portENTER_CRITICAL(&s_lock);
            snprintf(s_login_url, sizeof s_login_url, "%s", url);
            portEXIT_CRITICAL(&s_lock);
        }
        update_state(SIGNET_VPN_NEEDS_LOGIN, NULL);
        return;
    }
    case ML_STATE_RECONNECTING:
        /* Keep the login pending state while MicroLink repeats Followup. */
        update_state(login_url_pending() ? SIGNET_VPN_NEEDS_LOGIN : SIGNET_VPN_CONNECTING,
                     NULL);
        return;
    case ML_STATE_IDLE:
    case ML_STATE_WIFI_WAIT:
    case ML_STATE_CONNECTING:
    case ML_STATE_REGISTERING:
    default:
        update_state(SIGNET_VPN_CONNECTING, NULL);
        return;
    }
}

static bool parse_key32(const char *text, uint8_t out[32])
{
    if (!text || strlen(text) != 64) return false;
    for (size_t i = 0; i < 32; i++) {
        int hi, lo;
        char a = text[i * 2], b = text[i * 2 + 1];
        if (a >= '0' && a <= '9') hi = a - '0';
        else if (a >= 'a' && a <= 'f') hi = a - 'a' + 10;
        else if (a >= 'A' && a <= 'F') hi = a - 'A' + 10;
        else return false;
        if (b >= '0' && b <= '9') lo = b - '0';
        else if (b >= 'a' && b <= 'f') lo = b - 'a' + 10;
        else if (b >= 'A' && b <= 'F') lo = b - 'A' + 10;
        else return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static bool host_from_url(const char *url, char *out, size_t cap)
{
    if (!url || url[0] == '\0') {
        out[0] = '\0';
        return true;
    }
    const char *p;
    if (strncmp(url, "https://", 8) == 0) p = url + 8;
    else if (strncmp(url, "http://", 7) == 0) p = url + 7;
    else return false;
    if (*p == '\0') return false;

    if (*p == '[') {
        p++;
        const char *end = strchr(p, ']');
        if (!end || end == p) return false;
        size_t n = (size_t)(end - p);
        if (n >= cap) return false;
        memcpy(out, p, n);
        out[n] = '\0';
        return true;
    }

    size_t n = 0;
    while (p[n] && p[n] != '/' && p[n] != ':' && p[n] != '?' && p[n] != '#') n++;
    if (n == 0 || n >= cap) return false;
    memcpy(out, p, n);
    out[n] = '\0';
    return true;
}

static void vpn_task(void *arg)
{
    (void)arg;

    update_state(SIGNET_VPN_CONNECTING, NULL);

    microlink_config_t mlc;
    memset(&mlc, 0, sizeof mlc);
    mlc.auth_key = s_cfg.vpn_auth_key[0] ? s_cfg.vpn_auth_key : NULL;
    mlc.device_name = s_device_name;
    mlc.enable_derp = true;
    mlc.enable_stun = true;
    mlc.enable_disco = true;
    mlc.max_peers = 8;
    mlc.wifi_tx_power_dbm = 0;
    mlc.priority_peer_ip = 0;
    mlc.ctrl_host = s_ctrl_host[0] ? s_ctrl_host : NULL;
    mlc.ctrl_noise_pubkey = s_has_ctrl_key ? s_ctrl_key : NULL;
    mlc.same_user_only = s_cfg.same_user_only;

    microlink_t *ml = microlink_init(&mlc);
    if (!ml) {
        update_state(SIGNET_VPN_ERROR, "VPN initialisation failed");
        goto finish;
    }

    xSemaphoreTake(s_ml_mutex, portMAX_DELAY);
    s_ml = ml;
    xSemaphoreGive(s_ml_mutex);

    microlink_set_state_callback(ml, vpn_state_cb, NULL);
    esp_err_t err = microlink_start(ml);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "microlink_start failed: %s", esp_err_to_name(err));
        update_state(SIGNET_VPN_ERROR, "VPN start failed");
        xSemaphoreTake(s_ml_mutex, portMAX_DELAY);
        s_ml = NULL;
        xSemaphoreGive(s_ml_mutex);
        microlink_destroy(ml);
        goto finish;
    }

    ESP_LOGI(TAG, "VPN task running");
    while (!s_stop_req) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    /* Detach the handle before stopping so public getters/set-dns cannot use
     * it while microlink_stop()/microlink_destroy() tear it down. Any in-flight
     * call holds s_ml_mutex until it returns. */
    xSemaphoreTake(s_ml_mutex, portMAX_DELAY);
    s_ml = NULL;
    xSemaphoreGive(s_ml_mutex);
    /* microlink_stop() joins all of its internal tasks. */
    microlink_stop(ml);
    microlink_destroy(ml);
    update_state(SIGNET_VPN_STOPPED, NULL);

finish:
    portENTER_CRITICAL(&s_lock);
    s_task = NULL;
    portEXIT_CRITICAL(&s_lock);
    vTaskDelete(NULL);
}

esp_err_t signet_vpn_start(const signet_config_t *cfg, signet_vpn_state_cb_t cb, void *ctx)
{
    char errmsg[64];
    if (!cfg || !cfg->vpn_enabled) return ESP_ERR_INVALID_ARG;
    if (signet_config_validate(cfg, errmsg, sizeof errmsg) != SIGNET_CFG_OK)
        return ESP_ERR_INVALID_ARG;

    portENTER_CRITICAL(&s_lock);
    bool busy = s_task != NULL;
    portEXIT_CRITICAL(&s_lock);
    if (busy) return ESP_ERR_INVALID_STATE;
    if (!s_ml_mutex) {
        s_ml_mutex = xSemaphoreCreateMutex();
        if (!s_ml_mutex) return ESP_ERR_NO_MEM;
    }

    s_has_ctrl_key = false;
    if (cfg->vpn_control_public_key[0]) {
        if (!parse_key32(cfg->vpn_control_public_key, s_ctrl_key)) {
            ESP_LOGE(TAG, "control public key must be 64 hexadecimal characters");
            return ESP_ERR_INVALID_ARG;
        }
        s_has_ctrl_key = true;
    }
    if (!host_from_url(cfg->vpn_control_url, s_ctrl_host, sizeof s_ctrl_host)) {
        ESP_LOGE(TAG, "invalid VPN control URL");
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(s_device_name, sizeof s_device_name, "%s",
             cfg->vpn_hostname[0] ? cfg->vpn_hostname : cfg->hostname);
    s_cfg = *cfg;
    s_cb = cb;
    s_cb_ctx = ctx;
    s_stop_req = false;
    portENTER_CRITICAL(&s_lock);
    s_state = SIGNET_VPN_CONNECTING;
    clear_addresses_locked();
    clear_login_url_locked();
    s_fqdn[0] = '\0';
    s_cert_domain[0] = '\0';
    portEXIT_CRITICAL(&s_lock);

    TaskHandle_t handle = NULL;
    vTaskSuspendAll();
    BaseType_t created = xTaskCreate(vpn_task, "signet_vpn", 8192, NULL, 5, &handle);
    if (created == pdPASS) s_task = handle;
    xTaskResumeAll();
    if (created != pdPASS) {
        update_state(SIGNET_VPN_ERROR, "VPN task allocation failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void signet_vpn_stop(void)
{
    portENTER_CRITICAL(&s_lock);
    s_stop_req = true;
    bool running = s_task != NULL;
    portEXIT_CRITICAL(&s_lock);
    if (!running) return;

    for (;;) {
        portENTER_CRITICAL(&s_lock);
        bool alive = s_task != NULL;
        portEXIT_CRITICAL(&s_lock);
        if (!alive) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

signet_vpn_state_t signet_vpn_get_state(void)
{
    portENTER_CRITICAL(&s_lock);
    signet_vpn_state_t st = s_state;
    portEXIT_CRITICAL(&s_lock);
    return st;
}

bool signet_vpn_get_ipv4(char out[16])
{
    if (!out) return false;
    portENTER_CRITICAL(&s_lock);
    bool ok = s_v4[0] != '\0';
    if (ok) snprintf(out, 16, "%s", s_v4);
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

bool signet_vpn_get_ipv6(char out[64])
{
    if (!out) return false;
    portENTER_CRITICAL(&s_lock);
    bool ok = s_v6[0] != '\0';
    if (ok) snprintf(out, 64, "%s", s_v6);
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

bool signet_vpn_get_login_url(char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    portENTER_CRITICAL(&s_lock);
    size_t n = strnlen(s_login_url, sizeof s_login_url);
    bool ok = n > 0 && n < cap;
    if (ok) {
        memcpy(out, s_login_url, n + 1);
    }
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

bool signet_vpn_get_fqdn(char *out, size_t cap)
{
    if (!out || cap == 0 || !s_ml_mutex) return false;
    xSemaphoreTake(s_ml_mutex, portMAX_DELAY);
    bool ok = s_ml && microlink_get_fqdn(s_ml, out, cap);
    xSemaphoreGive(s_ml_mutex);
    if (!ok) return false;
    portENTER_CRITICAL(&s_lock);
    snprintf(s_fqdn, sizeof s_fqdn, "%s", out);
    portEXIT_CRITICAL(&s_lock);
    return out[0] != '\0';
}

bool signet_vpn_get_cert_domain(char *out, size_t cap)
{
    if (!out || cap == 0 || !s_ml_mutex) return false;
    xSemaphoreTake(s_ml_mutex, portMAX_DELAY);
    bool ok = s_ml && microlink_get_cert_domain(s_ml, out, cap);
    xSemaphoreGive(s_ml_mutex);
    if (!ok) return false;
    portENTER_CRITICAL(&s_lock);
    snprintf(s_cert_domain, sizeof s_cert_domain, "%s", out);
    portEXIT_CRITICAL(&s_lock);
    return out[0] != '\0';
}

void signet_vpn_confirm_ota(void)
{
    ml_ota_confirm();
}

esp_err_t signet_vpn_set_dns(const char *name, const char *type, const char *value,
                           uint32_t timeout_ms)
{
    if (!name || !type || !value) return ESP_ERR_INVALID_ARG;
    if (!s_ml_mutex) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_ml_mutex, portMAX_DELAY);
    esp_err_t err = (s_ml != NULL)
                        ? microlink_set_dns(s_ml, name, type, value, timeout_ms)
                        : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(s_ml_mutex);
    return err;
}
