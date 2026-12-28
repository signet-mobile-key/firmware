#include "signet_config.h"

#define JSMN_STATIC
#define JSMN_STRICT
#include "jsmn.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_err(char *err, size_t cap, const char *msg)
{
    if (err && cap) {
        snprintf(err, cap, "%s", msg);
    }
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool decode_string(const char *json, const jsmntok_t *tok, char *out, size_t cap)
{
    size_t o = 0;
    for (int i = tok->start; i < tok->end; i++) {
        unsigned char c = (unsigned char)json[i];
        if (c == '\\') {
            if (++i >= tok->end) {
                return false;
            }
            char e = json[i];
            switch (e) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                if (i + 4 >= tok->end) {
                    return false;
                }
                unsigned cp = 0;
                for (int k = 1; k <= 4; k++) {
                    int h = hexval(json[i + k]);
                    if (h < 0) {
                        return false;
                    }
                    cp = (cp << 4) | (unsigned)h;
                }
                i += 4;
                if (cp == 0) {
                    return false; /* embedded NUL cannot live in config strings */
                }
                char enc[4];
                size_t n;
                if (cp < 0x80) {
                    enc[0] = (char)cp;
                    n = 1;
                } else if (cp < 0x800) {
                    enc[0] = (char)(0xc0 | (cp >> 6));
                    enc[1] = (char)(0x80 | (cp & 0x3f));
                    n = 2;
                } else {
                    enc[0] = (char)(0xe0 | (cp >> 12));
                    enc[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
                    enc[2] = (char)(0x80 | (cp & 0x3f));
                    n = 3;
                }
                for (size_t k = 0; k < n; k++) {
                    if (o + 1 >= cap) {
                        return false;
                    }
                    out[o++] = enc[k];
                }
                continue;
            }
            default:
                return false;
            }
        } else if (c < 0x20) {
            return false;
        }
        if (o + 1 >= cap) {
            return false;
        }
        out[o++] = (char)c;
    }
    out[o] = '\0';
    return true;
}

static bool token_equals(const char *json, const jsmntok_t *tok, const char *s)
{
    size_t n = strlen(s);
    return tok->type == JSMN_STRING && (size_t)(tok->end - tok->start) == n &&
           memcmp(json + tok->start, s, n) == 0;
}

static bool json_bool(const char *json, const jsmntok_t *tok, bool *out)
{
    if (tok->type != JSMN_PRIMITIVE) {
        return false;
    }
    size_t n = (size_t)(tok->end - tok->start);
    if (n == 4 && memcmp(json + tok->start, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (n == 5 && memcmp(json + tok->start, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

static signet_cfg_err_t parse_uint_setting(const char *json, const jsmntok_t *tok,
                                           uint32_t min, uint32_t max, uint32_t *out)
{
    if (tok->type != JSMN_PRIMITIVE || tok->start >= tok->end) {
        return SIGNET_CFG_ERR_JSON;
    }
    if (tok->end - tok->start > 1 && json[tok->start] == '0') {
        /* JSON numbers do not allow leading zeros. */
        return SIGNET_CFG_ERR_JSON;
    }
    uint32_t value = 0;
    for (int i = tok->start; i < tok->end; i++) {
        char c = json[i];
        if (c < '0' || c > '9') {
            return SIGNET_CFG_ERR_JSON;
        }
        uint32_t digit = (uint32_t)(c - '0');
        if (value > (UINT32_MAX - digit) / 10u) {
            return SIGNET_CFG_ERR_RANGE;
        }
        value = value * 10u + digit;
    }
    if (value < min || value > max) {
        return SIGNET_CFG_ERR_RANGE;
    }
    *out = value;
    return SIGNET_CFG_OK;
}

static signet_cfg_err_t apply_string_field(const char *json, const jsmntok_t *tok,
                                         char *dst, size_t cap, bool preserve_blank,
                                         char *err, size_t err_cap, const char *name)
{
    if (tok->type != JSMN_STRING) {
        set_err(err, err_cap, "field has wrong JSON type");
        return SIGNET_CFG_ERR_JSON;
    }
    char tmp[129];
    if (cap > sizeof tmp) {
        set_err(err, err_cap, "internal field capacity error");
        return SIGNET_CFG_ERR_RANGE;
    }
    if (!decode_string(json, tok, tmp, sizeof tmp)) {
        /* Decide between malformed escape and an overlong value. */
        size_t raw = (size_t)(tok->end - tok->start);
        if (raw > cap - 1) {
            char big[160];
            if (raw < sizeof big && decode_string(json, tok, big, sizeof big)) {
                set_err(err, err_cap, "field is too long");
                return SIGNET_CFG_ERR_RANGE;
            }
        }
        set_err(err, err_cap, "invalid string field");
        return SIGNET_CFG_ERR_JSON;
    }
    if (preserve_blank && tmp[0] == '\0') {
        return SIGNET_CFG_OK;
    }
    size_t n = strlen(tmp);
    if (n >= cap) {
        set_err(err, err_cap, "field is too long");
        return SIGNET_CFG_ERR_RANGE;
    }
    memcpy(dst, tmp, n + 1);
    (void)name;
    return SIGNET_CFG_OK;
}

static const signet_wifi_network_t *find_old_network(const signet_config_t *old,
                                                     const char *ssid)
{
    if (!old) {
        return NULL;
    }
    for (uint8_t i = 0; i < old->wifi_count && i < SIGNET_WIFI_MAX_NETWORKS; i++) {
        if (strcmp(old->wifi_networks[i].ssid, ssid) == 0) {
            return &old->wifi_networks[i];
        }
    }
    return NULL;
}

static signet_cfg_err_t apply_wifi_networks(const char *json, const jsmntok_t *tokens,
                                            int count, int *idx_ptr,
                                            const jsmntok_t *val,
                                            signet_config_t *tmp, const signet_config_t *old,
                                            char *err, size_t err_cap)
{
    if (val->type != JSMN_ARRAY) {
        set_err(err, err_cap, "wifi_networks must be an array");
        return SIGNET_CFG_ERR_JSON;
    }
    int idx = *idx_ptr;
    signet_wifi_network_t parsed[SIGNET_WIFI_MAX_NETWORKS];
    uint8_t parsed_count = 0;
    memset(parsed, 0, sizeof parsed);

    while (idx < count && tokens[idx].start < val->end) {
        const jsmntok_t *obj = &tokens[idx];
        if (obj->type != JSMN_OBJECT) {
            set_err(err, err_cap, "Wi-Fi network entry must be an object");
            return SIGNET_CFG_ERR_JSON;
        }
        if (parsed_count >= SIGNET_WIFI_MAX_NETWORKS) {
            set_err(err, err_cap, "too many Wi-Fi networks");
            return SIGNET_CFG_ERR_RANGE;
        }
        signet_wifi_network_t nw;
        memset(&nw, 0, sizeof nw);
        bool has_ssid = false;
        bool has_security = false;
        bool identity_present = false;
        idx++;

        while (idx < count && tokens[idx].start < obj->end) {
            const jsmntok_t *key = &tokens[idx++];
            if (key->type != JSMN_STRING || idx >= count) {
                set_err(err, err_cap, "malformed Wi-Fi network entry");
                return SIGNET_CFG_ERR_JSON;
            }
            const jsmntok_t *field = &tokens[idx++];
            signet_cfg_err_t rc = SIGNET_CFG_OK;
            if (token_equals(json, key, "ssid")) {
                rc = apply_string_field(json, field, nw.ssid, sizeof nw.ssid, false,
                                        err, err_cap, "wifi ssid");
                has_ssid = (rc == SIGNET_CFG_OK);
            } else if (token_equals(json, key, "security")) {
                if (field->type != JSMN_STRING) {
                    set_err(err, err_cap, "Wi-Fi security must be a string");
                    return SIGNET_CFG_ERR_JSON;
                }
                char name[32];
                if (!decode_string(json, field, name, sizeof name) ||
                    !signet_wifi_security_parse(name, &nw.security)) {
                    set_err(err, err_cap, "unsupported Wi-Fi security mode");
                    return SIGNET_CFG_ERR_INVALID;
                }
                has_security = true;
            } else if (token_equals(json, key, "password")) {
                rc = apply_string_field(json, field, nw.password, sizeof nw.password, false,
                                        err, err_cap, "Wi-Fi password");
            } else if (token_equals(json, key, "identity")) {
                rc = apply_string_field(json, field, nw.identity, sizeof nw.identity, false,
                                        err, err_cap, "Wi-Fi identity");
                identity_present = (rc == SIGNET_CFG_OK);
            } else {
                /* Unknown fields are ignored, including nested containers. */
            }
            if (rc != SIGNET_CFG_OK) {
                return rc;
            }
            while (idx < count && tokens[idx].start < field->end) {
                idx++;
            }
        }
        if (!has_ssid) {
            set_err(err, err_cap, "Wi-Fi network is missing ssid");
            return SIGNET_CFG_ERR_INVALID;
        }
        if (!has_security) {
            set_err(err, err_cap, "Wi-Fi network is missing security");
            return SIGNET_CFG_ERR_INVALID;
        }

        const signet_wifi_network_t *prev = find_old_network(old, nw.ssid);
        if (nw.security == SIGNET_WIFI_SECURITY_OPEN ||
            nw.security == SIGNET_WIFI_SECURITY_OWE) {
            memset(nw.password, 0, sizeof nw.password);
            memset(nw.identity, 0, sizeof nw.identity);
        } else {
            if (nw.password[0] == '\0' && prev && prev->password[0] != '\0') {
                memcpy(nw.password, prev->password, sizeof nw.password);
            }
            if (!identity_present && prev) {
                memcpy(nw.identity, prev->identity, sizeof nw.identity);
            }
        }
        parsed[parsed_count++] = nw;
    }
    *idx_ptr = idx;
    memset(tmp->wifi_networks, 0, sizeof tmp->wifi_networks);
    if (parsed_count > 0) {
        memcpy(tmp->wifi_networks, parsed, (size_t)parsed_count * sizeof parsed[0]);
    }
    tmp->wifi_count = parsed_count;
    return SIGNET_CFG_OK;
}

signet_cfg_err_t signet_config_apply_json(signet_config_t *cfg, const char *json, size_t len,
                                      char *err, size_t err_cap)
{
    if (!cfg || !json) {
        set_err(err, err_cap, "missing input");
        return SIGNET_CFG_ERR_JSON;
    }
    enum { JSON_MAX_TOKENS = 256 };
    jsmntok_t *tokens = malloc(JSON_MAX_TOKENS * sizeof *tokens);
    if (!tokens) {
        set_err(err, err_cap, "out of memory");
        return SIGNET_CFG_ERR_INVALID;
    }
    jsmn_parser parser;
    jsmn_init(&parser);
    int count = jsmn_parse(&parser, json, len, tokens, JSON_MAX_TOKENS);
    if (count <= 0) {
        free(tokens);
        set_err(err, err_cap, "malformed JSON");
        return SIGNET_CFG_ERR_JSON;
    }
    if (tokens[0].type != JSMN_OBJECT || (size_t)tokens[0].end != len) {
        free(tokens);
        set_err(err, err_cap, "JSON must be a single object");
        return SIGNET_CFG_ERR_JSON;
    }

    signet_config_t *tmp = malloc(sizeof *tmp);
    signet_config_t *old = malloc(sizeof *old);
    if (!tmp || !old) {
        free(tmp);
        free(old);
        free(tokens);
        set_err(err, err_cap, "out of memory");
        return SIGNET_CFG_ERR_INVALID;
    }
    *tmp = *cfg;
    *old = *cfg;
    signet_cfg_err_t rc = SIGNET_CFG_OK;
    int idx = 1;
    while (idx < count) {
        const jsmntok_t *key = &tokens[idx++];
        if (key->type != JSMN_STRING || idx >= count) {
            set_err(err, err_cap, "malformed JSON object");
            rc = SIGNET_CFG_ERR_JSON;
            goto done;
        }
        const jsmntok_t *val = &tokens[idx++];
        if (token_equals(json, key, "wifi_networks")) {
            rc = apply_wifi_networks(json, tokens, count, &idx, val, tmp, old,
                                     err, err_cap);
        } else if (token_equals(json, key, "wifi_ssid")) {
            if (tmp->wifi_count == 0) {
                memset(&tmp->wifi_networks[0], 0, sizeof tmp->wifi_networks[0]);
                tmp->wifi_count = 1;
            }
            rc = apply_string_field(json, val, tmp->wifi_networks[0].ssid,
                                    sizeof tmp->wifi_networks[0].ssid,
                                    false, err, err_cap, "wifi_ssid");
        } else if (token_equals(json, key, "wifi_password")) {
            if (tmp->wifi_count == 0) {
                memset(&tmp->wifi_networks[0], 0, sizeof tmp->wifi_networks[0]);
                tmp->wifi_count = 1;
            }
            rc = apply_string_field(json, val, tmp->wifi_networks[0].password,
                                    sizeof tmp->wifi_networks[0].password,
                                    true, err, err_cap, "wifi_password");
            if (rc == SIGNET_CFG_OK && tmp->wifi_networks[0].password[0] != '\0' &&
                (tmp->wifi_networks[0].security == SIGNET_WIFI_SECURITY_OPEN ||
                 tmp->wifi_networks[0].security == SIGNET_WIFI_SECURITY_OWE)) {
                tmp->wifi_networks[0].security = SIGNET_WIFI_SECURITY_WPA2_PSK;
            }
        } else if (token_equals(json, key, "setup_ap_ssid")) {
            rc = apply_string_field(json, val, tmp->setup_ap_ssid, sizeof tmp->setup_ap_ssid,
                                    false, err, err_cap, "setup_ap_ssid");
        } else if (token_equals(json, key, "setup_ap_security")) {
            if (val->type != JSMN_STRING) {
                set_err(err, err_cap, "setup AP security must be a string");
                rc = SIGNET_CFG_ERR_JSON;
            } else {
                char name[32];
                if (!decode_string(json, val, name, sizeof name) ||
                    !signet_ap_security_parse(name, &tmp->setup_ap_security)) {
                    set_err(err, err_cap, "unsupported setup AP security mode");
                    rc = SIGNET_CFG_ERR_INVALID;
                }
            }
        } else if (token_equals(json, key, "setup_ap_password")) {
            rc = apply_string_field(json, val, tmp->setup_ap_password,
                                    sizeof tmp->setup_ap_password, true,
                                    err, err_cap, "setup_ap_password");
        } else if (token_equals(json, key, "hostname")) {
            rc = apply_string_field(json, val, tmp->hostname, sizeof tmp->hostname,
                                    false, err, err_cap, "hostname");
        } else if (token_equals(json, key, "vpn_auth_key")) {
            bool is_null = val->type == JSMN_PRIMITIVE &&
                           (val->end - val->start) == 4 &&
                           memcmp(json + val->start, "null", 4) == 0;
            if (is_null) {
                tmp->vpn_auth_key[0] = '\0';
            } else {
                rc = apply_string_field(json, val, tmp->vpn_auth_key,
                                        sizeof tmp->vpn_auth_key, true,
                                        err, err_cap, "vpn_auth_key");
            }
        } else if (token_equals(json, key, "vpn_control_url")) {
            rc = apply_string_field(json, val, tmp->vpn_control_url, sizeof tmp->vpn_control_url,
                                    false, err, err_cap, "vpn_control_url");
        } else if (token_equals(json, key, "vpn_control_public_key")) {
            rc = apply_string_field(json, val, tmp->vpn_control_public_key,
                                    sizeof tmp->vpn_control_public_key, false,
                                    err, err_cap, "vpn_control_public_key");
        } else if (token_equals(json, key, "vpn_hostname")) {
            rc = apply_string_field(json, val, tmp->vpn_hostname, sizeof tmp->vpn_hostname,
                                    false, err, err_cap, "vpn_hostname");
        } else if (token_equals(json, key, "vpn_enabled")) {
            if (!json_bool(json, val, &tmp->vpn_enabled)) {
                set_err(err, err_cap, "vpn_enabled must be a boolean");
                rc = SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "web_https")) {
            if (!json_bool(json, val, &tmp->web_https)) {
                set_err(err, err_cap, "web_https must be a boolean");
                rc = SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "web_tailnet_only")) {
            if (!json_bool(json, val, &tmp->web_tailnet_only)) {
                set_err(err, err_cap, "web_tailnet_only must be a boolean");
                rc = SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "same_user_only")) {
            if (!json_bool(json, val, &tmp->same_user_only)) {
                set_err(err, err_cap, "same_user_only must be a boolean");
                rc = SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "led_brightness")) {
            uint32_t parsed = 0;
            rc = parse_uint_setting(json, val, 0, 100, &parsed);
            if (rc == SIGNET_CFG_OK) {
                tmp->led_brightness = (uint8_t)parsed;
            } else {
                set_err(err, err_cap, "led_brightness must be an integer 0-100");
            }
        } else if (token_equals(json, key, "quiet_enabled")) {
            if (!json_bool(json, val, &tmp->quiet_enabled)) {
                set_err(err, err_cap, "quiet_enabled must be a boolean");
                rc = SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "quiet_grace_seconds")) {
            uint32_t parsed = 0;
            rc = parse_uint_setting(json, val, 5, 86400, &parsed);
            if (rc == SIGNET_CFG_OK) {
                tmp->quiet_grace_seconds = parsed;
            } else {
                set_err(err, err_cap, "quiet_grace_seconds must be an integer 5-86400");
            }
        } else if (token_equals(json, key, "schema_version")) {
            if (val->type != JSMN_PRIMITIVE) {
                set_err(err, err_cap, "schema_version must be a number");
                rc = SIGNET_CFG_ERR_JSON;
            } else {
                size_t n = (size_t)(val->end - val->start);
                bool ok_schema = (n == 1 && json[val->start] == '5');
                if (!ok_schema) {
                    set_err(err, err_cap, "unsupported config schema");
                    rc = SIGNET_CFG_ERR_UNSUPPORTED;
                }
            }
        } else {
            /* Unknown fields are ignored, including nested containers. */
        }
        if (rc != SIGNET_CFG_OK) {
            goto done;
        }
        /* Containers consume all tokens whose start lies before their end. */
        while (idx < count && tokens[idx].start < val->end) {
            idx++;
        }
    }

    rc = signet_config_validate(tmp, err, err_cap);
    if (rc == SIGNET_CFG_OK) {
        *cfg = *tmp;
    }

done:
    free(tokens);
    free(old);
    free(tmp);
    return rc;
}

typedef struct {
    char *out;
    size_t cap;
    size_t pos;
} writer_t;

static void putc_w(writer_t *w, char c)
{
    if (w->out && w->cap && w->pos + 1 < w->cap) {
        w->out[w->pos] = c;
    }
    w->pos++;
}

static void puts_w(writer_t *w, const char *s)
{
    while (*s) {
        putc_w(w, *s++);
    }
}

static void json_escaped(writer_t *w, const char *s)
{
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
        case '"': puts_w(w, "\\\""); break;
        case '\\': puts_w(w, "\\\\"); break;
        case '\b': puts_w(w, "\\b"); break;
        case '\f': puts_w(w, "\\f"); break;
        case '\n': puts_w(w, "\\n"); break;
        case '\r': puts_w(w, "\\r"); break;
        case '\t': puts_w(w, "\\t"); break;
        default:
            if (c < 0x20) {
                static const char hex[] = "0123456789abcdef";
                puts_w(w, "\\u00");
                putc_w(w, hex[c >> 4]);
                putc_w(w, hex[c & 15]);
            } else {
                putc_w(w, (char)c);
            }
        }
    }
}

static void str_field(writer_t *w, const char *name, const char *value, bool comma)
{
    putc_w(w, '"');
    puts_w(w, name);
    puts_w(w, "\":\"");
    json_escaped(w, value ? value : "");
    putc_w(w, '"');
    if (comma) {
        putc_w(w, ',');
    }
}

static void bool_field(writer_t *w, const char *name, bool value, bool comma)
{
    putc_w(w, '"');
    puts_w(w, name);
    puts_w(w, value ? "\":true" : "\":false");
    if (comma) {
        putc_w(w, ',');
    }
}

size_t signet_config_public_json(const signet_config_t *cfg, char *out, size_t cap)
{
    writer_t w = {out, cap, 0};
    if (out && cap) {
        out[0] = '\0';
    }
    if (!cfg) {
        if (out && cap) {
            snprintf(out, cap, "{}");
        }
        return 2;
    }
    putc_w(&w, '{');
    char num[16];
    snprintf(num, sizeof num, "%u", (unsigned)cfg->schema_version);
    puts_w(&w, "\"schema_version\":");
    puts_w(&w, num);
    putc_w(&w, ',');
    puts_w(&w, "\"wifi_networks\":[");
    for (uint8_t i = 0; i < cfg->wifi_count && i < SIGNET_WIFI_MAX_NETWORKS; i++) {
        const signet_wifi_network_t *nw = &cfg->wifi_networks[i];
        if (i > 0) {
            putc_w(&w, ',');
        }
        putc_w(&w, '{');
        str_field(&w, "ssid", nw->ssid, true);
        str_field(&w, "security", signet_wifi_security_name(nw->security), true);
        bool_field(&w, "has_password", nw->password[0] != '\0', true);
        str_field(&w, "identity", nw->identity, false);
        putc_w(&w, '}');
    }
    puts_w(&w, "],");
    const signet_wifi_network_t *first =
        cfg->wifi_count > 0 ? &cfg->wifi_networks[0] : NULL;
    str_field(&w, "wifi_ssid", first ? first->ssid : "", true);
    bool_field(&w, "has_wifi_password", first && first->password[0] != '\0', true);
    str_field(&w, "setup_ap_ssid", cfg->setup_ap_ssid, true);
    str_field(&w, "setup_ap_security", signet_ap_security_name(cfg->setup_ap_security), true);
    bool_field(&w, "has_setup_ap_password", cfg->setup_ap_password[0] != '\0', true);
    str_field(&w, "hostname", cfg->hostname, true);
    bool_field(&w, "vpn_enabled", cfg->vpn_enabled, true);
    str_field(&w, "vpn_control_url", cfg->vpn_control_url, true);
    str_field(&w, "vpn_control_public_key", cfg->vpn_control_public_key, true);
    str_field(&w, "vpn_hostname", cfg->vpn_hostname, true);
    bool_field(&w, "has_vpn_auth_key", cfg->vpn_auth_key[0] != '\0', true);
    bool_field(&w, "web_https", cfg->web_https, true);
    bool_field(&w, "web_tailnet_only", cfg->web_tailnet_only, true);
    bool_field(&w, "same_user_only", cfg->same_user_only, true);
    snprintf(num, sizeof num, "%u", (unsigned)cfg->led_brightness);
    puts_w(&w, "\"led_brightness\":");
    puts_w(&w, num);
    putc_w(&w, ',');
    bool_field(&w, "quiet_enabled", cfg->quiet_enabled, true);
    snprintf(num, sizeof num, "%u", (unsigned)cfg->quiet_grace_seconds);
    puts_w(&w, "\"quiet_grace_seconds\":");
    puts_w(&w, num);
    putc_w(&w, '}');
    if (out && cap) {
        out[w.pos < cap ? w.pos : cap - 1] = '\0';
    }
    return w.pos;
}
