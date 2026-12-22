#include "mira_config.h"

#include <string.h>
#include "nvs.h"

#define CFG_MAGIC 0x4d495241u /* "MIRA" */
#define CFG_NAMESPACE "mira_cfg"
#define CFG_KEY "config"

/* Firmware 0.1.0 layout (schema 1), migrated on first load. */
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
} mira_config_v1_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    mira_config_t cfg;
    uint32_t checksum;
} cfg_blob_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    mira_config_v1_t cfg;
    uint32_t checksum;
} cfg_blob_v1_t;

static uint32_t blob_checksum(const cfg_blob_t *b)
{
    const uint8_t *p = (const uint8_t *)b;
    uint32_t h = 2166136261u;
    size_t n = sizeof *b - sizeof b->checksum;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

esp_err_t mira_config_nvs_load(mira_config_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(CFG_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) {
        return err;
    }
    cfg_blob_t blob;
    size_t len = sizeof blob;
    err = nvs_get_blob(h, CFG_KEY, &blob, &len);
    if (err == ESP_ERR_NVS_INVALID_LENGTH) {
        /* Older/smaller or larger blob: let migration inspect it. */
        err = ESP_OK;
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return err;
    }
    if (err == ESP_OK && len == sizeof blob && blob.magic == CFG_MAGIC &&
        blob.schema == MIRA_CFG_SCHEMA_VERSION && blob.payload_size == sizeof(mira_config_t) &&
        blob.checksum == blob_checksum(&blob)) {
        char errmsg[32];
        if (mira_config_validate(&blob.cfg, errmsg, sizeof errmsg) != MIRA_CFG_OK) {
            return ESP_ERR_INVALID_STATE;
        }
        *out = blob.cfg;
        return ESP_OK;
    }
    /* Migrate the schema-1 blob from firmware 0.1.0. Read it separately so
     * the length mismatch from the first read cannot hide the old blob. */
    {
        cfg_blob_v1_t old;
        nvs_handle_t h2;
        size_t olen = sizeof old;
        esp_err_t oerr = ESP_FAIL;
        if (nvs_open(CFG_NAMESPACE, NVS_READONLY, &h2) == ESP_OK) {
            oerr = nvs_get_blob(h2, CFG_KEY, &old, &olen);
            nvs_close(h2);
        }
        if (oerr == ESP_OK && olen == sizeof old && old.magic == CFG_MAGIC && old.schema == 1 &&
            old.payload_size == sizeof(mira_config_v1_t)) {
                const uint8_t *p = (const uint8_t *)&old;
                uint32_t h = 2166136261u;
                for (size_t i = 0; i < sizeof old - sizeof old.checksum; i++) {
                    h ^= p[i]; h *= 16777619u;
                }
                if (h == old.checksum) {
                    mira_config_t migrated;
                    memset(&migrated, 0, sizeof migrated);
                    migrated.schema_version = MIRA_CFG_SCHEMA_VERSION;
                    memcpy(migrated.wifi_ssid, old.cfg.wifi_ssid, sizeof migrated.wifi_ssid);
                    memcpy(migrated.wifi_password, old.cfg.wifi_password, sizeof migrated.wifi_password);
                    memcpy(migrated.hostname, old.cfg.hostname, sizeof migrated.hostname);
                    migrated.vpn_enabled = old.cfg.vpn_enabled;
                    memcpy(migrated.vpn_auth_key, old.cfg.vpn_auth_key, sizeof migrated.vpn_auth_key);
                    memcpy(migrated.vpn_control_url, old.cfg.vpn_control_url, sizeof migrated.vpn_control_url);
                    memcpy(migrated.vpn_control_public_key, old.cfg.vpn_control_public_key, sizeof migrated.vpn_control_public_key);
                    memcpy(migrated.vpn_hostname, old.cfg.vpn_hostname, sizeof migrated.vpn_hostname);
                    migrated.web_https = true;
                    migrated.web_tailnet_only = true;
                    migrated.same_user_only = false;
                    char errmsg[32];
                    if (mira_config_validate(&migrated, errmsg, sizeof errmsg) == MIRA_CFG_OK) {
                        *out = migrated;
                        (void)mira_config_nvs_save(&migrated);
                        return ESP_OK;
                    }
                }
        }
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t mira_config_nvs_save(const mira_config_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    char errmsg[32];
    if (mira_config_validate(cfg, errmsg, sizeof errmsg) != MIRA_CFG_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    cfg_blob_t blob;
    memset(&blob, 0, sizeof blob);
    blob.magic = CFG_MAGIC;
    blob.schema = MIRA_CFG_SCHEMA_VERSION;
    blob.payload_size = sizeof(mira_config_t);
    blob.cfg = *cfg;
    blob.checksum = blob_checksum(&blob);

    nvs_handle_t h;
    esp_err_t err = nvs_open(CFG_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, CFG_KEY, &blob, sizeof blob);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}
