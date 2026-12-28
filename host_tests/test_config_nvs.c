/* Host tests for config NVS load/save and schema migrations. */
#include <stdio.h>
#include <string.h>

#include "signet_config.h"
#include "nvs.h"
#include "nvs_mock.h"
#include "test_util.h"

/* Stored persistence identity; must stay byte-for-byte compatible. */
#define STORED_CFG_NAMESPACE "mira_cfg"
#define STORED_CFG_KEY "config"
#define STORED_CFG_MAGIC 0x4d495241u /* "MIRA" */

/* Mirrors the schema-1 layout in port/signet_config_nvs.c. */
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
} stored_cfg_v1_t;

/* Mirrors the schema-2 layout in port/signet_config_nvs.c. */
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
} stored_cfg_v2_t;

/* Mirrors the schema-3 layout in port/signet_config_nvs.c. */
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
} stored_cfg_v3_t;

/* Exact schema-4 layout (pre-AP settings), migrated on first load. */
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
} stored_cfg_v4_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    signet_config_t cfg;
    uint32_t checksum;
} stored_blob_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    stored_cfg_v4_t cfg;
    uint32_t checksum;
} stored_blob_v4_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    stored_cfg_v2_t cfg;
    uint32_t checksum;
} stored_blob_v2_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    stored_cfg_v1_t cfg;
    uint32_t checksum;
} stored_blob_v1_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    stored_cfg_v3_t cfg;
    uint32_t checksum;
} stored_blob_v3_t;

static uint32_t blob_checksum(const void *blob, size_t size)
{
    const uint8_t *p = (const uint8_t *)blob;
    uint32_t h = 2166136261u;
    size_t n = size - sizeof(uint32_t);
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static void make_valid_config(signet_config_t *cfg)
{
    signet_config_defaults(cfg);
    cfg->wifi_count = 2;
    strcpy(cfg->wifi_networks[0].ssid, "StoredNet");
    cfg->wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
    strcpy(cfg->wifi_networks[0].password, "stored-pass-123");
    strcpy(cfg->wifi_networks[1].ssid, "40C3");
    cfg->wifi_networks[1].security = SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
    strcpy(cfg->wifi_networks[1].identity, "40C3");
    strcpy(cfg->wifi_networks[1].password, "40C3");
    strcpy(cfg->hostname, "mira-one");
    cfg->vpn_enabled = true;
    strcpy(cfg->vpn_auth_key, "hskey-auth-stored");
    strcpy(cfg->vpn_control_url, "https://headscale.example");
    strcpy(cfg->vpn_control_public_key, "mkey:0123456789abcdef");
    strcpy(cfg->vpn_hostname, "signet-vpn");
    cfg->web_https = true;
    cfg->web_tailnet_only = true;
    cfg->same_user_only = true;
    cfg->led_brightness = 15;
    cfg->quiet_enabled = true;
    cfg->quiet_grace_seconds = 60;
    strcpy(cfg->setup_ap_ssid, "Signet-Field-AP");
    strcpy(cfg->setup_ap_password, "custom-setup-pass");
    cfg->setup_ap_security = SIGNET_AP_SECURITY_WPA2_WPA3_PSK;
}

static void check_config_equal(const signet_config_t *a, const signet_config_t *b)
{
    CHECK(a->schema_version == b->schema_version);
    CHECK(a->wifi_count == b->wifi_count);
    for (uint8_t i = 0; i < a->wifi_count; i++) {
        CHECK(strcmp(a->wifi_networks[i].ssid, b->wifi_networks[i].ssid) == 0);
        CHECK(strcmp(a->wifi_networks[i].password, b->wifi_networks[i].password) == 0);
        CHECK(strcmp(a->wifi_networks[i].identity, b->wifi_networks[i].identity) == 0);
        CHECK(a->wifi_networks[i].security == b->wifi_networks[i].security);
    }
    CHECK(strcmp(a->hostname, b->hostname) == 0);
    CHECK(a->vpn_enabled == b->vpn_enabled);
    CHECK(strcmp(a->vpn_auth_key, b->vpn_auth_key) == 0);
    CHECK(strcmp(a->vpn_control_url, b->vpn_control_url) == 0);
    CHECK(strcmp(a->vpn_control_public_key, b->vpn_control_public_key) == 0);
    CHECK(strcmp(a->vpn_hostname, b->vpn_hostname) == 0);
    CHECK(a->web_https == b->web_https);
    CHECK(a->web_tailnet_only == b->web_tailnet_only);
    CHECK(a->same_user_only == b->same_user_only);
    CHECK(a->led_brightness == b->led_brightness);
    CHECK(a->quiet_enabled == b->quiet_enabled);
    CHECK(a->quiet_grace_seconds == b->quiet_grace_seconds);
    CHECK(strcmp(a->setup_ap_ssid, b->setup_ap_ssid) == 0);
    CHECK(strcmp(a->setup_ap_password, b->setup_ap_password) == 0);
    CHECK(a->setup_ap_security == b->setup_ap_security);
}

static void test_schema5_loads_from_stored_namespace_without_erase(void)
{
    nvs_mock_reset();
    signet_config_t cfg;
    make_valid_config(&cfg);
    stored_blob_t blob;
    memset(&blob, 0, sizeof blob);
    blob.magic = STORED_CFG_MAGIC;
    blob.schema = SIGNET_CFG_SCHEMA_VERSION;
    blob.payload_size = sizeof(signet_config_t);
    blob.cfg = cfg;
    blob.checksum = blob_checksum(&blob, sizeof blob);
    CHECK(blob.schema == 5);
    CHECK(nvs_mock_set_blob(STORED_CFG_NAMESPACE, STORED_CFG_KEY, &blob, sizeof blob));

    uint8_t before[sizeof blob];
    size_t before_len = sizeof before;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 before, &before_len));
    CHECK(before_len == sizeof blob);

    signet_config_t out;
    memset(&out, 0, sizeof out);
    CHECK(signet_config_nvs_load(&out) == ESP_OK);
    check_config_equal(&out, &cfg);
    CHECK(nvs_mock_erase_calls() == 0);
    CHECK(nvs_mock_has(STORED_CFG_NAMESPACE, STORED_CFG_KEY));
    CHECK(!nvs_mock_has_namespace("signet_cfg"));

    uint8_t after[sizeof blob];
    size_t after_len = sizeof after;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 after, &after_len));
    CHECK(after_len == before_len);
    CHECK(memcmp(before, after, before_len) == 0);
}

static void test_schema4_blob_migrates_to_schema5_with_ap_defaults(void)
{
    nvs_mock_reset();
    stored_blob_v4_t old;
    memset(&old, 0, sizeof old);
    old.magic = STORED_CFG_MAGIC;
    old.schema = 4;
    old.payload_size = sizeof(stored_cfg_v4_t);
    old.cfg.schema_version = 4;
    old.cfg.wifi_count = 2;
    strcpy(old.cfg.wifi_networks[0].ssid, "StoredNet");
    old.cfg.wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
    strcpy(old.cfg.wifi_networks[0].password, "stored-pass-123");
    strcpy(old.cfg.wifi_networks[1].ssid, "40C3");
    old.cfg.wifi_networks[1].security = SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
    strcpy(old.cfg.wifi_networks[1].identity, "40C3");
    strcpy(old.cfg.wifi_networks[1].password, "40C3");
    strcpy(old.cfg.hostname, "signet-schema4");
    old.cfg.vpn_enabled = true;
    strcpy(old.cfg.vpn_auth_key, "hskey-auth-schema4");
    strcpy(old.cfg.vpn_control_url, "https://schema4-headscale.example");
    strcpy(old.cfg.vpn_control_public_key, "mkey:schema4key");
    strcpy(old.cfg.vpn_hostname, "schema4-vpn");
    old.cfg.web_https = false;
    old.cfg.web_tailnet_only = false;
    old.cfg.same_user_only = true;
    old.cfg.led_brightness = 1;
    old.cfg.quiet_enabled = false;
    old.cfg.quiet_grace_seconds = 120;
    old.checksum = blob_checksum(&old, sizeof old);
    CHECK(nvs_mock_set_blob(STORED_CFG_NAMESPACE, STORED_CFG_KEY, &old, sizeof old));

    uint8_t before[sizeof old];
    size_t before_len = sizeof before;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 before, &before_len));

    signet_config_t got;
    memset(&got, 0, sizeof got);
    CHECK(signet_config_nvs_load(&got) == ESP_OK);
    CHECK(got.schema_version == 5);
    CHECK(got.wifi_count == 2);
    CHECK(strcmp(got.wifi_networks[0].ssid, "StoredNet") == 0);
    CHECK(strcmp(got.wifi_networks[0].password, "stored-pass-123") == 0);
    CHECK(got.wifi_networks[0].security == SIGNET_WIFI_SECURITY_WPA2_PSK);
    CHECK(strcmp(got.wifi_networks[1].ssid, "40C3") == 0);
    CHECK(strcmp(got.wifi_networks[1].identity, "40C3") == 0);
    CHECK(strcmp(got.wifi_networks[1].password, "40C3") == 0);
    CHECK(got.wifi_networks[1].security == SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE);
    CHECK(strcmp(got.hostname, "signet-schema4") == 0);
    CHECK(got.vpn_enabled);
    CHECK(strcmp(got.vpn_auth_key, "hskey-auth-schema4") == 0);
    CHECK(strcmp(got.vpn_control_url, "https://schema4-headscale.example") == 0);
    CHECK(strcmp(got.vpn_control_public_key, "mkey:schema4key") == 0);
    CHECK(strcmp(got.vpn_hostname, "schema4-vpn") == 0);
    CHECK(!got.web_https);
    CHECK(!got.web_tailnet_only);
    CHECK(got.same_user_only);
    CHECK(got.led_brightness == 1);
    CHECK(got.quiet_enabled == false);
    CHECK(got.quiet_grace_seconds == 120);
    CHECK(got.setup_ap_ssid[0] == '\0');
    CHECK(strcmp(got.setup_ap_password, "signetone-setup") == 0);
    CHECK(got.setup_ap_security == SIGNET_AP_SECURITY_WPA2_PSK);
    CHECK(nvs_mock_erase_calls() == 0);
    CHECK(nvs_mock_has(STORED_CFG_NAMESPACE, STORED_CFG_KEY));

    signet_config_t expected;
    signet_config_defaults(&expected);
    expected.wifi_count = old.cfg.wifi_count;
    memcpy(expected.wifi_networks, old.cfg.wifi_networks, sizeof expected.wifi_networks);
    memcpy(expected.hostname, old.cfg.hostname, sizeof expected.hostname);
    expected.vpn_enabled = old.cfg.vpn_enabled;
    memcpy(expected.vpn_auth_key, old.cfg.vpn_auth_key, sizeof expected.vpn_auth_key);
    memcpy(expected.vpn_control_url, old.cfg.vpn_control_url, sizeof expected.vpn_control_url);
    memcpy(expected.vpn_control_public_key, old.cfg.vpn_control_public_key,
           sizeof expected.vpn_control_public_key);
    memcpy(expected.vpn_hostname, old.cfg.vpn_hostname, sizeof expected.vpn_hostname);
    expected.web_https = old.cfg.web_https;
    expected.web_tailnet_only = old.cfg.web_tailnet_only;
    expected.same_user_only = old.cfg.same_user_only;
    expected.led_brightness = old.cfg.led_brightness;
    expected.quiet_enabled = old.cfg.quiet_enabled;
    expected.quiet_grace_seconds = old.cfg.quiet_grace_seconds;
    check_config_equal(&got, &expected);

    stored_blob_t saved;
    size_t saved_len = sizeof saved;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 &saved, &saved_len));
    CHECK(saved_len == sizeof saved);
    CHECK(saved.magic == STORED_CFG_MAGIC);
    CHECK(saved.schema == 5);
    CHECK(saved.payload_size == sizeof(signet_config_t));
    CHECK(saved.checksum == blob_checksum(&saved, sizeof saved));
    check_config_equal(&saved.cfg, &got);

    CHECK(!nvs_mock_has_namespace("signet_cfg"));
    signet_config_t reloaded;
    memset(&reloaded, 0, sizeof reloaded);
    CHECK(signet_config_nvs_load(&reloaded) == ESP_OK);
    check_config_equal(&reloaded, &got);
}

static void test_schema3_blob_migrates_to_schema5_defaults(void)
{
    nvs_mock_reset();
    stored_blob_v3_t old;
    memset(&old, 0, sizeof old);
    old.magic = STORED_CFG_MAGIC;
    old.schema = 3;
    old.payload_size = sizeof(stored_cfg_v3_t);
    old.cfg.schema_version = 3;
    old.cfg.wifi_count = 2;
    strcpy(old.cfg.wifi_networks[0].ssid, "StoredNet");
    old.cfg.wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
    strcpy(old.cfg.wifi_networks[0].password, "stored-pass-123");
    strcpy(old.cfg.wifi_networks[1].ssid, "40C3");
    old.cfg.wifi_networks[1].security = SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
    strcpy(old.cfg.wifi_networks[1].identity, "40C3");
    strcpy(old.cfg.wifi_networks[1].password, "40C3");
    strcpy(old.cfg.hostname, "signet-stored");
    old.cfg.vpn_enabled = true;
    strcpy(old.cfg.vpn_auth_key, "hskey-auth-stored");
    strcpy(old.cfg.vpn_control_url, "https://stored-headscale.example");
    strcpy(old.cfg.vpn_control_public_key, "mkey:stored0123456789");
    strcpy(old.cfg.vpn_hostname, "stored-vpn");
    old.cfg.web_https = false;
    old.cfg.web_tailnet_only = true;
    old.cfg.same_user_only = true;
    old.checksum = blob_checksum(&old, sizeof old);
    CHECK(nvs_mock_set_blob(STORED_CFG_NAMESPACE, STORED_CFG_KEY, &old, sizeof old));

    signet_config_t got;
    memset(&got, 0, sizeof got);
    CHECK(signet_config_nvs_load(&got) == ESP_OK);
    CHECK(got.schema_version == 5);
    CHECK(got.wifi_count == 2);
    CHECK(strcmp(got.wifi_networks[0].ssid, "StoredNet") == 0);
    CHECK(strcmp(got.wifi_networks[0].password, "stored-pass-123") == 0);
    CHECK(got.wifi_networks[0].security == SIGNET_WIFI_SECURITY_WPA2_PSK);
    CHECK(strcmp(got.wifi_networks[1].ssid, "40C3") == 0);
    CHECK(strcmp(got.wifi_networks[1].identity, "40C3") == 0);
    CHECK(strcmp(got.wifi_networks[1].password, "40C3") == 0);
    CHECK(got.wifi_networks[1].security == SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE);
    CHECK(strcmp(got.hostname, "signet-stored") == 0);
    CHECK(got.vpn_enabled);
    CHECK(strcmp(got.vpn_auth_key, "hskey-auth-stored") == 0);
    CHECK(strcmp(got.vpn_control_url, "https://stored-headscale.example") == 0);
    CHECK(strcmp(got.vpn_control_public_key, "mkey:stored0123456789") == 0);
    CHECK(strcmp(got.vpn_hostname, "stored-vpn") == 0);
    CHECK(!got.web_https);
    CHECK(got.web_tailnet_only);
    CHECK(got.same_user_only);
    CHECK(got.led_brightness == 15);
    CHECK(got.quiet_enabled == true);
    CHECK(got.quiet_grace_seconds == 60);
    CHECK(got.setup_ap_ssid[0] == '\0');
    CHECK(strcmp(got.setup_ap_password, "signetone-setup") == 0);
    CHECK(got.setup_ap_security == SIGNET_AP_SECURITY_WPA2_PSK);
    CHECK(nvs_mock_erase_calls() == 0);

    signet_config_t expected;
    signet_config_defaults(&expected);
    expected.wifi_count = old.cfg.wifi_count;
    memcpy(expected.wifi_networks, old.cfg.wifi_networks, sizeof expected.wifi_networks);
    memcpy(expected.hostname, old.cfg.hostname, sizeof expected.hostname);
    expected.vpn_enabled = old.cfg.vpn_enabled;
    memcpy(expected.vpn_auth_key, old.cfg.vpn_auth_key, sizeof expected.vpn_auth_key);
    memcpy(expected.vpn_control_url, old.cfg.vpn_control_url, sizeof expected.vpn_control_url);
    memcpy(expected.vpn_control_public_key, old.cfg.vpn_control_public_key,
           sizeof expected.vpn_control_public_key);
    memcpy(expected.vpn_hostname, old.cfg.vpn_hostname, sizeof expected.vpn_hostname);
    expected.web_https = old.cfg.web_https;
    expected.web_tailnet_only = old.cfg.web_tailnet_only;
    expected.same_user_only = old.cfg.same_user_only;
    check_config_equal(&got, &expected);

    stored_blob_t saved;
    size_t saved_len = sizeof saved;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 &saved, &saved_len));
    CHECK(saved_len == sizeof saved);
    CHECK(saved.magic == STORED_CFG_MAGIC);
    CHECK(saved.schema == 5);
    CHECK(saved.payload_size == sizeof(signet_config_t));
    CHECK(saved.checksum == blob_checksum(&saved, sizeof saved));
    check_config_equal(&saved.cfg, &got);

    CHECK(!nvs_mock_has_namespace("signet_cfg"));
    signet_config_t reloaded;
    memset(&reloaded, 0, sizeof reloaded);
    CHECK(signet_config_nvs_load(&reloaded) == ESP_OK);
    check_config_equal(&reloaded, &got);
}

static void test_schema5_roundtrip(void)
{
    nvs_mock_reset();
    signet_config_t cfg;
    make_valid_config(&cfg);
    cfg.led_brightness = 0;
    cfg.quiet_enabled = false;
    cfg.quiet_grace_seconds = 86400;
    CHECK(signet_config_nvs_save(&cfg) == ESP_OK);

    signet_config_t got;
    memset(&got, 0, sizeof got);
    CHECK(signet_config_nvs_load(&got) == ESP_OK);
    check_config_equal(&got, &cfg);
    CHECK(got.led_brightness == 0);
    CHECK(!got.quiet_enabled);
    CHECK(got.quiet_grace_seconds == 86400);

    cfg.led_brightness = 100;
    cfg.quiet_enabled = true;
    cfg.quiet_grace_seconds = 5;
    CHECK(signet_config_nvs_save(&cfg) == ESP_OK);
    memset(&got, 0, sizeof got);
    CHECK(signet_config_nvs_load(&got) == ESP_OK);
    check_config_equal(&got, &cfg);
}

static void test_schema2_migrates_to_schema5_in_stored_namespace(void)
{
    nvs_mock_reset();
    stored_blob_v2_t old;
    memset(&old, 0, sizeof old);
    old.magic = STORED_CFG_MAGIC;
    old.schema = 2;
    old.payload_size = sizeof(stored_cfg_v2_t);
    old.cfg.schema_version = 2;
    strcpy(old.cfg.wifi_ssid, "OfficeNet");
    strcpy(old.cfg.wifi_password, "office-secret");
    strcpy(old.cfg.hostname, "signet-v2");
    old.cfg.vpn_enabled = true;
    strcpy(old.cfg.vpn_auth_key, "hskey-auth-v2");
    strcpy(old.cfg.vpn_control_url, "https://v2-headscale.example");
    strcpy(old.cfg.vpn_control_public_key, "mkey:v2key");
    strcpy(old.cfg.vpn_hostname, "v2-vpn");
    old.cfg.web_https = true;
    old.cfg.web_tailnet_only = false;
    old.cfg.same_user_only = true;
    old.checksum = blob_checksum(&old, sizeof old);
    CHECK(nvs_mock_set_blob(STORED_CFG_NAMESPACE, STORED_CFG_KEY, &old, sizeof old));

    signet_config_t got;
    memset(&got, 0, sizeof got);
    CHECK(signet_config_nvs_load(&got) == ESP_OK);
    CHECK(got.schema_version == SIGNET_CFG_SCHEMA_VERSION);
    CHECK(got.wifi_count == 1);
    CHECK(strcmp(got.wifi_networks[0].ssid, "OfficeNet") == 0);
    CHECK(strcmp(got.wifi_networks[0].password, "office-secret") == 0);
    CHECK(got.wifi_networks[0].security == SIGNET_WIFI_SECURITY_WPA2_PSK);
    CHECK(got.wifi_networks[0].identity[0] == '\0');
    CHECK(strcmp(got.hostname, "signet-v2") == 0);
    CHECK(got.vpn_enabled);
    CHECK(strcmp(got.vpn_control_url, "https://v2-headscale.example") == 0);
    CHECK(got.web_https);
    CHECK(!got.web_tailnet_only);
    CHECK(got.same_user_only);
    CHECK(got.led_brightness == 15);
    CHECK(got.quiet_enabled == true);
    CHECK(got.quiet_grace_seconds == 60);
    CHECK(nvs_mock_erase_calls() == 0);

    stored_blob_t saved;
    size_t saved_len = sizeof saved;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 &saved, &saved_len));
    CHECK(saved_len == sizeof saved);
    CHECK(saved.magic == STORED_CFG_MAGIC);
    CHECK(saved.schema == SIGNET_CFG_SCHEMA_VERSION);
    CHECK(saved.payload_size == sizeof(signet_config_t));
    CHECK(saved.checksum == blob_checksum(&saved, sizeof saved));
    check_config_equal(&saved.cfg, &got);

    CHECK(!nvs_mock_has_namespace("signet_cfg"));
    signet_config_t reloaded;
    memset(&reloaded, 0, sizeof reloaded);
    CHECK(signet_config_nvs_load(&reloaded) == ESP_OK);
    check_config_equal(&reloaded, &got);
}

static void test_schema1_migrates_to_schema5_in_stored_namespace(void)
{
    nvs_mock_reset();
    stored_blob_v1_t old;
    memset(&old, 0, sizeof old);
    old.magic = STORED_CFG_MAGIC;
    old.schema = 1;
    old.payload_size = sizeof(stored_cfg_v1_t);
    old.cfg.schema_version = 1;
    strcpy(old.cfg.wifi_ssid, "OldNet");
    strcpy(old.cfg.wifi_password, "old-secret-pass");
    strcpy(old.cfg.hostname, "mira-one");
    old.cfg.vpn_enabled = true;
    strcpy(old.cfg.vpn_auth_key, "hskey-auth-old");
    strcpy(old.cfg.vpn_control_url, "https://old-headscale.example");
    strcpy(old.cfg.vpn_control_public_key, "mkey:oldkey");
    strcpy(old.cfg.vpn_hostname, "old-vpn");
    old.checksum = blob_checksum(&old, sizeof old);
    CHECK(nvs_mock_set_blob(STORED_CFG_NAMESPACE, STORED_CFG_KEY, &old, sizeof old));

    signet_config_t got;
    memset(&got, 0, sizeof got);
    CHECK(signet_config_nvs_load(&got) == ESP_OK);
    CHECK(got.schema_version == SIGNET_CFG_SCHEMA_VERSION);
    CHECK(got.wifi_count == 1);
    CHECK(strcmp(got.wifi_networks[0].ssid, "OldNet") == 0);
    CHECK(strcmp(got.wifi_networks[0].password, "old-secret-pass") == 0);
    CHECK(got.wifi_networks[0].security == SIGNET_WIFI_SECURITY_WPA2_PSK);
    CHECK(strcmp(got.hostname, "mira-one") == 0);
    CHECK(got.vpn_enabled);
    CHECK(strcmp(got.vpn_auth_key, "hskey-auth-old") == 0);
    CHECK(strcmp(got.vpn_control_url, "https://old-headscale.example") == 0);
    CHECK(strcmp(got.vpn_control_public_key, "mkey:oldkey") == 0);
    CHECK(strcmp(got.vpn_hostname, "old-vpn") == 0);
    CHECK(got.web_https);
    CHECK(got.web_tailnet_only);
    CHECK(!got.same_user_only);
    CHECK(got.led_brightness == 15);
    CHECK(got.quiet_enabled == true);
    CHECK(got.quiet_grace_seconds == 60);
    CHECK(nvs_mock_erase_calls() == 0);

    stored_blob_t saved;
    size_t saved_len = sizeof saved;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 &saved, &saved_len));
    CHECK(saved_len == sizeof saved);
    CHECK(saved.magic == STORED_CFG_MAGIC);
    CHECK(saved.schema == SIGNET_CFG_SCHEMA_VERSION);
    CHECK(saved.payload_size == sizeof(signet_config_t));
    CHECK(saved.checksum == blob_checksum(&saved, sizeof saved));
    check_config_equal(&saved.cfg, &got);

    CHECK(!nvs_mock_has_namespace("signet_cfg"));
    signet_config_t reloaded;
    memset(&reloaded, 0, sizeof reloaded);
    CHECK(signet_config_nvs_load(&reloaded) == ESP_OK);
    check_config_equal(&reloaded, &got);
}

static void expect_rejected_without_erase(const void *data, size_t len)
{
    nvs_mock_reset();
    CHECK(nvs_mock_set_blob(STORED_CFG_NAMESPACE, STORED_CFG_KEY, data, len));
    uint8_t before[sizeof(stored_blob_t) + 8];
    size_t before_len = sizeof before;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 before, &before_len));
    CHECK(before_len == len);

    signet_config_t out;
    memset(&out, 0x5a, sizeof out);
    CHECK(signet_config_nvs_load(&out) != ESP_OK);
    CHECK(nvs_mock_erase_calls() == 0);
    CHECK(nvs_mock_has(STORED_CFG_NAMESPACE, STORED_CFG_KEY));
    uint8_t after[sizeof(stored_blob_t) + 8];
    size_t after_len = sizeof after;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 after, &after_len));
    CHECK(after_len == before_len);
    CHECK(memcmp(before, after, before_len) == 0);
}

static void test_corrupt_blobs_rejected_without_erase(void)
{
    signet_config_t cfg;
    make_valid_config(&cfg);
    stored_blob_t good;
    memset(&good, 0, sizeof good);
    good.magic = STORED_CFG_MAGIC;
    good.schema = SIGNET_CFG_SCHEMA_VERSION;
    good.payload_size = sizeof(signet_config_t);
    good.cfg = cfg;
    good.checksum = blob_checksum(&good, sizeof good);

    stored_blob_t bad = good;
    bad.magic ^= 1u;
    bad.checksum = blob_checksum(&bad, sizeof bad);
    expect_rejected_without_erase(&bad, sizeof bad);

    bad = good;
    bad.schema = 6;
    bad.checksum = blob_checksum(&bad, sizeof bad);
    expect_rejected_without_erase(&bad, sizeof bad);

    bad = good;
    bad.payload_size = (uint16_t)(sizeof(signet_config_t) - 1);
    bad.checksum = blob_checksum(&bad, sizeof bad);
    expect_rejected_without_erase(&bad, sizeof bad);

    bad = good;
    bad.checksum ^= 0x12345678u;
    expect_rejected_without_erase(&bad, sizeof bad);

    bad = good;
    bad.cfg.wifi_networks[0].ssid[0] = '\0';
    bad.checksum = blob_checksum(&bad, sizeof bad);
    expect_rejected_without_erase(&bad, sizeof bad);

    expect_rejected_without_erase(&good, sizeof good - 4);
    expect_rejected_without_erase(&good, 4);

    uint8_t oversized[sizeof(stored_blob_t) + 4];
    memcpy(oversized, &good, sizeof good);
    memset(oversized + sizeof good, 0xaa, 4);
    expect_rejected_without_erase(oversized, sizeof oversized);

    /* A schema-2 blob with a bad checksum must not be migrated/accepted. */
    stored_blob_v2_t old2;
    memset(&old2, 0, sizeof old2);
    old2.magic = STORED_CFG_MAGIC;
    old2.schema = 2;
    old2.payload_size = sizeof(stored_cfg_v2_t);
    old2.cfg.schema_version = 2;
    strcpy(old2.cfg.wifi_ssid, "OfficeNet");
    strcpy(old2.cfg.wifi_password, "office-secret");
    strcpy(old2.cfg.hostname, "signet-v2");
    old2.checksum = blob_checksum(&old2, sizeof old2);
    old2.checksum ^= 1u;
    expect_rejected_without_erase(&old2, sizeof old2);

    /* A schema-3 blob with a bad checksum must not be migrated/accepted. */
    stored_blob_v3_t old3;
    memset(&old3, 0, sizeof old3);
    old3.magic = STORED_CFG_MAGIC;
    old3.schema = 3;
    old3.payload_size = sizeof(stored_cfg_v3_t);
    old3.cfg.schema_version = 3;
    old3.cfg.wifi_count = 1;
    strcpy(old3.cfg.wifi_networks[0].ssid, "StoredNet");
    old3.cfg.wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
    strcpy(old3.cfg.wifi_networks[0].password, "stored-pass-123");
    strcpy(old3.cfg.hostname, "signet-stored");
    old3.checksum = blob_checksum(&old3, sizeof old3);
    old3.checksum ^= 1u;
    expect_rejected_without_erase(&old3, sizeof old3);

    /* A schema-4 blob with a bad checksum must not be migrated/accepted. */
    stored_blob_v4_t old4;
    memset(&old4, 0, sizeof old4);
    old4.magic = STORED_CFG_MAGIC;
    old4.schema = 4;
    old4.payload_size = sizeof(stored_cfg_v4_t);
    old4.cfg.schema_version = 4;
    old4.cfg.wifi_count = 1;
    strcpy(old4.cfg.wifi_networks[0].ssid, "StoredNet");
    old4.cfg.wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
    strcpy(old4.cfg.wifi_networks[0].password, "stored-pass-123");
    strcpy(old4.cfg.hostname, "signet-stored");
    old4.cfg.led_brightness = 1;
    old4.cfg.quiet_enabled = true;
    old4.cfg.quiet_grace_seconds = 60;
    old4.checksum = blob_checksum(&old4, sizeof old4);
    old4.checksum ^= 1u;
    expect_rejected_without_erase(&old4, sizeof old4);
}

static void test_save_uses_stored_namespace_and_validates(void)
{
    nvs_mock_reset();
    signet_config_t cfg;
    make_valid_config(&cfg);
    CHECK(signet_config_nvs_save(&cfg) == ESP_OK);
    CHECK(nvs_mock_has_namespace(STORED_CFG_NAMESPACE));
    CHECK(nvs_mock_has(STORED_CFG_NAMESPACE, STORED_CFG_KEY));
    CHECK(!nvs_mock_has_namespace("signet_cfg"));
    CHECK(nvs_mock_erase_calls() == 0);

    stored_blob_t saved;
    size_t saved_len = sizeof saved;
    CHECK(nvs_mock_get_blob_copy(STORED_CFG_NAMESPACE, STORED_CFG_KEY,
                                 &saved, &saved_len));
    CHECK(saved_len == sizeof saved);
    CHECK(saved.magic == STORED_CFG_MAGIC);
    CHECK(saved.schema == SIGNET_CFG_SCHEMA_VERSION);
    CHECK(saved.checksum == blob_checksum(&saved, sizeof saved));
    signet_config_t got;
    CHECK(signet_config_nvs_load(&got) == ESP_OK);
    check_config_equal(&got, &cfg);

    signet_config_t invalid = cfg;
    invalid.wifi_count = 0;
    CHECK(signet_config_nvs_save(&invalid) != ESP_OK);
    invalid = cfg;
    invalid.led_brightness = 101;
    CHECK(signet_config_nvs_save(&invalid) != ESP_OK);
    invalid = cfg;
    invalid.quiet_grace_seconds = 4;
    CHECK(signet_config_nvs_save(&invalid) != ESP_OK);
}

int main(void)
{
    RUN_TEST(test_schema5_loads_from_stored_namespace_without_erase);
    RUN_TEST(test_schema4_blob_migrates_to_schema5_with_ap_defaults);
    RUN_TEST(test_schema3_blob_migrates_to_schema5_defaults);
    RUN_TEST(test_schema5_roundtrip);
    RUN_TEST(test_schema2_migrates_to_schema5_in_stored_namespace);
    RUN_TEST(test_schema1_migrates_to_schema5_in_stored_namespace);
    RUN_TEST(test_corrupt_blobs_rejected_without_erase);
    RUN_TEST(test_save_uses_stored_namespace_and_validates);
    printf("test_config_nvs: all tests passed\n");
    return 0;
}
