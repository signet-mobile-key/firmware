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
static char s_ssid[20];

esp_err_t signet_softap_start(const signet_config_t *existing, const char **ssid_out)
{
    (void)existing;
    if (s_ap_started) {
        if (ssid_out) *ssid_out = s_ssid;
        return ESP_OK;
    }
    static const char setup_psk[] = CONFIG_SIGNET_SETUP_AP_PASSPHRASE;
    size_t psk_len = sizeof(setup_psk) - 1;
    if (psk_len < 8 || psk_len > 63) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < psk_len; i++) {
        unsigned char c = (unsigned char)setup_psk[i];
        if (c < 0x20 || c >= 0x7f) return ESP_ERR_INVALID_ARG;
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
    memset(&wc, 0, sizeof wc);
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_AP, mac);
    signet_net_format_setup_ssid(mac, s_ssid);
    strlcpy((char *)wc.ap.ssid, s_ssid, sizeof wc.ap.ssid);
    wc.ap.ssid_len = (uint8_t)strlen(s_ssid);
    /* psk_len is validated as 8..63 printable ASCII above. */
    memcpy(wc.ap.password, setup_psk, psk_len);
    wc.ap.password[psk_len] = '\0';
    wc.ap.channel = 1;
    wc.ap.max_connection = 4;
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    wc.ap.pmf_cfg.capable = true;
    wc.ap.pmf_cfg.required = false;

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
    if (ssid_out) *ssid_out = s_ssid;
    return ESP_OK;
}

esp_err_t signet_softap_stop(void)
{
    if (!s_ap_started) return ESP_OK;
    s_ap_started = false;
    if (s_wifi_ready) esp_wifi_stop();
    return ESP_OK;
}
