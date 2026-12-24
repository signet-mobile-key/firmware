#include "signet_portal_logic.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void signet_jbuf_init(signet_jbuf_t *jb, char *buf, size_t cap)
{
    if (!jb) return;
    jb->buf = buf;
    jb->cap = cap;
    jb->len = 0;
    jb->failed = !buf || cap == 0;
    if (!jb->failed) jb->buf[0] = '\0';
}

bool signet_jbuf_ok(const signet_jbuf_t *jb)
{
    return jb && !jb->failed;
}

bool signet_jbuf_append(signet_jbuf_t *jb, const char *s)
{
    if (!jb || jb->failed || !s) {
        if (jb) jb->failed = true;
        return false;
    }
    size_t n = strlen(s);
    if (jb->len >= jb->cap || n >= jb->cap - jb->len) {
        jb->failed = true;
        return false;
    }
    memcpy(jb->buf + jb->len, s, n + 1);
    jb->len += n;
    return true;
}

bool signet_jbuf_append_char(signet_jbuf_t *jb, char c)
{
    if (!jb || jb->failed) {
        if (jb) jb->failed = true;
        return false;
    }
    if (jb->len + 1 >= jb->cap) {
        jb->failed = true;
        return false;
    }
    jb->buf[jb->len++] = c;
    jb->buf[jb->len] = '\0';
    return true;
}

/* Length of a valid UTF-8 sequence at p (1..4), or 0 when invalid. */
static size_t utf8_seq_len(const unsigned char *p)
{
    unsigned char c = p[0];
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) {
        return (p[1] && (p[1] & 0xC0) == 0x80) ? 2 : 0;
    }
    if (c == 0xE0) {
        return (p[1] >= 0xA0 && p[1] <= 0xBF && p[2] && (p[2] & 0xC0) == 0x80) ? 3 : 0;
    }
    if ((c >= 0xE1 && c <= 0xEC) || (c >= 0xEE && c <= 0xEF)) {
        return (p[1] && (p[1] & 0xC0) == 0x80 && p[2] && (p[2] & 0xC0) == 0x80) ? 3 : 0;
    }
    if (c == 0xED) {
        return (p[1] >= 0x80 && p[1] <= 0x9F && p[2] && (p[2] & 0xC0) == 0x80) ? 3 : 0;
    }
    if (c == 0xF0) {
        return (p[1] >= 0x90 && p[1] <= 0xBF && p[2] && (p[2] & 0xC0) == 0x80 &&
                p[3] && (p[3] & 0xC0) == 0x80) ? 4 : 0;
    }
    if (c >= 0xF1 && c <= 0xF3) {
        return (p[1] && (p[1] & 0xC0) == 0x80 && p[2] && (p[2] & 0xC0) == 0x80 &&
                p[3] && (p[3] & 0xC0) == 0x80) ? 4 : 0;
    }
    if (c == 0xF4) {
        return (p[1] >= 0x80 && p[1] <= 0x8F && p[2] && (p[2] & 0xC0) == 0x80 &&
                p[3] && (p[3] & 0xC0) == 0x80) ? 4 : 0;
    }
    return 0;
}

bool signet_jbuf_append_escaped(signet_jbuf_t *jb, const char *s)
{
    if (!jb || jb->failed) {
        if (jb) jb->failed = true;
        return false;
    }
    static const char hex[] = "0123456789abcdef";
    if (!s) return true;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            if (!signet_jbuf_append_char(jb, '\\') || !signet_jbuf_append_char(jb, (char)c))
                return false;
            p++;
        } else if (c < 0x20 || c == 0x7f) {
            char esc[7] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 0x0f], '\0' };
            if (!signet_jbuf_append(jb, esc)) return false;
            p++;
        } else if (c >= 0x80) {
            size_t n = utf8_seq_len(p);
            if (n == 0) {
                /* Replace malformed bytes so the response is always valid UTF-8 JSON. */
                if (!signet_jbuf_append(jb, "\\ufffd")) return false;
                p++;
            } else {
                for (size_t i = 0; i < n; i++) {
                    if (!signet_jbuf_append_char(jb, (char)p[i])) return false;
                }
                p += n;
            }
        } else {
            if (!signet_jbuf_append_char(jb, (char)c)) return false;
            p++;
        }
    }
    return true;
}

bool signet_jbuf_append_json_string(signet_jbuf_t *jb, const char *s)
{
    if (!signet_jbuf_append_char(jb, '"')) return false;
    if (!signet_jbuf_append_escaped(jb, s)) return false;
    return signet_jbuf_append_char(jb, '"');
}

bool signet_jbuf_append_fmt(signet_jbuf_t *jb, const char *fmt, ...)
{
    if (!jb || jb->failed || !fmt) {
        if (jb) jb->failed = true;
        return false;
    }
    if (jb->len >= jb->cap) {
        jb->failed = true;
        return false;
    }
    size_t rem = jb->cap - jb->len;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(jb->buf + jb->len, rem, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= rem) {
        jb->failed = true;
        return false;
    }
    jb->len += (size_t)n;
    return true;
}

bool signet_portal_content_type_json(const char *ct)
{
    static const char json[] = "application/json";
    if (!ct) return false;
    size_t i = 0;
    while (ct[i] && ct[i] != ';' && ct[i] != ' ' && ct[i] != '\t') i++;
    if (i != sizeof json - 1) return false;
    for (size_t j = 0; j < i; j++) {
        if (tolower((unsigned char)ct[j]) != json[j]) return false;
    }
    while (ct[i] == ' ' || ct[i] == '\t') i++;
    return ct[i] == '\0' || ct[i] == ';';
}

static bool ascii_ieq_n(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

static void trim_bounds(const char *s, size_t *start, size_t *end)
{
    size_t b = 0, e = strlen(s);
    while (b < e && (s[b] == ' ' || s[b] == '\t')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) e--;
    *start = b;
    *end = e;
}

bool signet_portal_request_headers_ok(bool has_signet, const char *signet_value,
                                      bool has_legacy, const char *legacy_value)
{
    if (!has_signet && !has_legacy) return false;
    if (has_signet && (!signet_value || strcmp(signet_value, "1") != 0)) return false;
    if (has_legacy && (!legacy_value || strcmp(legacy_value, "1") != 0)) return false;
    return true;
}

bool signet_portal_console_query(const char *query, bool *has_after, uint32_t *after)
{
    if (!has_after || !after) return false;
    *has_after = false;
    *after = 0;
    if (!query || query[0] == '\0') return true;
    if (strncmp(query, "after=", 6) != 0) return false;
    const char *p = query + 6;
    if (*p == '\0') return false;
    uint32_t v = 0;
    for (; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        uint32_t d = (uint32_t)(*p - '0');
        if (v > (UINT32_MAX - d) / 10u) return false;
        v = v * 10u + d;
    }
    *has_after = true;
    *after = v;
    return true;
}

bool signet_portal_format_u32(uint32_t value, char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    int n = snprintf(out, cap, "%u", (unsigned)value);
    return n >= 0 && (size_t)n < cap;
}

bool signet_portal_origin_matches(const char *origin, const char *host, bool https)
{
    if (!origin || !host) return false;
    const char *scheme = https ? "https://" : "http://";
    size_t slen = https ? 8 : 7;
    if (strlen(origin) < slen || !ascii_ieq_n(origin, scheme, slen)) return false;

    const char *oh = origin + slen;
    size_t olen = strlen(oh);
    if (olen == 0) return false;
    for (size_t i = 0; i < olen; i++) {
        unsigned char c = (unsigned char)oh[i];
        if (c <= 0x20 || c >= 0x7f || c == '/' || c == '?' || c == '#' || c == '@')
            return false;
    }

    size_t hb = 0, he = 0;
    trim_bounds(host, &hb, &he);
    size_t hlen = he - hb;
    if (hlen == 0 || hlen != olen) return false;
    /* Host and Origin are compared case-insensitively for host names. */
    return ascii_ieq_n(host + hb, oh, hlen);
}
