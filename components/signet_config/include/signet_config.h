#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define SIGNET_CFG_SCHEMA_VERSION 2
#define SIGNET_WIFI_SSID_MAX 32
#define SIGNET_WIFI_PASS_MAX 64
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

typedef struct {
    uint16_t schema_version;
    char wifi_ssid[SIGNET_WIFI_SSID_MAX + 1];
    char wifi_password[SIGNET_WIFI_PASS_MAX + 1];
    char hostname[SIGNET_HOSTNAME_MAX + 1];
    bool vpn_enabled;
    char vpn_auth_key[SIGNET_VPN_KEY_MAX + 1];
    char vpn_control_url[SIGNET_VPN_URL_MAX + 1];
    char vpn_control_public_key[SIGNET_VPN_PUBKEY_MAX + 1];
    char vpn_hostname[SIGNET_VPN_HOSTNAME_MAX + 1];
    bool web_https;
    bool web_tailnet_only;
    bool same_user_only;
} signet_config_t;

void signet_config_defaults(signet_config_t *out);
signet_cfg_err_t signet_config_validate(const signet_config_t *cfg, char *err, size_t err_cap);
signet_cfg_err_t signet_config_apply_json(signet_config_t *cfg, const char *json, size_t len,
                                      char *err, size_t err_cap);
size_t signet_config_public_json(const signet_config_t *cfg, char *out, size_t cap);
esp_err_t signet_config_nvs_load(signet_config_t *out);
esp_err_t signet_config_nvs_save(const signet_config_t *cfg);
