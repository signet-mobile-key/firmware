#include "signet_cert_logic.h"

#include <ctype.h>
#include <string.h>

static size_t bounded_strlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

bool signet_cert_url_https_ok(const char *url, size_t max_len)
{
    if (!url) return false;
    size_t n = bounded_strlen(url, max_len + 1);
    if (n == 0 || n > max_len) return false;
    if (n < 9 || strncmp(url, "https://", 8) != 0) return false;

    const char *host = url + 8;
    size_t host_len = 0;
    while (host[host_len] && host[host_len] != '/' && host[host_len] != '?' &&
           host[host_len] != '#') {
        host_len++;
    }
    if (host_len == 0) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c >= 0x7f) return false;
        switch (c) {
        case '"': case '<': case '>': case '\\': case '^':
        case '`': case '{': case '|': case '}': case '@':
            return false;
        default:
            break;
        }
    }
    return true;
}

bool signet_cert_domain_ok(const char *domain)
{
    if (!domain) return false;
    size_t n = bounded_strlen(domain, 128);
    if (n == 0 || n > 127) return false;
    bool saw_dot = false;
    size_t label = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)domain[i];
        if (c == '.') {
            if (label == 0 || label > 63 || domain[i - 1] == '-') return false;
            if (i + 1 == n) return false;
            saw_dot = true;
            label = 0;
            continue;
        }
        if (!(isalnum(c) || c == '-')) return false;
        if (c == '-' && label == 0) return false;
        label++;
        if (label > 63) return false;
    }
    if (label == 0 || label > 63) return false;
    if (domain[n - 1] == '-') return false;
    return saw_dot;
}

void signet_cert_sanitize_text(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        for (; *src && i + 1 < cap; src++) {
            unsigned char c = (unsigned char)*src;
            if (c < 0x20 || c >= 0x7f || c == '"' || c == '\\') c = ' ';
            dst[i++] = (char)c;
        }
    }
    dst[i] = '\0';
}
