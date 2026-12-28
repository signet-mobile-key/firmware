#include "signet_config.h"

#include <stdlib.h>
#include <string.h>
#include "nvs.h"

/* Preserved config storage identity. Existing devices persist blobs under this
 * namespace with the original magic; do not change or erase on OTA/load. */
#define CFG_MAGIC 0x4d495241u /* "MIRA" stored magic; preserve for existing blobs */
#define CFG_NAMESPACE "mira_cfg" /* Stored NVS namespace; preserve existing configs */
#define CFG_KEY "config" /* Stored NVS key */

/* Firmware 0.1.0 layout (schema 1), migrated on first load. */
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
} signet_config_v1_t;

/* Schema 2 layout (single Wi-Fi network), migrated on first load. */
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
} signet_config_v2_t;

/* Schema 3 layout (multi-network, before display settings), migrated on
 * first load. */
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
} signet_config_v3_t;

/* Schema 4 layout (before configurable setup AP settings), migrated on first
 * load. */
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
} signet_config_v4_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    signet_config_t cfg;
    uint32_t checksum;
} cfg_blob_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    signet_config_v4_t cfg;
    uint32_t checksum;
} cfg_blob_v4_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    signet_config_v3_t cfg;
    uint32_t checksum;
} cfg_blob_v3_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    signet_config_v2_t cfg;
    uint32_t checksum;
} cfg_blob_v2_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    signet_config_v1_t cfg;
    uint32_t checksum;
} cfg_blob_v1_t;

static uint32_t calc_checksum(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static uint32_t blob_checksum(const cfg_blob_t *b)
{
    return calc_checksum(b, sizeof *b - sizeof b->checksum);
}

static uint32_t blob_v4_checksum(const cfg_blob_v4_t *b)
{
    return calc_checksum(b, sizeof *b - sizeof b->checksum);
}

static uint32_t blob_v3_checksum(const cfg_blob_v3_t *b)
{
    return calc_checksum(b, sizeof *b - sizeof b->checksum);
}

static uint32_t blob_v2_checksum(const cfg_blob_v2_t *b)
{
    return calc_checksum(b, sizeof *b - sizeof b->checksum);
}

static uint32_t blob_v1_checksum(const cfg_blob_v1_t *b)
{
    return calc_checksum(b, sizeof *b - sizeof b->checksum);
}

static void fill_single_network(signet_config_t *migrated,
                                const char *ssid, const char *password)
{
    migrated->wifi_count = 1;
    memset(&migrated->wifi_networks[0], 0, sizeof migrated->wifi_networks[0]);
    memcpy(migrated->wifi_networks[0].ssid, ssid,
           sizeof migrated->wifi_networks[0].ssid);
    memcpy(migrated->wifi_networks[0].password, password,
           sizeof migrated->wifi_networks[0].password);
    migrated->wifi_networks[0].security = password[0] == '\0'
        ? SIGNET_WIFI_SECURITY_OPEN : SIGNET_WIFI_SECURITY_WPA2_PSK;
}

esp_err_t signet_config_nvs_load(signet_config_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(CFG_NAMESPACE, NVS_READONLY, &h);
    if (err != ESP_OK) {
        return err;
    }
    cfg_blob_t *blob = malloc(sizeof *blob);
    if (!blob) {
        nvs_close(h);
        return ESP_ERR_NO_MEM;
    }
    size_t len = sizeof *blob;
    err = nvs_get_blob(h, CFG_KEY, blob, &len);
    nvs_close(h);
    if (err == ESP_ERR_NVS_INVALID_LENGTH) {
        /* Older/smaller or larger blob: let migration inspect it. */
        err = ESP_OK;
    }
    if (err != ESP_OK) {
        free(blob);
        return err;
    }
    if (len == sizeof *blob && blob->magic == CFG_MAGIC &&
        blob->schema == SIGNET_CFG_SCHEMA_VERSION && blob->payload_size == sizeof(signet_config_t) &&
        blob->checksum == blob_checksum(blob)) {
        char errmsg[32];
        if (signet_config_validate(&blob->cfg, errmsg, sizeof errmsg) != SIGNET_CFG_OK) {
            free(blob);
            return ESP_ERR_INVALID_STATE;
        }
        *out = blob->cfg;
        free(blob);
        return ESP_OK;
    }
    free(blob);

    /* Migrate schema 4 (before configurable setup AP settings). New AP fields
     * take defaults while every existing setting is preserved. */
    {
        cfg_blob_v4_t old;
        nvs_handle_t h4;
        size_t olen = sizeof old;
        esp_err_t oerr = ESP_FAIL;
        if (nvs_open(CFG_NAMESPACE, NVS_READONLY, &h4) == ESP_OK) {
            oerr = nvs_get_blob(h4, CFG_KEY, &old, &olen);
            nvs_close(h4);
        }
        if (oerr == ESP_OK && olen == sizeof old && old.magic == CFG_MAGIC &&
            old.schema == 4 && old.payload_size == sizeof(signet_config_v4_t) &&
            old.checksum == blob_v4_checksum(&old)) {
            signet_config_t migrated;
            signet_config_defaults(&migrated);
            migrated.wifi_count = old.cfg.wifi_count;
            memcpy(migrated.wifi_networks, old.cfg.wifi_networks, sizeof migrated.wifi_networks);
            memcpy(migrated.hostname, old.cfg.hostname, sizeof migrated.hostname);
            migrated.vpn_enabled = old.cfg.vpn_enabled;
            memcpy(migrated.vpn_auth_key, old.cfg.vpn_auth_key, sizeof migrated.vpn_auth_key);
            memcpy(migrated.vpn_control_url, old.cfg.vpn_control_url, sizeof migrated.vpn_control_url);
            memcpy(migrated.vpn_control_public_key, old.cfg.vpn_control_public_key,
                   sizeof migrated.vpn_control_public_key);
            memcpy(migrated.vpn_hostname, old.cfg.vpn_hostname, sizeof migrated.vpn_hostname);
            migrated.web_https = old.cfg.web_https;
            migrated.web_tailnet_only = old.cfg.web_tailnet_only;
            migrated.same_user_only = old.cfg.same_user_only;
            migrated.led_brightness = old.cfg.led_brightness;
            migrated.quiet_enabled = old.cfg.quiet_enabled;
            migrated.quiet_grace_seconds = old.cfg.quiet_grace_seconds;
            char errmsg[32];
            if (signet_config_validate(&migrated, errmsg, sizeof errmsg) == SIGNET_CFG_OK) {
                *out = migrated;
                (void)signet_config_nvs_save(&migrated);
                return ESP_OK;
            }
        }
    }

    /* Migrate schema 2 (single Wi-Fi network) from firmware 0.2.x. */
    {
        cfg_blob_v2_t old;
        nvs_handle_t h2;
        size_t olen = sizeof old;
        esp_err_t oerr = ESP_FAIL;
        if (nvs_open(CFG_NAMESPACE, NVS_READONLY, &h2) == ESP_OK) {
            oerr = nvs_get_blob(h2, CFG_KEY, &old, &olen);
            nvs_close(h2);
        }
        if (oerr == ESP_OK && olen == sizeof old && old.magic == CFG_MAGIC &&
            old.schema == 2 && old.payload_size == sizeof(signet_config_v2_t) &&
            old.checksum == blob_v2_checksum(&old)) {
            signet_config_t migrated;
            signet_config_defaults(&migrated);
            fill_single_network(&migrated, old.cfg.wifi_ssid, old.cfg.wifi_password);
            memcpy(migrated.hostname, old.cfg.hostname, sizeof migrated.hostname);
            migrated.vpn_enabled = old.cfg.vpn_enabled;
            memcpy(migrated.vpn_auth_key, old.cfg.vpn_auth_key, sizeof migrated.vpn_auth_key);
            memcpy(migrated.vpn_control_url, old.cfg.vpn_control_url, sizeof migrated.vpn_control_url);
            memcpy(migrated.vpn_control_public_key, old.cfg.vpn_control_public_key,
                   sizeof migrated.vpn_control_public_key);
            memcpy(migrated.vpn_hostname, old.cfg.vpn_hostname, sizeof migrated.vpn_hostname);
            migrated.web_https = old.cfg.web_https;
            migrated.web_tailnet_only = old.cfg.web_tailnet_only;
            migrated.same_user_only = old.cfg.same_user_only;
            char errmsg[32];
            if (signet_config_validate(&migrated, errmsg, sizeof errmsg) == SIGNET_CFG_OK) {
                *out = migrated;
                (void)signet_config_nvs_save(&migrated);
                return ESP_OK;
            }
        }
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
            old.payload_size == sizeof(signet_config_v1_t) &&
            old.checksum == blob_v1_checksum(&old)) {
            signet_config_t migrated;
            signet_config_defaults(&migrated);
            fill_single_network(&migrated, old.cfg.wifi_ssid, old.cfg.wifi_password);
            memcpy(migrated.hostname, old.cfg.hostname, sizeof migrated.hostname);
            migrated.vpn_enabled = old.cfg.vpn_enabled;
            memcpy(migrated.vpn_auth_key, old.cfg.vpn_auth_key, sizeof migrated.vpn_auth_key);
            memcpy(migrated.vpn_control_url, old.cfg.vpn_control_url, sizeof migrated.vpn_control_url);
            memcpy(migrated.vpn_control_public_key, old.cfg.vpn_control_public_key,
                   sizeof migrated.vpn_control_public_key);
            memcpy(migrated.vpn_hostname, old.cfg.vpn_hostname, sizeof migrated.vpn_hostname);
            char errmsg[32];
            if (signet_config_validate(&migrated, errmsg, sizeof errmsg) == SIGNET_CFG_OK) {
                *out = migrated;
                (void)signet_config_nvs_save(&migrated);
                return ESP_OK;
            }
        }
    }

    /* Migrate schema 3 (multi-network, before display settings) from
     * earlier firmware. Copy old fields onto defaults so the display settings
     * receive their defaults. */
    {
        cfg_blob_v3_t old;
        nvs_handle_t h3;
        size_t olen = sizeof old;
        esp_err_t oerr = ESP_FAIL;
        if (nvs_open(CFG_NAMESPACE, NVS_READONLY, &h3) == ESP_OK) {
            oerr = nvs_get_blob(h3, CFG_KEY, &old, &olen);
            nvs_close(h3);
        }
        if (oerr == ESP_OK && olen == sizeof old && old.magic == CFG_MAGIC &&
            old.schema == 3 && old.payload_size == sizeof(signet_config_v3_t) &&
            old.checksum == blob_v3_checksum(&old)) {
            signet_config_t migrated;
            signet_config_defaults(&migrated);
            migrated.wifi_count = old.cfg.wifi_count;
            memcpy(migrated.wifi_networks, old.cfg.wifi_networks, sizeof migrated.wifi_networks);
            memcpy(migrated.hostname, old.cfg.hostname, sizeof migrated.hostname);
            migrated.vpn_enabled = old.cfg.vpn_enabled;
            memcpy(migrated.vpn_auth_key, old.cfg.vpn_auth_key, sizeof migrated.vpn_auth_key);
            memcpy(migrated.vpn_control_url, old.cfg.vpn_control_url, sizeof migrated.vpn_control_url);
            memcpy(migrated.vpn_control_public_key, old.cfg.vpn_control_public_key,
                   sizeof migrated.vpn_control_public_key);
            memcpy(migrated.vpn_hostname, old.cfg.vpn_hostname, sizeof migrated.vpn_hostname);
            migrated.web_https = old.cfg.web_https;
            migrated.web_tailnet_only = old.cfg.web_tailnet_only;
            migrated.same_user_only = old.cfg.same_user_only;
            char errmsg[32];
            if (signet_config_validate(&migrated, errmsg, sizeof errmsg) == SIGNET_CFG_OK) {
                *out = migrated;
                (void)signet_config_nvs_save(&migrated);
                return ESP_OK;
            }
        }
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t signet_config_nvs_save(const signet_config_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    char errmsg[32];
    if (signet_config_validate(cfg, errmsg, sizeof errmsg) != SIGNET_CFG_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    cfg_blob_t *blob = malloc(sizeof *blob);
    if (!blob) {
        return ESP_ERR_NO_MEM;
    }
    memset(blob, 0, sizeof *blob);
    blob->magic = CFG_MAGIC;
    blob->schema = SIGNET_CFG_SCHEMA_VERSION;
    blob->payload_size = sizeof(signet_config_t);
    blob->cfg = *cfg;
    blob->checksum = blob_checksum(blob);

    nvs_handle_t h;
    esp_err_t err = nvs_open(CFG_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, CFG_KEY, blob, sizeof *blob);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    free(blob);
    return err;
}
