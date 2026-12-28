/* Host tests for config NVS load/save and schema migrations. */
#include <stdio.h>
#include <string.h>

#include "signet_config.h"
#include "nvs.h"
#include "nvs_mock.h"
#include "test_util.h"

/* Legacy persisted storage identity; must stay byte-for-byte compatible. */
#define LEGACY_CFG_NAMESPACE "mira_cfg"
#define LEGACY_CFG_KEY "config"
#define LEGACY_CFG_MAGIC 0x4d495241u /* "MIRA" */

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
} legacy_cfg_v1_t;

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
} legacy_cfg_v2_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    signet_config_t cfg;
    uint32_t checksum;
} legacy_blob_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    legacy_cfg_v2_t cfg;
    uint32_t checksum;
} legacy_blob_v2_t;

typedef struct {
    uint32_t magic;
    uint16_t schema;
    uint16_t payload_size;
    legacy_cfg_v1_t cfg;
    uint32_t checksum;
} legacy_blob_v1_t;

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
    memset(cfg, 0, sizeof *cfg);
    cfg->schema_version = SIGNET_CFG_SCHEMA_VERSION;
    cfg->wifi_count = 2;
    strcpy(cfg->wifi_networks[0].ssid, "LegacyNet");
    cfg->wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
    strcpy(cfg->wifi_networks[0].password, "legacy-pass-123");
    strcpy(cfg->wifi_networks[1].ssid, "40C3");
    cfg->wifi_networks[1].security = SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
    strcpy(cfg->wifi_networks[1].identity, "40C3");
    strcpy(cfg->wifi_networks[1].password, "40C3");
    strcpy(cfg->hostname, "mira-one");
    cfg->vpn_enabled = true;
    strcpy(cfg->vpn_auth_key, "hskey-auth-legacy");
    strcpy(cfg->vpn_control_url, "https://headscale.example");
    strcpy(cfg->vpn_control_public_key, "mkey:0123456789abcdef");
    strcpy(cfg->vpn_hostname, "signet-vpn");
    cfg->web_https = true;
    cfg->web_tailnet_only = true;
    cfg->same_user_only = true;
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
}

static void test_schema3_loads_from_legacy_namespace_without_erase(void)
{
    nvs_mock_reset();
    signet_config_t cfg;
    make_valid_config(&cfg);
    legacy_blob_t blob;
    memset(&blob, 0, sizeof blob);
    blob.magic = LEGACY_CFG_MAGIC;
    blob.schema = SIGNET_CFG_SCHEMA_VERSION;
    blob.payload_size = sizeof(signet_config_t);
    blob.cfg = cfg;
    blob.checksum = blob_checksum(&blob, sizeof blob);
    CHECK(nvs_mock_set_blob(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY, &blob, sizeof blob));

    uint8_t before[sizeof blob];
    size_t before_len = sizeof before;
    CHECK(nvs_mock_get_blob_copy(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY,
                                 before, &before_len));
    CHECK(before_len == sizeof blob);

    signet_config_t out;
    memset(&out, 0, sizeof out);
    CHECK(signet_config_nvs_load(&out) == ESP_OK);
    check_config_equal(&out, &cfg);
    CHECK(nvs_mock_erase_calls() == 0);
    CHECK(nvs_mock_has(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY));
    CHECK(!nvs_mock_has_namespace("signet_cfg"));

    uint8_t after[sizeof blob];
    size_t after_len = sizeof after;
    CHECK(nvs_mock_get_blob_copy(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY,
                                 after, &after_len));
    CHECK(after_len == before_len);
    CHECK(memcmp(before, after, before_len) == 0);
}

static void test_schema2_migrates_to_schema3_in_legacy_namespace(void)
{
    nvs_mock_reset();
    legacy_blob_v2_t old;
    memset(&old, 0, sizeof old);
    old.magic = LEGACY_CFG_MAGIC;
    old.schema = 2;
    old.payload_size = sizeof(legacy_cfg_v2_t);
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
    CHECK(nvs_mock_set_blob(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY, &old, sizeof old));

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
    CHECK(nvs_mock_erase_calls() == 0);

    legacy_blob_t saved;
    size_t saved_len = sizeof saved;
    CHECK(nvs_mock_get_blob_copy(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY,
                                 &saved, &saved_len));
    CHECK(saved_len == sizeof saved);
    CHECK(saved.magic == LEGACY_CFG_MAGIC);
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

static void test_schema1_migrates_to_schema3_in_legacy_namespace(void)
{
    nvs_mock_reset();
    legacy_blob_v1_t old;
    memset(&old, 0, sizeof old);
    old.magic = LEGACY_CFG_MAGIC;
    old.schema = 1;
    old.payload_size = sizeof(legacy_cfg_v1_t);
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
    CHECK(nvs_mock_set_blob(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY, &old, sizeof old));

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
    CHECK(nvs_mock_erase_calls() == 0);

    legacy_blob_t saved;
    size_t saved_len = sizeof saved;
    CHECK(nvs_mock_get_blob_copy(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY,
                                 &saved, &saved_len));
    CHECK(saved_len == sizeof saved);
    CHECK(saved.magic == LEGACY_CFG_MAGIC);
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
    CHECK(nvs_mock_set_blob(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY, data, len));
    uint8_t before[sizeof(legacy_blob_t) + 8];
    size_t before_len = sizeof before;
    CHECK(nvs_mock_get_blob_copy(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY,
                                 before, &before_len));
    CHECK(before_len == len);

    signet_config_t out;
    memset(&out, 0x5a, sizeof out);
    CHECK(signet_config_nvs_load(&out) != ESP_OK);
    CHECK(nvs_mock_erase_calls() == 0);
    CHECK(nvs_mock_has(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY));
    uint8_t after[sizeof(legacy_blob_t) + 8];
    size_t after_len = sizeof after;
    CHECK(nvs_mock_get_blob_copy(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY,
                                 after, &after_len));
    CHECK(after_len == before_len);
    CHECK(memcmp(before, after, before_len) == 0);
}

static void test_corrupt_blobs_rejected_without_erase(void)
{
    signet_config_t cfg;
    make_valid_config(&cfg);
    legacy_blob_t good;
    memset(&good, 0, sizeof good);
    good.magic = LEGACY_CFG_MAGIC;
    good.schema = SIGNET_CFG_SCHEMA_VERSION;
    good.payload_size = sizeof(signet_config_t);
    good.cfg = cfg;
    good.checksum = blob_checksum(&good, sizeof good);

    legacy_blob_t bad = good;
    bad.magic ^= 1u;
    bad.checksum = blob_checksum(&bad, sizeof bad);
    expect_rejected_without_erase(&bad, sizeof bad);

    bad = good;
    bad.schema = 4;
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

    uint8_t oversized[sizeof(legacy_blob_t) + 4];
    memcpy(oversized, &good, sizeof good);
    memset(oversized + sizeof good, 0xaa, 4);
    expect_rejected_without_erase(oversized, sizeof oversized);

    /* A schema-2 blob with a bad checksum must not be migrated/accepted. */
    legacy_blob_v2_t old2;
    memset(&old2, 0, sizeof old2);
    old2.magic = LEGACY_CFG_MAGIC;
    old2.schema = 2;
    old2.payload_size = sizeof(legacy_cfg_v2_t);
    old2.cfg.schema_version = 2;
    strcpy(old2.cfg.wifi_ssid, "OfficeNet");
    strcpy(old2.cfg.wifi_password, "office-secret");
    strcpy(old2.cfg.hostname, "signet-v2");
    old2.checksum = blob_checksum(&old2, sizeof old2);
    old2.checksum ^= 1u;
    expect_rejected_without_erase(&old2, sizeof old2);
}

static void test_save_uses_legacy_namespace_and_validates(void)
{
    nvs_mock_reset();
    signet_config_t cfg;
    make_valid_config(&cfg);
    CHECK(signet_config_nvs_save(&cfg) == ESP_OK);
    CHECK(nvs_mock_has_namespace(LEGACY_CFG_NAMESPACE));
    CHECK(nvs_mock_has(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY));
    CHECK(!nvs_mock_has_namespace("signet_cfg"));
    CHECK(nvs_mock_erase_calls() == 0);

    legacy_blob_t saved;
    size_t saved_len = sizeof saved;
    CHECK(nvs_mock_get_blob_copy(LEGACY_CFG_NAMESPACE, LEGACY_CFG_KEY,
                                 &saved, &saved_len));
    CHECK(saved_len == sizeof saved);
    CHECK(saved.magic == LEGACY_CFG_MAGIC);
    CHECK(saved.schema == SIGNET_CFG_SCHEMA_VERSION);
    CHECK(saved.checksum == blob_checksum(&saved, sizeof saved));
    signet_config_t got;
    CHECK(signet_config_nvs_load(&got) == ESP_OK);
    check_config_equal(&got, &cfg);

    signet_config_t invalid = cfg;
    invalid.wifi_count = 0;
    CHECK(signet_config_nvs_save(&invalid) != ESP_OK);
}

int main(void)
{
    RUN_TEST(test_schema3_loads_from_legacy_namespace_without_erase);
    RUN_TEST(test_schema2_migrates_to_schema3_in_legacy_namespace);
    RUN_TEST(test_schema1_migrates_to_schema3_in_legacy_namespace);
    RUN_TEST(test_corrupt_blobs_rejected_without_erase);
    RUN_TEST(test_save_uses_legacy_namespace_and_validates);
    printf("test_config_nvs: all tests passed\n");
    return 0;
}
