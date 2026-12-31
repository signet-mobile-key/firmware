#include "net_internal.h"

#include <string.h>
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/ip4_addr.h"
#include "signet_net_logic.h"
#include "sdkconfig.h"

static bool s_netif_ready;
static bool s_wifi_ready;
static bool s_ap_started;
static esp_netif_t *s_ap_netif;
static char s_ssid[SIGNET_WIFI_SSID_MAX + 1];
static char s_applied_ssid[SIGNET_WIFI_SSID_MAX + 1];
static char s_applied_password[SIGNET_WIFI_PASS_MAX + 1];
static uint8_t s_applied_security;

static bool bounded_str_len(const char *s, size_t cap, size_t *out_len)
{
    if (!s || cap == 0) return false;
    const char *nul = memchr(s, '\0', cap);
    if (!nul) return false;
    *out_len = (size_t)(nul - s);
    return true;
}

static bool setup_ap_fields_valid(const signet_config_t *cfg)
{
    if (!cfg) return false;
    size_t ssid_len = 0;
    if (!bounded_str_len(cfg->setup_ap_ssid, sizeof cfg->setup_ap_ssid, &ssid_len) ||
        ssid_len > SIGNET_WIFI_SSID_MAX) {
        return false;
    }
    for (size_t i = 0; i < ssid_len; i++) {
        unsigned char c = (unsigned char)cfg->setup_ap_ssid[i];
        if (c < 0x20 || c > 0x7e) return false;
    }
    size_t pass_len = 0;
    if (!bounded_str_len(cfg->setup_ap_password, sizeof cfg->setup_ap_password, &pass_len) ||
        pass_len < 8 || pass_len > 63) {
        return false;
    }
    for (size_t i = 0; i < pass_len; i++) {
        unsigned char c = (unsigned char)cfg->setup_ap_password[i];
        if (c < 0x20 || c > 0x7e) return false;
    }
    return cfg->setup_ap_security <= SIGNET_AP_SECURITY_WPA3_PSK;
}

static esp_err_t build_ap_config(const signet_config_t *cfg, wifi_config_t *wc,
                                 char resolved[SIGNET_WIFI_SSID_MAX + 1])
{
    size_t psk_len = 0;
    if (!bounded_str_len(cfg->setup_ap_password, sizeof cfg->setup_ap_password, &psk_len) ||
        psk_len < 8 || psk_len > 63) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < psk_len; i++) {
        unsigned char c = (unsigned char)cfg->setup_ap_password[i];
        if (c < 0x20 || c > 0x7e) return ESP_ERR_INVALID_ARG;
    }
    memset(wc, 0, sizeof *wc);
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_AP, mac);
    signet_net_resolve_setup_ssid(mac, cfg->setup_ap_ssid, resolved);
    size_t ssid_len = strlen(resolved);
    if (ssid_len > sizeof wc->ap.ssid) ssid_len = sizeof wc->ap.ssid;
    memcpy(wc->ap.ssid, resolved, ssid_len);
    wc->ap.ssid_len = (uint8_t)ssid_len;
    /* psk_len is validated as 8..63 printable ASCII above. */
    memcpy(wc->ap.password, cfg->setup_ap_password, psk_len);
    wc->ap.password[psk_len] = '\0';
    wc->ap.channel = 1;
    wc->ap.max_connection = 4;
    switch (cfg->setup_ap_security) {
    case SIGNET_AP_SECURITY_WPA2_PSK:
        wc->ap.authmode = WIFI_AUTH_WPA2_PSK;
        wc->ap.pmf_cfg.capable = true;
        wc->ap.pmf_cfg.required = false;
        break;
    case SIGNET_AP_SECURITY_WPA2_WPA3_PSK:
        wc->ap.authmode = WIFI_AUTH_WPA2_WPA3_PSK;
        wc->ap.pmf_cfg.capable = true;
        wc->ap.pmf_cfg.required = true;
        break;
    case SIGNET_AP_SECURITY_WPA3_PSK:
        wc->ap.authmode = WIFI_AUTH_WPA3_PSK;
        wc->ap.pmf_cfg.capable = true;
        wc->ap.pmf_cfg.required = true;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

esp_err_t signet_softap_start(const signet_config_t *existing, const char **ssid_out)
{
    if (s_ap_started) {
        if (ssid_out) *ssid_out = s_ssid;
        return ESP_OK;
    }
    signet_config_t defaults;
    const signet_config_t *cfg = existing;
    if (!cfg || (signet_config_validate(cfg, NULL, 0) != SIGNET_CFG_OK &&
                 !setup_ap_fields_valid(cfg))) {
        signet_config_defaults(&defaults);
        cfg = &defaults;
    }
    size_t psk_len = 0;
    if (!bounded_str_len(cfg->setup_ap_password, sizeof cfg->setup_ap_password, &psk_len) ||
        psk_len < 8 || psk_len > 63) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < psk_len; i++) {
        unsigned char c = (unsigned char)cfg->setup_ap_password[i];
        if (c < 0x20 || c > 0x7e) return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = ESP_OK;
    if (!s_netif_ready) {
        err = esp_netif_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
        err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
        s_ap_netif = esp_netif_create_default_wifi_ap();
        if (!s_ap_netif) return ESP_ERR_NO_MEM;
        /* The station netif must exist before Wi-Fi starts in APSTA mode so
         * the default STA_START handler initializes and starts it. */
        esp_netif_t *sta_netif = esp_netif_create_default_wifi_sta();
        if (!sta_netif) return ESP_ERR_NO_MEM;
        s_netif_ready = true;
    }
    if (!s_wifi_ready) {
        wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
        err = esp_wifi_init(&init);
        if (err != ESP_OK) return err;
        s_wifi_ready = true;
    }

    wifi_config_t wc;
    err = build_ap_config(cfg, &wc, s_ssid);
    if (err != ESP_OK) return err;

    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &wc);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err != ESP_OK) return err;

    /* Keep the SoftAP address explicit so the portal URL is stable. */
    esp_netif_ip_info_t ip;
    memset(&ip, 0, sizeof ip);
    IP4_ADDR(&ip.ip, 192, 168, 4, 1);
    IP4_ADDR(&ip.gw, 192, 168, 4, 1);
    IP4_ADDR(&ip.netmask, 255, 255, 255, 0);
    esp_netif_dhcps_stop(s_ap_netif);
    esp_netif_set_ip_info(s_ap_netif, &ip);
    esp_netif_dhcps_start(s_ap_netif);

    s_ap_started = true;
    memcpy(s_applied_ssid, cfg->setup_ap_ssid, sizeof s_applied_ssid);
    s_applied_ssid[sizeof s_applied_ssid - 1] = '\0';
    memcpy(s_applied_password, cfg->setup_ap_password, sizeof s_applied_password);
    s_applied_password[sizeof s_applied_password - 1] = '\0';
    s_applied_security = cfg->setup_ap_security;
    if (ssid_out) *ssid_out = s_ssid;
    return ESP_OK;
}

esp_err_t signet_softap_apply_ap_config(const signet_config_t *cfg)
{
    if (!setup_ap_fields_valid(cfg)) return ESP_ERR_INVALID_ARG;
    if (!s_ap_started) return ESP_OK;
    wifi_config_t wc;
    char resolved[SIGNET_WIFI_SSID_MAX + 1];
    esp_err_t err = build_ap_config(cfg, &wc, resolved);
    if (err != ESP_OK) return err;
    bool changed = strcmp(cfg->setup_ap_ssid, s_applied_ssid) != 0 ||
                   strcmp(cfg->setup_ap_password, s_applied_password) != 0 ||
                   cfg->setup_ap_security != s_applied_security;
    if (!changed) return ESP_OK;
    err = esp_wifi_set_config(WIFI_IF_AP, &wc);
    if (err != ESP_OK) return err;
    memcpy(s_ssid, resolved, sizeof s_ssid);
    s_ssid[sizeof s_ssid - 1] = '\0';
    memcpy(s_applied_ssid, cfg->setup_ap_ssid, sizeof s_applied_ssid);
    s_applied_ssid[sizeof s_applied_ssid - 1] = '\0';
    memcpy(s_applied_password, cfg->setup_ap_password, sizeof s_applied_password);
    s_applied_password[sizeof s_applied_password - 1] = '\0';
    s_applied_security = cfg->setup_ap_security;
    return ESP_OK;
}

esp_err_t signet_softap_disable_ap(void)
{
    if (!s_ap_started) return ESP_OK;
    if (s_ap_netif) esp_netif_dhcps_stop(s_ap_netif);
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        if (s_ap_netif) esp_netif_dhcps_start(s_ap_netif);
        return err;
    }
    s_ap_started = false;
    return ESP_OK;
}

esp_err_t signet_softap_stop(void)
{
    s_ap_started = false;
    if (s_wifi_ready) {
        esp_wifi_stop();
        esp_wifi_deinit();
        s_wifi_ready = false;
    }
    s_applied_ssid[0] = '\0';
    s_applied_password[0] = '\0';
    s_applied_security = 0;
    return ESP_OK;
}
