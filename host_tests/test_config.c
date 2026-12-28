/* Host tests for configuration validation, JSON updates and public output. */
#include <stdio.h>
#include <string.h>

#include "signet_config.h"
#include "test_util.h"

static void set_valid(signet_config_t *c)
{
    signet_config_defaults(c);
    c->wifi_count = 1;
    strcpy(c->wifi_networks[0].ssid, "HomeNet");
    c->wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
    strcpy(c->wifi_networks[0].password, "secretpass");
    strcpy(c->hostname, "mira-one");
}

static void test_defaults_and_basic_validation(void)
{
    signet_config_t c;
    char err[96];
    signet_config_defaults(&c);
    CHECK(SIGNET_CFG_SCHEMA_VERSION == 5);
    CHECK(c.schema_version == SIGNET_CFG_SCHEMA_VERSION);
    CHECK(c.schema_version == 5);
    CHECK(c.wifi_count == 0);
    CHECK(strcmp(c.hostname, "mira-one") == 0);
    CHECK(!c.vpn_enabled);
    CHECK(c.web_https && c.web_tailnet_only && !c.same_user_only);
    CHECK(c.led_brightness == 15);
    CHECK(c.quiet_enabled == true);
    CHECK(c.quiet_grace_seconds == 60);
    CHECK(c.setup_ap_ssid[0] == '\0');
    CHECK(strcmp(c.setup_ap_password, SIGNET_SETUP_AP_DEFAULT_PASSPHRASE) == 0);
    CHECK(strcmp(c.setup_ap_password, "signetone-setup") == 0);
    CHECK(c.setup_ap_security == SIGNET_AP_SECURITY_WPA2_PSK);
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_INVALID); /* no network */

    set_valid(&c);
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);

    /* PSK must be 8..63 bytes; open networks carry no credentials. */
    c.wifi_networks[0].password[0] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_INVALID);
    strcpy(c.wifi_networks[0].password, "1234567");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_INVALID);
    strcpy(c.wifi_networks[0].password, "12345678");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    memset(c.wifi_networks[0].password, 'x', 64);
    c.wifi_networks[0].password[64] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_INVALID);

    set_valid(&c);
    strcpy(c.wifi_networks[0].ssid, "");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_INVALID);
    memset(c.wifi_networks[0].ssid, 'a', 33);
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_RANGE);
}

static void test_setup_ap_validation_and_helpers(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);

    /* Empty SSID means auto-generate SIGNET-ONE-XXXX. */
    c.setup_ap_ssid[0] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    strcpy(c.setup_ap_ssid, "My Setup AP");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    memset(c.setup_ap_ssid, 'a', 32);
    c.setup_ap_ssid[32] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    memset(c.setup_ap_ssid, 'a', 33);
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    set_valid(&c);
    strcpy(c.setup_ap_ssid, "Bad\nSSID");
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    c.setup_ap_ssid[0] = (char)0x7f;
    c.setup_ap_ssid[1] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    set_valid(&c);
    memset(c.setup_ap_ssid, 'a', sizeof c.setup_ap_ssid);
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);

    /* AP password must be printable 8..63 characters. */
    set_valid(&c);
    strcpy(c.setup_ap_password, "12345678");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    memset(c.setup_ap_password, 'p', 63);
    c.setup_ap_password[63] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    strcpy(c.setup_ap_password, "1234567");
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    strcpy(c.setup_ap_password, "");
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    memset(c.setup_ap_password, 'p', 64);
    c.setup_ap_password[64] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    strcpy(c.setup_ap_password, "good-pass1");
    c.setup_ap_password[3] = '\n';
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    strcpy(c.setup_ap_password, "good-pass1");
    c.setup_ap_password[3] = (char)0x7f;
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    set_valid(&c);
    memset(c.setup_ap_password, 'p', sizeof c.setup_ap_password);
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);

    /* Only the three closed security modes are accepted. */
    set_valid(&c);
    c.setup_ap_security = SIGNET_AP_SECURITY_WPA2_PSK;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.setup_ap_security = SIGNET_AP_SECURITY_WPA2_WPA3_PSK;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.setup_ap_security = SIGNET_AP_SECURITY_WPA3_PSK;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.setup_ap_security = (uint8_t)SIGNET_AP_SECURITY_WPA3_PSK + 1;
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    c.setup_ap_security = 0xff;
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);

    CHECK(strcmp(signet_ap_security_name(SIGNET_AP_SECURITY_WPA2_PSK), "wpa2-psk") == 0);
    CHECK(strcmp(signet_ap_security_name(SIGNET_AP_SECURITY_WPA2_WPA3_PSK),
                 "wpa2-wpa3-psk") == 0);
    CHECK(strcmp(signet_ap_security_name(SIGNET_AP_SECURITY_WPA3_PSK), "wpa3-psk") == 0);
    uint8_t sec = 0xff;
    CHECK(signet_ap_security_parse("wpa2-psk", &sec) && sec == SIGNET_AP_SECURITY_WPA2_PSK);
    CHECK(signet_ap_security_parse("wpa2-wpa3-psk", &sec) &&
          sec == SIGNET_AP_SECURITY_WPA2_WPA3_PSK);
    CHECK(signet_ap_security_parse("wpa3-psk", &sec) && sec == SIGNET_AP_SECURITY_WPA3_PSK);
    CHECK(!signet_ap_security_parse("open", &sec));
    CHECK(!signet_ap_security_parse("wep", &sec));
    CHECK(!signet_ap_security_parse("", &sec));
    CHECK(!signet_ap_security_parse("wpa2-psk", NULL));
    CHECK(!signet_ap_security_parse(NULL, &sec));
}

static void test_setup_ap_json_and_public(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);

    const char *j_schema = "{\"schema_version\":5}";
    CHECK(signet_config_apply_json(&c, j_schema, strlen(j_schema), err, sizeof err) == SIGNET_CFG_OK);

    const char *j_ssid = "{\"setup_ap_ssid\":\"Signet Field AP\"}";
    CHECK(signet_config_apply_json(&c, j_ssid, strlen(j_ssid), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(strcmp(c.setup_ap_ssid, "Signet Field AP") == 0);
    const char *j_ssid_clear = "{\"setup_ap_ssid\":\"\"}";
    CHECK(signet_config_apply_json(&c, j_ssid_clear, strlen(j_ssid_clear), err, sizeof err) ==
          SIGNET_CFG_OK);
    CHECK(c.setup_ap_ssid[0] == '\0');
    const char *j_ssid_custom = "{\"setup_ap_ssid\":\"MySetup\"}";
    CHECK(signet_config_apply_json(&c, j_ssid_custom, strlen(j_ssid_custom), err, sizeof err) ==
          SIGNET_CFG_OK);
    CHECK(strcmp(c.setup_ap_ssid, "MySetup") == 0);

    const char *j_sec = "{\"setup_ap_security\":\"wpa2-wpa3-psk\"}";
    CHECK(signet_config_apply_json(&c, j_sec, strlen(j_sec), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.setup_ap_security == SIGNET_AP_SECURITY_WPA2_WPA3_PSK);
    const char *j_sec2 = "{\"setup_ap_security\":\"wpa3-psk\"}";
    CHECK(signet_config_apply_json(&c, j_sec2, strlen(j_sec2), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.setup_ap_security == SIGNET_AP_SECURITY_WPA3_PSK);

    /* Blank password preserves the stored value; nonblank replaces it. */
    const char *j_pass_blank = "{\"setup_ap_password\":\"\"}";
    CHECK(signet_config_apply_json(&c, j_pass_blank, strlen(j_pass_blank), err, sizeof err) ==
          SIGNET_CFG_OK);
    CHECK(strcmp(c.setup_ap_password, "signetone-setup") == 0);
    const char *j_pass = "{\"setup_ap_password\":\"ap-secret-pass\"}";
    CHECK(signet_config_apply_json(&c, j_pass, strlen(j_pass), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(strcmp(c.setup_ap_password, "ap-secret-pass") == 0);
    CHECK(signet_config_apply_json(&c, j_pass_blank, strlen(j_pass_blank), err, sizeof err) ==
          SIGNET_CFG_OK);
    CHECK(strcmp(c.setup_ap_password, "ap-secret-pass") == 0);

    signet_config_t before = c;
    const char *bad_ap_json[] = {
        "{\"setup_ap_security\":\"open\"}",
        "{\"setup_ap_security\":\"wep\"}",
        "{\"setup_ap_security\":\"WPA2-PSK\"}",
        "{\"setup_ap_security\":0}",
        "{\"setup_ap_security\":null}",
        "{\"setup_ap_ssid\":123}",
        "{\"setup_ap_ssid\":null}",
        "{\"setup_ap_password\":123}",
        "{\"setup_ap_password\":null}",
        "{\"setup_ap_ssid\":\"Bad\\nSSID\"}",
        "{\"setup_ap_password\":\"short\"}",
        "{\"setup_ap_password\":\"bad pass\\n\"}",
        "{\"schema_version\":4}",
        "{\"schema_version\":6}",
    };
    for (size_t i = 0; i < sizeof bad_ap_json / sizeof bad_ap_json[0]; i++) {
        signet_cfg_err_t rc =
            signet_config_apply_json(&c, bad_ap_json[i], strlen(bad_ap_json[i]), err, sizeof err);
        CHECK(rc != SIGNET_CFG_OK);
        CHECK(memcmp(&c, &before, sizeof c) == 0);
    }
    char long_ssid[128];
    snprintf(long_ssid, sizeof long_ssid, "{\"setup_ap_ssid\":\"%s\"}",
             "abcdefghijklmnopqrstuvwxyz0123456"); /* 33 chars */
    CHECK(signet_config_apply_json(&c, long_ssid, strlen(long_ssid), err, sizeof err) !=
          SIGNET_CFG_OK);
    CHECK(memcmp(&c, &before, sizeof c) == 0);
    char long_pass[160];
    snprintf(long_pass, sizeof long_pass, "{\"setup_ap_password\":\"%s\"}",
             "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijkl012"); /* 64 chars */
    CHECK(signet_config_apply_json(&c, long_pass, strlen(long_pass), err, sizeof err) !=
          SIGNET_CFG_OK);
    CHECK(memcmp(&c, &before, sizeof c) == 0);

    char out[2048];
    size_t n = signet_config_public_json(&c, out, sizeof out);
    CHECK(n > 0 && n < sizeof out);
    CHECK(strstr(out, "\"schema_version\":5") != NULL);
    CHECK(strstr(out, "\"setup_ap_ssid\":\"MySetup\"") != NULL);
    CHECK(strstr(out, "\"setup_ap_security\":\"wpa3-psk\"") != NULL);
    CHECK(strstr(out, "\"has_setup_ap_password\":true") != NULL);
    CHECK(strstr(out, "ap-secret-pass") == NULL);
    CHECK(strstr(out, "signetone-setup") == NULL);
}

static void test_display_settings_validation(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);
    CHECK(c.led_brightness == 15);
    CHECK(c.quiet_enabled == true);
    CHECK(c.quiet_grace_seconds == 60);

    c.led_brightness = 0;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.led_brightness = 100;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.led_brightness = 101;
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);

    set_valid(&c);
    c.quiet_enabled = false;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.quiet_grace_seconds = 5;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.quiet_grace_seconds = 4;
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    c.quiet_grace_seconds = 86400;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.quiet_grace_seconds = 86401;
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
}

static void test_display_settings_json_partial_and_public(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);

    const char *j_schema = "{\"schema_version\":5}";
    CHECK(signet_config_apply_json(&c, j_schema, strlen(j_schema), err, sizeof err) == SIGNET_CFG_OK);

    const char *j_led = "{\"led_brightness\":42}";
    CHECK(signet_config_apply_json(&c, j_led, strlen(j_led), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.led_brightness == 42);
    CHECK(c.quiet_enabled == true);
    CHECK(c.quiet_grace_seconds == 60);

    const char *j_quiet = "{\"quiet_enabled\":false}";
    CHECK(signet_config_apply_json(&c, j_quiet, strlen(j_quiet), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.led_brightness == 42);
    CHECK(c.quiet_enabled == false);
    CHECK(c.quiet_grace_seconds == 60);

    const char *j_grace = "{\"quiet_grace_seconds\":300}";
    CHECK(signet_config_apply_json(&c, j_grace, strlen(j_grace), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.led_brightness == 42);
    CHECK(c.quiet_enabled == false);
    CHECK(c.quiet_grace_seconds == 300);

    char out[2048];
    size_t n = signet_config_public_json(&c, out, sizeof out);
    CHECK(n > 0 && n < sizeof out);
    CHECK(strstr(out, "\"schema_version\":5") != NULL);
    CHECK(strstr(out, "\"led_brightness\":42") != NULL);
    CHECK(strstr(out, "\"quiet_enabled\":false") != NULL);
    CHECK(strstr(out, "\"quiet_grace_seconds\":300") != NULL);

    const char *j_bounds =
        "{\"led_brightness\":100,\"quiet_enabled\":true,\"quiet_grace_seconds\":86400}";
    CHECK(signet_config_apply_json(&c, j_bounds, strlen(j_bounds), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.led_brightness == 100);
    CHECK(c.quiet_enabled == true);
    CHECK(c.quiet_grace_seconds == 86400);
    const char *j_bounds_low =
        "{\"led_brightness\":0,\"quiet_enabled\":false,\"quiet_grace_seconds\":5}";
    CHECK(signet_config_apply_json(&c, j_bounds_low, strlen(j_bounds_low), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.led_brightness == 0);
    CHECK(c.quiet_enabled == false);
    CHECK(c.quiet_grace_seconds == 5);
}

static void test_multi_network_security_modes(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);

    /* Open and OWE networks. */
    c.wifi_networks[0].security = SIGNET_WIFI_SECURITY_OPEN;
    c.wifi_networks[0].password[0] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    strcpy(c.wifi_networks[0].password, "leftover");
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    c.wifi_networks[0].security = SIGNET_WIFI_SECURITY_OWE;
    c.wifi_networks[0].password[0] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);

    /* Enterprise allows short public credentials but requires both fields. */
    set_valid(&c);
    c.wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
    strcpy(c.wifi_networks[0].identity, "40C3");
    strcpy(c.wifi_networks[0].password, "40C3");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    c.wifi_networks[0].identity[0] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    strcpy(c.wifi_networks[0].identity, "40C3");
    c.wifi_networks[0].password[0] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    strcpy(c.wifi_networks[0].password, "40C3");
    /* PSK rejects an EAP identity and a short password. */
    c.wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    c.wifi_networks[0].identity[0] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);

    /* Second network with a duplicate SSID is rejected; ordering is preserved. */
    set_valid(&c);
    c.wifi_count = 2;
    memset(&c.wifi_networks[1], 0, sizeof c.wifi_networks[1]);
    strcpy(c.wifi_networks[1].ssid, "Cafe");
    c.wifi_networks[1].security = SIGNET_WIFI_SECURITY_OPEN;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    strcpy(c.wifi_networks[1].ssid, "HomeNet");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_INVALID);
    c.wifi_count = SIGNET_WIFI_MAX_NETWORKS + 1;
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_RANGE);

    CHECK(strcmp(signet_wifi_security_name(SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE),
                 "wpa3-enterprise") == 0);
    uint8_t sec = 0xff;
    CHECK(signet_wifi_security_parse("owe", &sec) && sec == SIGNET_WIFI_SECURITY_OWE);
    CHECK(!signet_wifi_security_parse("wep", &sec));
    CHECK(signet_wifi_security_from_auth(0) == SIGNET_WIFI_SECURITY_OPEN);
    CHECK(signet_wifi_security_from_auth(9) == SIGNET_WIFI_SECURITY_OWE);
    CHECK(signet_wifi_security_from_auth(6) == SIGNET_WIFI_SECURITY_WPA3_PSK);
    CHECK(signet_wifi_security_from_auth(14) == SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE);
    CHECK(signet_wifi_security_from_auth(15) == SIGNET_WIFI_SECURITY_WPA2_ENTERPRISE);
    CHECK(signet_wifi_security_from_auth(5) == SIGNET_WIFI_SECURITY_WPA2_ENTERPRISE);
}

static void test_hostname_rules(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);
    const char *good[] = {"mira-one", "mira1", "a", "a-b-c", "SignetOne"};
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
        strcpy(c.hostname, good[i]);
        CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    }
    const char *bad[] = {"", "-signet", "signet-", "signet one", "signet_one", "signet\n",
                         "signet.one", "signet@one"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        set_valid(&c);
        strcpy(c.hostname, bad[i]);
        CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    }
    set_valid(&c);
    memset(c.hostname, 'a', 33);
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_RANGE);
    memset(c.hostname, 'a', 32);
    c.hostname[32] = '\0';
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
}

static void test_url_and_vpn_rules(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);
    const char *good[] = {"", "http://host:8080", "https://host/path",
                          "https://[2001:db8::1]:8443/abc", "http://192.0.2.1"};
    for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
        strcpy(c.vpn_control_url, good[i]);
        CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    }
    const char *bad[] = {"ftp://host", "javascript:alert(1)", "http://",
                         "https:// host", " https://host", "https://host ",
                         "http://ho st", "http://host\n"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        set_valid(&c);
        strcpy(c.vpn_control_url, bad[i]);
        CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    }
    set_valid(&c);
    memset(c.vpn_control_url, 'a', 129);
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_RANGE);

    set_valid(&c);
    c.vpn_enabled = true;
    /* Empty auth key selects interactive browser login. */
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    strcpy(c.vpn_auth_key, "hskey-auth-abc123");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    strcpy(c.vpn_control_public_key, "mkey:not printable\n");
    CHECK(signet_config_validate(&c, err, sizeof err) != SIGNET_CFG_OK);
    strcpy(c.vpn_control_public_key, "mkey:0123456789abcdef");
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_OK);
    memset(c.vpn_auth_key, 'k', 129);
    CHECK(signet_config_validate(&c, err, sizeof err) == SIGNET_CFG_ERR_RANGE);
}

static void test_malformed_and_invalid_json_leave_config_unchanged(void)
{
    signet_config_t c, before;
    char err[96];
    set_valid(&c);
    strcpy(c.vpn_auth_key, "hskey-auth-original");
    strcpy(c.vpn_control_url, "https://headscale.example");
    before = c;
    const char *bad_json[] = {
        "{", "{\"wifi_ssid\":}", "{\"wifi_ssid\": 12}",
        "{\"vpn_enabled\": \"yes\"}", "[]", "null", "{\"wifi_ssid\":\"x\"} trailing",
        "{\"hostname\":\"bad name\"}", "{\"vpn_control_url\":\"ftp://x\"}",
        "{\"unknown_field\":123}",
        "{\"wifi_password\":null}",
        "{\"wifi_ssid\":null}",
        "{\"vpn_enabled\":null}",
        "{\"web_https\":null}",
        "{\"web_tailnet_only\":\"yes\"}",
        "{\"same_user_only\":1}",
        "{\"wifi_networks\":\"HomeNet\"}",
        "{\"wifi_networks\":[]}",
        "{\"wifi_networks\":[{\"ssid\":\"HomeNet\"}]}",
        "{\"wifi_networks\":[{\"ssid\":\"HomeNet\",\"security\":\"wep\"}]}",
        "{\"wifi_networks\":[{\"ssid\":\"NewNet\",\"security\":\"wpa2-psk\",\"password\":\"\"}]}",
        "{\"schema_version\":2}",
        "{\"schema_version\":3}",
        "{\"schema_version\":4}",
        "{\"schema_version\":6}",
        "{\"led_brightness\":-1}",
        "{\"led_brightness\":101}",
        "{\"led_brightness\":\"50\"}",
        "{\"led_brightness\":50.5}",
        "{\"led_brightness\":true}",
        "{\"led_brightness\":015}",
        "{\"led_brightness\":00}",
        "{\"quiet_enabled\":0}",
        "{\"quiet_enabled\":\"true\"}",
        "{\"quiet_enabled\":null}",
        "{\"quiet_grace_seconds\":4}",
        "{\"quiet_grace_seconds\":86401}",
        "{\"quiet_grace_seconds\":-1}",
        "{\"quiet_grace_seconds\":\"60\"}",
        "{\"quiet_grace_seconds\":60.0}",
        "{\"quiet_grace_seconds\":4294967296}",
        "{\"quiet_grace_seconds\":999999999999999999999999999}",
        "{\"quiet_grace_seconds\":060}",
        "{\"hostname\":\"changed\",\"led_brightness\":101}",
        "{\"hostname\":\"changed\",\"quiet_enabled\":1}",
        "{\"hostname\":\"changed\",\"quiet_grace_seconds\":60.0}",
    };
    for (size_t i = 0; i < sizeof bad_json / sizeof bad_json[0]; i++) {
        if (strcmp(bad_json[i], "{\"unknown_field\":123}") == 0) {
            CHECK(signet_config_apply_json(&c, bad_json[i], strlen(bad_json[i]), err, sizeof err) == SIGNET_CFG_OK);
            c = before; /* unknown fields are ignored */
            continue;
        }
        signet_cfg_err_t rc = signet_config_apply_json(&c, bad_json[i], strlen(bad_json[i]), err, sizeof err);
        CHECK(rc != SIGNET_CFG_OK);
        CHECK(memcmp(&c, &before, sizeof c) == 0);
    }
    char over[300];
    snprintf(over, sizeof over, "{\"vpn_control_url\":\"https://%0200d\"}", 0);
    CHECK(signet_config_apply_json(&c, over, strlen(over), err, sizeof err) != SIGNET_CFG_OK);
    CHECK(memcmp(&c, &before, sizeof c) == 0);
    const char *bad_host = "{\"hostname\":\"bad host\",\"wifi_ssid\":\"Other\"}";
    CHECK(signet_config_apply_json(&c, bad_host, strlen(bad_host), err, sizeof err) != SIGNET_CFG_OK);
    CHECK(memcmp(&c, &before, sizeof c) == 0);
}

static void test_update_preserves_omitted_and_blank_secrets(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);
    strcpy(c.vpn_auth_key, "hskey-auth-original");
    const char *j1 = "{\"hostname\":\"signet-two\",\"wifi_password\":\"\"}";
    CHECK(signet_config_apply_json(&c, j1, strlen(j1), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(strcmp(c.hostname, "signet-two") == 0);
    CHECK(strcmp(c.wifi_networks[0].password, "secretpass") == 0);
    const char *j2 = "{\"wifi_ssid\":\"NewNet\",\"vpn_auth_key\":\"\"}";
    CHECK(signet_config_apply_json(&c, j2, strlen(j2), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(strcmp(c.wifi_networks[0].ssid, "NewNet") == 0);
    CHECK(strcmp(c.wifi_networks[0].password, "secretpass") == 0);
    CHECK(strcmp(c.vpn_auth_key, "hskey-auth-original") == 0);
    const char *j3 = "{\"wifi_password\":\"newsecret\",\"vpn_auth_key\":\"hskey-auth-new\"}";
    CHECK(signet_config_apply_json(&c, j3, strlen(j3), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(strcmp(c.wifi_networks[0].password, "newsecret") == 0);
    CHECK(strcmp(c.vpn_auth_key, "hskey-auth-new") == 0);
    const char *j4 = "{\"vpn_enabled\":true,\"web_https\":false,\"web_tailnet_only\":false,\"same_user_only\":true}";
    CHECK(signet_config_apply_json(&c, j4, strlen(j4), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.vpn_enabled);
    CHECK(!c.web_https && !c.web_tailnet_only && c.same_user_only);
    /* Explicit null clears the saved key and selects interactive login. */
    const char *jnull = "{\"vpn_auth_key\":null}";
    CHECK(signet_config_apply_json(&c, jnull, strlen(jnull), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.vpn_enabled);
    CHECK(c.vpn_auth_key[0] == '\0');
    char esc[160];
    const char *j5 = "{\"wifi_ssid\":\"a\\\"b\\\\c\"}";
    CHECK(signet_config_apply_json(&c, j5, strlen(j5), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(strcmp(c.wifi_networks[0].ssid, "a\"b\\c") == 0);
    snprintf(esc, sizeof esc, "{\"wifi_ssid\":\"%s\"}", c.wifi_networks[0].ssid);
}

static void test_wifi_network_array_apply_and_preserve(void)
{
    signet_config_t c;
    char err[96];
    set_valid(&c);
    c.wifi_count = 2;
    memset(&c.wifi_networks[1], 0, sizeof c.wifi_networks[1]);
    strcpy(c.wifi_networks[1].ssid, "40C3");
    c.wifi_networks[1].security = SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
    strcpy(c.wifi_networks[1].identity, "40C3");
    strcpy(c.wifi_networks[1].password, "40C3");

    const char *j =
        "{\"wifi_networks\":["
        "{\"ssid\":\"HomeNet\",\"security\":\"wpa2-psk\",\"password\":\"\"},"
        "{\"ssid\":\"40C3\",\"security\":\"wpa3-enterprise\",\"identity\":\"40C3\"},"
        "{\"ssid\":\"Cafe\",\"security\":\"open\"},"
        "{\"ssid\":\"Office\",\"security\":\"wpa3-psk\",\"password\":\"office-pass\"}"
        "],\"hostname\":\"signet-two\"}";
    CHECK(signet_config_apply_json(&c, j, strlen(j), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.wifi_count == 4);
    CHECK(strcmp(c.hostname, "signet-two") == 0);
    CHECK(strcmp(c.wifi_networks[0].ssid, "HomeNet") == 0);
    CHECK(strcmp(c.wifi_networks[0].password, "secretpass") == 0);
    CHECK(c.wifi_networks[0].security == SIGNET_WIFI_SECURITY_WPA2_PSK);
    CHECK(strcmp(c.wifi_networks[1].password, "40C3") == 0);
    CHECK(strcmp(c.wifi_networks[1].identity, "40C3") == 0);
    CHECK(c.wifi_networks[2].security == SIGNET_WIFI_SECURITY_OPEN);
    CHECK(c.wifi_networks[2].password[0] == '\0');
    CHECK(strcmp(c.wifi_networks[3].ssid, "Office") == 0);
    CHECK(c.wifi_networks[3].security == SIGNET_WIFI_SECURITY_WPA3_PSK);
    CHECK(strcmp(c.wifi_networks[3].password, "office-pass") == 0);

    /* Changing a saved secured network to open clears its secrets. */
    const char *clear = "{\"wifi_networks\":[{\"ssid\":\"HomeNet\",\"security\":\"open\"}]}";
    CHECK(signet_config_apply_json(&c, clear, strlen(clear), err, sizeof err) == SIGNET_CFG_OK);
    CHECK(c.wifi_count == 1);
    CHECK(c.wifi_networks[0].password[0] == '\0');
    CHECK(c.wifi_networks[0].identity[0] == '\0');

    /* Too many networks and omissions do not partially mutate the config. */
    signet_config_t before = c;
    const char *too_many =
        "{\"wifi_networks\":["
        "{\"ssid\":\"a\",\"security\":\"open\"},"
        "{\"ssid\":\"b\",\"security\":\"open\"},"
        "{\"ssid\":\"c\",\"security\":\"open\"},"
        "{\"ssid\":\"d\",\"security\":\"open\"},"
        "{\"ssid\":\"e\",\"security\":\"open\"},"
        "{\"ssid\":\"f\",\"security\":\"open\"},"
        "{\"ssid\":\"g\",\"security\":\"open\"},"
        "{\"ssid\":\"h\",\"security\":\"open\"},"
        "{\"ssid\":\"i\",\"security\":\"open\"}]}";
    CHECK(signet_config_apply_json(&c, too_many, strlen(too_many), err, sizeof err) != SIGNET_CFG_OK);
    CHECK(memcmp(&c, &before, sizeof c) == 0);
}

static void test_public_json_never_contains_secrets(void)
{
    signet_config_t c;
    char out[2048];
    set_valid(&c);
    c.wifi_count = 2;
    memset(&c.wifi_networks[1], 0, sizeof c.wifi_networks[1]);
    strcpy(c.wifi_networks[1].ssid, "40C3");
    c.wifi_networks[1].security = SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
    strcpy(c.wifi_networks[1].identity, "40C3");
    strcpy(c.wifi_networks[1].password, "TOPSECRETEAP");
    strcpy(c.wifi_networks[0].password, "TOPSECRETWIFI");
    strcpy(c.vpn_auth_key, "TOPSECRETKEY");
    strcpy(c.vpn_control_url, "https://headscale.example");
    strcpy(c.vpn_control_public_key, "mkey:abcd");
    strcpy(c.vpn_hostname, "signet-one-vpn");
    size_t n = signet_config_public_json(&c, out, sizeof out);
    CHECK(n > 0 && n < sizeof out);
    CHECK(strstr(out, "\"schema_version\":5") != NULL);
    CHECK(strstr(out, "HomeNet") != NULL);
    CHECK(strstr(out, "wifi_networks") != NULL);
    CHECK(strstr(out, "\"security\":\"wpa3-enterprise\"") != NULL);
    CHECK(strstr(out, "40C3") != NULL);
    CHECK(strstr(out, "\"has_password\":true") != NULL);
    CHECK(strstr(out, "mira-one") != NULL);
    CHECK(strstr(out, "https://headscale.example") != NULL);
    CHECK(strstr(out, "mkey:abcd") != NULL);
    CHECK(strstr(out, "has_wifi_password") != NULL);
    CHECK(strstr(out, "has_wifi_password\":true") != NULL);
    CHECK(strstr(out, "has_vpn_auth_key\":true") != NULL);
    CHECK(strstr(out, "\"web_https\":true") != NULL);
    CHECK(strstr(out, "\"web_tailnet_only\":true") != NULL);
    CHECK(strstr(out, "\"same_user_only\":false") != NULL);
    CHECK(strstr(out, "\"led_brightness\":15") != NULL);
    CHECK(strstr(out, "\"quiet_enabled\":true") != NULL);
    CHECK(strstr(out, "\"quiet_grace_seconds\":60") != NULL);
    CHECK(strstr(out, "\"setup_ap_ssid\":\"\"") != NULL);
    CHECK(strstr(out, "\"setup_ap_security\":\"wpa2-psk\"") != NULL);
    CHECK(strstr(out, "\"has_setup_ap_password\":true") != NULL);
    CHECK(strstr(out, "signetone-setup") == NULL);
    CHECK(strstr(out, "TOPSECRETWIFI") == NULL);
    CHECK(strstr(out, "TOPSECRETEAP") == NULL);
    CHECK(strstr(out, "TOPSECRETKEY") == NULL);
    CHECK(strlen(out) == n);
    char tiny[5];
    size_t need = signet_config_public_json(&c, tiny, sizeof tiny);
    CHECK(need == n);
    CHECK(tiny[4] == '\0');
    CHECK(strlen(tiny) == 4);
    CHECK(signet_config_public_json(&c, NULL, 0) == n);
}

int main(void)
{
    test_defaults_and_basic_validation();
    test_setup_ap_validation_and_helpers();
    test_setup_ap_json_and_public();
    test_display_settings_validation();
    test_display_settings_json_partial_and_public();
    test_multi_network_security_modes();
    test_hostname_rules();
    test_url_and_vpn_rules();
    test_malformed_and_invalid_json_leave_config_unchanged();
    test_update_preserves_omitted_and_blank_secrets();
    test_wifi_network_array_apply_and_preserve();
    test_public_json_never_contains_secrets();
    printf("test_config: all tests passed\n");
    return 0;
}
