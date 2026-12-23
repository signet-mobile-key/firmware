#include "signet_config.h"

#define JSMN_STATIC
#define JSMN_STRICT
#include "jsmn.h"

#include <stdio.h>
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

signet_cfg_err_t signet_config_apply_json(signet_config_t *cfg, const char *json, size_t len,
                                      char *err, size_t err_cap)
{
    if (!cfg || !json) {
        set_err(err, err_cap, "missing input");
        return SIGNET_CFG_ERR_JSON;
    }
    jsmntok_t tokens[128];
    jsmn_parser parser;
    jsmn_init(&parser);
    int count = jsmn_parse(&parser, json, len, tokens,
                           (unsigned)(sizeof tokens / sizeof tokens[0]));
    if (count <= 0) {
        set_err(err, err_cap, "malformed JSON");
        return SIGNET_CFG_ERR_JSON;
    }
    if (tokens[0].type != JSMN_OBJECT || (size_t)tokens[0].end != len) {
        set_err(err, err_cap, "JSON must be a single object");
        return SIGNET_CFG_ERR_JSON;
    }

    signet_config_t tmp = *cfg;
    int idx = 1;
    while (idx < count) {
        const jsmntok_t *key = &tokens[idx++];
        if (key->type != JSMN_STRING || idx >= count) {
            set_err(err, err_cap, "malformed JSON object");
            return SIGNET_CFG_ERR_JSON;
        }
        const jsmntok_t *val = &tokens[idx++];
        signet_cfg_err_t rc = SIGNET_CFG_OK;
        if (token_equals(json, key, "wifi_ssid")) {
            rc = apply_string_field(json, val, tmp.wifi_ssid, sizeof tmp.wifi_ssid,
                                    false, err, err_cap, "wifi_ssid");
        } else if (token_equals(json, key, "wifi_password")) {
            rc = apply_string_field(json, val, tmp.wifi_password, sizeof tmp.wifi_password,
                                    true, err, err_cap, "wifi_password");
        } else if (token_equals(json, key, "hostname")) {
            rc = apply_string_field(json, val, tmp.hostname, sizeof tmp.hostname,
                                    false, err, err_cap, "hostname");
        } else if (token_equals(json, key, "vpn_auth_key")) {
            bool is_null = val->type == JSMN_PRIMITIVE &&
                           (val->end - val->start) == 4 &&
                           memcmp(json + val->start, "null", 4) == 0;
            if (is_null) {
                tmp.vpn_auth_key[0] = '\0';
            } else {
                rc = apply_string_field(json, val, tmp.vpn_auth_key,
                                        sizeof tmp.vpn_auth_key, true,
                                        err, err_cap, "vpn_auth_key");
            }
        } else if (token_equals(json, key, "vpn_control_url")) {
            rc = apply_string_field(json, val, tmp.vpn_control_url, sizeof tmp.vpn_control_url,
                                    false, err, err_cap, "vpn_control_url");
        } else if (token_equals(json, key, "vpn_control_public_key")) {
            rc = apply_string_field(json, val, tmp.vpn_control_public_key,
                                    sizeof tmp.vpn_control_public_key, false,
                                    err, err_cap, "vpn_control_public_key");
        } else if (token_equals(json, key, "vpn_hostname")) {
            rc = apply_string_field(json, val, tmp.vpn_hostname, sizeof tmp.vpn_hostname,
                                    false, err, err_cap, "vpn_hostname");
        } else if (token_equals(json, key, "vpn_enabled")) {
            if (!json_bool(json, val, &tmp.vpn_enabled)) {
                set_err(err, err_cap, "vpn_enabled must be a boolean");
                return SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "web_https")) {
            if (!json_bool(json, val, &tmp.web_https)) {
                set_err(err, err_cap, "web_https must be a boolean");
                return SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "web_tailnet_only")) {
            if (!json_bool(json, val, &tmp.web_tailnet_only)) {
                set_err(err, err_cap, "web_tailnet_only must be a boolean");
                return SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "same_user_only")) {
            if (!json_bool(json, val, &tmp.same_user_only)) {
                set_err(err, err_cap, "same_user_only must be a boolean");
                return SIGNET_CFG_ERR_JSON;
            }
        } else if (token_equals(json, key, "schema_version")) {
            if (val->type != JSMN_PRIMITIVE) {
                set_err(err, err_cap, "schema_version must be a number");
                return SIGNET_CFG_ERR_JSON;
            }
            /* Schema is fixed for this firmware; non-1 values are unsupported. */
            size_t n = (size_t)(val->end - val->start);
            bool ok_schema = (n == 1 && json[val->start] == '2');
            if (!ok_schema) {
                set_err(err, err_cap, "unsupported config schema");
                return SIGNET_CFG_ERR_UNSUPPORTED;
            }
        } else {
            /* Unknown fields are ignored, including nested containers. */
        }
        if (rc != SIGNET_CFG_OK) {
            return rc;
        }
        /* Containers consume all tokens whose start lies before their end. */
        while (idx < count && tokens[idx].start < val->end) {
            idx++;
        }
    }

    signet_cfg_err_t vrc = signet_config_validate(&tmp, err, err_cap);
    if (vrc != SIGNET_CFG_OK) {
        return vrc;
    }
    *cfg = tmp;
    return SIGNET_CFG_OK;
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
    str_field(&w, "wifi_ssid", cfg->wifi_ssid, true);
    putc_w(&w, '"');
    puts_w(&w, "has_wifi_password\":");
    puts_w(&w, cfg->wifi_password[0] ? "true" : "false");
    putc_w(&w, ',');
    str_field(&w, "hostname", cfg->hostname, true);
    putc_w(&w, '"');
    puts_w(&w, "vpn_enabled\":");
    puts_w(&w, cfg->vpn_enabled ? "true" : "false");
    putc_w(&w, ',');
    str_field(&w, "vpn_control_url", cfg->vpn_control_url, true);
    str_field(&w, "vpn_control_public_key", cfg->vpn_control_public_key, true);
    str_field(&w, "vpn_hostname", cfg->vpn_hostname, true);
    putc_w(&w, '"');
    puts_w(&w, "has_vpn_auth_key\":");
    puts_w(&w, cfg->vpn_auth_key[0] ? "true" : "false");
    putc_w(&w, ',');
    putc_w(&w, '"'); puts_w(&w, "web_https\":"); puts_w(&w, cfg->web_https ? "true" : "false"); putc_w(&w, ',');
    putc_w(&w, '"'); puts_w(&w, "web_tailnet_only\":"); puts_w(&w, cfg->web_tailnet_only ? "true" : "false"); putc_w(&w, ',');
    putc_w(&w, '"'); puts_w(&w, "same_user_only\":"); puts_w(&w, cfg->same_user_only ? "true" : "false");
    putc_w(&w, '}');
    if (out && cap) {
        out[w.pos < cap ? w.pos : cap - 1] = '\0';
    }
    return w.pos;
}
