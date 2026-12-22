#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define MIRA_CFG_SCHEMA_VERSION 2
#define MIRA_WIFI_SSID_MAX 32
#define MIRA_WIFI_PASS_MAX 64
#define MIRA_HOSTNAME_MAX 32
#define MIRA_VPN_KEY_MAX 128
#define MIRA_VPN_URL_MAX 128
#define MIRA_VPN_PUBKEY_MAX 64
#define MIRA_VPN_HOSTNAME_MAX 64

typedef enum {
    MIRA_CFG_OK = 0,
    MIRA_CFG_ERR_INVALID,
    MIRA_CFG_ERR_JSON,
    MIRA_CFG_ERR_RANGE,
    MIRA_CFG_ERR_UNSUPPORTED,
} mira_cfg_err_t;

typedef struct {
    uint16_t schema_version;
    char wifi_ssid[MIRA_WIFI_SSID_MAX + 1];
    char wifi_password[MIRA_WIFI_PASS_MAX + 1];
    char hostname[MIRA_HOSTNAME_MAX + 1];
    bool vpn_enabled;
    char vpn_auth_key[MIRA_VPN_KEY_MAX + 1];
    char vpn_control_url[MIRA_VPN_URL_MAX + 1];
    char vpn_control_public_key[MIRA_VPN_PUBKEY_MAX + 1];
    char vpn_hostname[MIRA_VPN_HOSTNAME_MAX + 1];
    bool web_https;
    bool web_tailnet_only;
    bool same_user_only;
} mira_config_t;

void mira_config_defaults(mira_config_t *out);
mira_cfg_err_t mira_config_validate(const mira_config_t *cfg, char *err, size_t err_cap);
mira_cfg_err_t mira_config_apply_json(mira_config_t *cfg, const char *json, size_t len,
                                      char *err, size_t err_cap);
size_t mira_config_public_json(const mira_config_t *cfg, char *out, size_t cap);
esp_err_t mira_config_nvs_load(mira_config_t *out);
esp_err_t mira_config_nvs_save(const mira_config_t *cfg);
