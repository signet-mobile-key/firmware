#include "signet_config.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap) {
        snprintf(err, cap, "%s", msg);
    }
}

static bool bounded_len(const char *s, size_t cap, size_t *out_len)
{
    const void *nul = memchr(s, '\0', cap);
    if (!nul) {
        return false;
    }
    *out_len = (size_t)((const char *)nul - s);
    return true;
}

static bool hostname_ok(const char *s, size_t max_len)
{
    size_t n;
    if (!s) {
        return false;
    }
    if (!bounded_len(s, max_len + 1, &n) || n == 0 || n > max_len) {
        return false;
    }
    if (s[0] == '-' || s[n - 1] == '-') {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '-')) {
            return false;
        }
    }
    return true;
}

static bool url_ok(const char *s, size_t *len_out)
{
    size_t n;
    if (!s || !bounded_len(s, SIGNET_VPN_URL_MAX + 1, &n)) {
        return false;
    }
    *len_out = n;
    if (n == 0) {
        return true;
    }
    const char *p;
    if (strncmp(s, "http://", 7) == 0) {
        p = s + 7;
    } else if (strncmp(s, "https://", 8) == 0) {
        p = s + 8;
    } else {
        return false;
    }
    if (*p == '\0' || *p == '/') {
        return false;
    }
    for (const char *q = p; *q; q++) {
        unsigned char c = (unsigned char)*q;
        if (c <= 0x20 || c == 0x7f) {
            return false;
        }
    }
    return true;
}

static bool printable_nonempty(const char *s, size_t max_len, size_t *len_out)
{
    size_t n;
    if (!s || !bounded_len(s, max_len + 1, &n) || n == 0 || n > max_len) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7e) {
            return false;
        }
    }
    *len_out = n;
    return true;
}

const char *signet_wifi_security_name(uint8_t security)
{
    switch ((signet_wifi_security_t)security) {
    case SIGNET_WIFI_SECURITY_OPEN: return "open";
    case SIGNET_WIFI_SECURITY_OWE: return "owe";
    case SIGNET_WIFI_SECURITY_WPA2_PSK: return "wpa2-psk";
    case SIGNET_WIFI_SECURITY_WPA3_PSK: return "wpa3-psk";
    case SIGNET_WIFI_SECURITY_WPA2_ENTERPRISE: return "wpa2-enterprise";
    case SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE: return "wpa3-enterprise";
    }
    return "open";
}

bool signet_wifi_security_parse(const char *name, uint8_t *out)
{
    if (!name || !out) {
        return false;
    }
    static const struct {
        const char *name;
        uint8_t security;
    } map[] = {
        {"open", SIGNET_WIFI_SECURITY_OPEN},
        {"owe", SIGNET_WIFI_SECURITY_OWE},
        {"wpa2-psk", SIGNET_WIFI_SECURITY_WPA2_PSK},
        {"wpa3-psk", SIGNET_WIFI_SECURITY_WPA3_PSK},
        {"wpa2-enterprise", SIGNET_WIFI_SECURITY_WPA2_ENTERPRISE},
        {"wpa3-enterprise", SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        if (strcmp(name, map[i].name) == 0) {
            *out = map[i].security;
            return true;
        }
    }
    return false;
}

uint8_t signet_wifi_security_from_auth(int authmode)
{
    /* Keep these values aligned with ESP-IDF wifi_auth_mode_t without making
     * the portable config component depend on the ESP-IDF Wi-Fi headers. */
    switch (authmode) {
    case 0: /* WIFI_AUTH_OPEN */
        return SIGNET_WIFI_SECURITY_OPEN;
    case 9: /* WIFI_AUTH_OWE */
        return SIGNET_WIFI_SECURITY_OWE;
    case 6: /* WIFI_AUTH_WPA3_PSK */
        return SIGNET_WIFI_SECURITY_WPA3_PSK;
    case 14: /* WIFI_AUTH_WPA3_ENTERPRISE */
        return SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
    case 2: /* WIFI_AUTH_WPA_PSK */
    case 3: /* WIFI_AUTH_WPA2_PSK */
    case 4: /* WIFI_AUTH_WPA_WPA2_PSK */
    case 7: /* WIFI_AUTH_WPA2_WPA3_PSK */
        return SIGNET_WIFI_SECURITY_WPA2_PSK;
    case 5: /* WIFI_AUTH_ENTERPRISE / WPA2_ENTERPRISE */
    case 15: /* WIFI_AUTH_WPA2_WPA3_ENTERPRISE */
    case 16: /* WIFI_AUTH_WPA_ENTERPRISE */
        return SIGNET_WIFI_SECURITY_WPA2_ENTERPRISE;
    default:
        return SIGNET_WIFI_SECURITY_WPA2_PSK;
    }
}

const char *signet_ap_security_name(uint8_t security)
{
    switch ((signet_ap_security_t)security) {
    case SIGNET_AP_SECURITY_WPA2_PSK: return "wpa2-psk";
    case SIGNET_AP_SECURITY_WPA2_WPA3_PSK: return "wpa2-wpa3-psk";
    case SIGNET_AP_SECURITY_WPA3_PSK: return "wpa3-psk";
    }
    return "wpa2-psk";
}

bool signet_ap_security_parse(const char *name, uint8_t *out)
{
    if (!name || !out) {
        return false;
    }
    static const struct {
        const char *name;
        uint8_t security;
    } map[] = {
        {"wpa2-psk", SIGNET_AP_SECURITY_WPA2_PSK},
        {"wpa2-wpa3-psk", SIGNET_AP_SECURITY_WPA2_WPA3_PSK},
        {"wpa3-psk", SIGNET_AP_SECURITY_WPA3_PSK},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
        if (strcmp(name, map[i].name) == 0) {
            *out = map[i].security;
            return true;
        }
    }
    return false;
}

void signet_config_defaults(signet_config_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    out->schema_version = SIGNET_CFG_SCHEMA_VERSION;
    /* Preserved default/live hostname, kept unchanged for DNS/ACME/Headscale
     * provisioning compatibility. Existing stored hostnames are never
     * overwritten by this default. */
    strcpy(out->hostname, "mira-one");
    out->vpn_enabled = false;
    out->web_https = true;
    out->web_tailnet_only = true;
    out->same_user_only = false;
    out->led_brightness = 15;
    out->quiet_enabled = true;
    out->quiet_grace_seconds = 60;
    strcpy(out->setup_ap_password, SIGNET_SETUP_AP_DEFAULT_PASSPHRASE);
    out->setup_ap_security = SIGNET_AP_SECURITY_WPA2_PSK;
}

signet_cfg_err_t signet_config_validate(const signet_config_t *cfg, char *err, size_t err_cap)
{
    if (!cfg) {
        set_err(err, err_cap, "missing config");
        return SIGNET_CFG_ERR_INVALID;
    }
    if (cfg->schema_version != SIGNET_CFG_SCHEMA_VERSION) {
        set_err(err, err_cap, "unsupported config schema");
        return SIGNET_CFG_ERR_UNSUPPORTED;
    }

    size_t n;
    if (cfg->wifi_count == 0) {
        set_err(err, err_cap, "at least one Wi-Fi network is required");
        return SIGNET_CFG_ERR_INVALID;
    }
    if (cfg->wifi_count > SIGNET_WIFI_MAX_NETWORKS) {
        set_err(err, err_cap, "too many Wi-Fi networks");
        return SIGNET_CFG_ERR_RANGE;
    }
    for (uint8_t i = 0; i < cfg->wifi_count; i++) {
        const signet_wifi_network_t *nw = &cfg->wifi_networks[i];
        size_t ssid_len, pass_len, id_len;
        if (!bounded_len(nw->ssid, sizeof nw->ssid, &ssid_len)) {
            set_err(err, err_cap, "Wi-Fi SSID is not terminated");
            return SIGNET_CFG_ERR_RANGE;
        }
        if (ssid_len == 0) {
            set_err(err, err_cap, "Wi-Fi SSID is required");
            return SIGNET_CFG_ERR_INVALID;
        }
        if (ssid_len > SIGNET_WIFI_SSID_MAX) {
            set_err(err, err_cap, "Wi-Fi SSID is too long");
            return SIGNET_CFG_ERR_RANGE;
        }
        if (!bounded_len(nw->password, sizeof nw->password, &pass_len)) {
            set_err(err, err_cap, "Wi-Fi password is not terminated");
            return SIGNET_CFG_ERR_RANGE;
        }
        if (!bounded_len(nw->identity, sizeof nw->identity, &id_len)) {
            set_err(err, err_cap, "Wi-Fi identity is not terminated");
            return SIGNET_CFG_ERR_RANGE;
        }
        if (nw->security > SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE) {
            set_err(err, err_cap, "unsupported Wi-Fi security mode");
            return SIGNET_CFG_ERR_INVALID;
        }
        if (nw->security == SIGNET_WIFI_SECURITY_OPEN || nw->security == SIGNET_WIFI_SECURITY_OWE) {
            if (pass_len != 0 || id_len != 0) {
                set_err(err, err_cap, "open/OWE Wi-Fi must not carry credentials");
                return SIGNET_CFG_ERR_INVALID;
            }
        } else if (nw->security == SIGNET_WIFI_SECURITY_WPA2_PSK ||
                   nw->security == SIGNET_WIFI_SECURITY_WPA3_PSK) {
            if (pass_len < 8 || pass_len > 63) {
                set_err(err, err_cap, "Wi-Fi PSK must be 8-63 characters");
                return SIGNET_CFG_ERR_INVALID;
            }
            if (id_len != 0) {
                set_err(err, err_cap, "PSK Wi-Fi must not carry an identity");
                return SIGNET_CFG_ERR_INVALID;
            }
        } else {
            /* Enterprise credentials are commonly shorter than 8 characters
             * (e.g. lab/public accounts), so do not apply the PSK length rule. */
            if (!printable_nonempty(nw->identity, SIGNET_WIFI_IDENTITY_MAX, &id_len)) {
                set_err(err, err_cap, "Wi-Fi enterprise identity is required and must be printable");
                return SIGNET_CFG_ERR_INVALID;
            }
            if (!printable_nonempty(nw->password, SIGNET_WIFI_PASS_MAX, &pass_len)) {
                set_err(err, err_cap, "Wi-Fi enterprise password is required and must be printable");
                return SIGNET_CFG_ERR_INVALID;
            }
        }
        for (uint8_t j = 0; j < i; j++) {
            if (strcmp(nw->ssid, cfg->wifi_networks[j].ssid) == 0) {
                set_err(err, err_cap, "duplicate Wi-Fi SSID");
                return SIGNET_CFG_ERR_INVALID;
            }
        }
    }

    if (!hostname_ok(cfg->hostname, SIGNET_HOSTNAME_MAX)) {
        if (!bounded_len(cfg->hostname, sizeof cfg->hostname, &n) || n > SIGNET_HOSTNAME_MAX) {
            set_err(err, err_cap, "hostname is too long");
            return SIGNET_CFG_ERR_RANGE;
        }
        set_err(err, err_cap, "hostname must use letters, digits and inner hyphens");
        return SIGNET_CFG_ERR_INVALID;
    }

    size_t url_len;
    if (!bounded_len(cfg->vpn_control_url, sizeof cfg->vpn_control_url, &url_len)) {
        set_err(err, err_cap, "control URL is not terminated");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (url_len > SIGNET_VPN_URL_MAX) {
        set_err(err, err_cap, "control URL is too long");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (!url_ok(cfg->vpn_control_url, &url_len)) {
        set_err(err, err_cap, "control URL must be empty or start with http:// or https://");
        return SIGNET_CFG_ERR_INVALID;
    }

    size_t pub_len;
    if (!bounded_len(cfg->vpn_control_public_key, sizeof cfg->vpn_control_public_key, &pub_len)) {
        set_err(err, err_cap, "control public key is not terminated");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (pub_len > SIGNET_VPN_PUBKEY_MAX) {
        set_err(err, err_cap, "control public key is too long");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (pub_len > 0 && !printable_nonempty(cfg->vpn_control_public_key, SIGNET_VPN_PUBKEY_MAX, &n)) {
        set_err(err, err_cap, "control public key contains invalid characters");
        return SIGNET_CFG_ERR_INVALID;
    }

    size_t vh_len;
    if (!bounded_len(cfg->vpn_hostname, sizeof cfg->vpn_hostname, &vh_len)) {
        set_err(err, err_cap, "VPN hostname is not terminated");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (vh_len > SIGNET_VPN_HOSTNAME_MAX) {
        set_err(err, err_cap, "VPN hostname is too long");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (vh_len > 0 && !hostname_ok(cfg->vpn_hostname, SIGNET_VPN_HOSTNAME_MAX)) {
        set_err(err, err_cap, "VPN hostname is invalid");
        return SIGNET_CFG_ERR_INVALID;
    }

    size_t key_len;
    if (!bounded_len(cfg->vpn_auth_key, sizeof cfg->vpn_auth_key, &key_len)) {
        set_err(err, err_cap, "VPN auth key is not terminated");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (key_len > SIGNET_VPN_KEY_MAX) {
        set_err(err, err_cap, "VPN auth key is too long");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (key_len > 0 && !printable_nonempty(cfg->vpn_auth_key, SIGNET_VPN_KEY_MAX, &n)) {
        set_err(err, err_cap, "VPN auth key contains invalid characters");
        return SIGNET_CFG_ERR_INVALID;
    }
    /* An empty key is valid: MicroLink then requests an interactive
     * login URL from the control plane (Headscale/Tailscale web auth). */

    if (cfg->led_brightness > 100) {
        set_err(err, err_cap, "LED brightness must be 0-100");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (cfg->quiet_grace_seconds < 5 || cfg->quiet_grace_seconds > 86400) {
        set_err(err, err_cap, "quiet grace must be 5-86400 seconds");
        return SIGNET_CFG_ERR_RANGE;
    }

    size_t ap_ssid_len;
    if (!bounded_len(cfg->setup_ap_ssid, sizeof cfg->setup_ap_ssid, &ap_ssid_len)) {
        set_err(err, err_cap, "setup AP SSID is not terminated");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (ap_ssid_len > SIGNET_WIFI_SSID_MAX) {
        set_err(err, err_cap, "setup AP SSID is too long");
        return SIGNET_CFG_ERR_RANGE;
    }
    for (size_t i = 0; i < ap_ssid_len; i++) {
        unsigned char c = (unsigned char)cfg->setup_ap_ssid[i];
        if (c < 0x20 || c > 0x7e) {
            set_err(err, err_cap, "setup AP SSID must be printable");
            return SIGNET_CFG_ERR_INVALID;
        }
    }

    size_t ap_pass_len;
    if (!bounded_len(cfg->setup_ap_password, sizeof cfg->setup_ap_password, &ap_pass_len)) {
        set_err(err, err_cap, "setup AP password is not terminated");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (ap_pass_len < 8 || ap_pass_len > 63) {
        set_err(err, err_cap, "setup AP password must be 8-63 characters");
        return SIGNET_CFG_ERR_INVALID;
    }
    for (size_t i = 0; i < ap_pass_len; i++) {
        unsigned char c = (unsigned char)cfg->setup_ap_password[i];
        if (c < 0x20 || c > 0x7e) {
            set_err(err, err_cap, "setup AP password must be printable");
            return SIGNET_CFG_ERR_INVALID;
        }
    }

    if (cfg->setup_ap_security > SIGNET_AP_SECURITY_WPA3_PSK) {
        set_err(err, err_cap, "unsupported setup AP security mode");
        return SIGNET_CFG_ERR_INVALID;
    }

    if (err && err_cap) {
        err[0] = '\0';
    }
    return SIGNET_CFG_OK;
}
