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

void signet_config_defaults(signet_config_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    out->schema_version = SIGNET_CFG_SCHEMA_VERSION;
    /* Legacy/live default hostname, kept unchanged for DNS/ACME/Headscale
     * provisioning compatibility. Existing stored hostnames are never
     * overwritten by this default. */
    strcpy(out->hostname, "mira-one");
    out->vpn_enabled = false;
    out->web_https = true;
    out->web_tailnet_only = true;
    out->same_user_only = false;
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
    size_t ssid_len;
    if (!bounded_len(cfg->wifi_ssid, sizeof cfg->wifi_ssid, &ssid_len)) {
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

    size_t pass_len;
    if (!bounded_len(cfg->wifi_password, sizeof cfg->wifi_password, &pass_len)) {
        set_err(err, err_cap, "Wi-Fi password is not terminated");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (pass_len > SIGNET_WIFI_PASS_MAX - 1) {
        /* 64 usable bytes cannot fit in a 64-byte WPA passphrase. */
        set_err(err, err_cap, "Wi-Fi password is too long");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (pass_len > 0 && (pass_len < 8 || pass_len > 63)) {
        set_err(err, err_cap, "Wi-Fi password must be 8-63 characters or empty");
        return SIGNET_CFG_ERR_INVALID;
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

    if (err && err_cap) {
        err[0] = '\0';
    }
    return SIGNET_CFG_OK;
}
