#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define SIGNET_CFG_SCHEMA_VERSION 5
#define SIGNET_SETUP_AP_DEFAULT_PASSPHRASE "signetone-setup"
#define SIGNET_WIFI_SSID_MAX 32
#define SIGNET_WIFI_PASS_MAX 64
#define SIGNET_WIFI_IDENTITY_MAX 64
#define SIGNET_WIFI_MAX_NETWORKS 8
#define SIGNET_HOSTNAME_MAX 32
#define SIGNET_VPN_KEY_MAX 128
#define SIGNET_VPN_URL_MAX 128
#define SIGNET_VPN_PUBKEY_MAX 64
#define SIGNET_VPN_HOSTNAME_MAX 64

typedef enum {
    SIGNET_CFG_OK = 0,
    SIGNET_CFG_ERR_INVALID,
    SIGNET_CFG_ERR_JSON,
    SIGNET_CFG_ERR_RANGE,
    SIGNET_CFG_ERR_UNSUPPORTED,
} signet_cfg_err_t;

typedef enum {
    SIGNET_WIFI_SECURITY_OPEN = 0,
    SIGNET_WIFI_SECURITY_OWE,
    SIGNET_WIFI_SECURITY_WPA2_PSK,
    SIGNET_WIFI_SECURITY_WPA3_PSK,
    SIGNET_WIFI_SECURITY_WPA2_ENTERPRISE,
    SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE,
} signet_wifi_security_t;

typedef enum {
    SIGNET_AP_SECURITY_WPA2_PSK = 0,
    SIGNET_AP_SECURITY_WPA2_WPA3_PSK,
    SIGNET_AP_SECURITY_WPA3_PSK,
} signet_ap_security_t;

typedef struct {
    char ssid[SIGNET_WIFI_SSID_MAX + 1];
    char password[SIGNET_WIFI_PASS_MAX + 1];
    char identity[SIGNET_WIFI_IDENTITY_MAX + 1];
    uint8_t security; /* signet_wifi_security_t */
} signet_wifi_network_t;

typedef struct {
    uint16_t schema_version;
    uint8_t wifi_count;
    signet_wifi_network_t wifi_networks[SIGNET_WIFI_MAX_NETWORKS];
    char hostname[SIGNET_HOSTNAME_MAX + 1];
    bool vpn_enabled;
    char vpn_auth_key[SIGNET_VPN_KEY_MAX + 1];
    char vpn_control_url[SIGNET_VPN_URL_MAX + 1];
    char vpn_control_public_key[SIGNET_VPN_PUBKEY_MAX + 1];
    char vpn_hostname[SIGNET_VPN_HOSTNAME_MAX + 1];
    bool web_https;
    bool web_tailnet_only;
    bool same_user_only;
    uint8_t led_brightness;
    bool quiet_enabled;
    uint32_t quiet_grace_seconds;
    char setup_ap_ssid[SIGNET_WIFI_SSID_MAX + 1];
    char setup_ap_password[SIGNET_WIFI_PASS_MAX + 1];
    uint8_t setup_ap_security; /* signet_ap_security_t */
} signet_config_t;

const char *signet_wifi_security_name(uint8_t security);
bool signet_wifi_security_parse(const char *name, uint8_t *out);
uint8_t signet_wifi_security_from_auth(int authmode);
const char *signet_ap_security_name(uint8_t security);
bool signet_ap_security_parse(const char *name, uint8_t *out);

void signet_config_defaults(signet_config_t *out);
signet_cfg_err_t signet_config_validate(const signet_config_t *cfg, char *err, size_t err_cap);
signet_cfg_err_t signet_config_apply_json(signet_config_t *cfg, const char *json, size_t len,
                                      char *err, size_t err_cap);
size_t signet_config_public_json(const signet_config_t *cfg, char *out, size_t cap);
esp_err_t signet_config_nvs_load(signet_config_t *out);
esp_err_t signet_config_nvs_save(const signet_config_t *cfg);
