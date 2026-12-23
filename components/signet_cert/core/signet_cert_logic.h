#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Strict HTTPS ACME endpoint URL validation. max_len excludes the NUL. */
bool signet_cert_url_https_ok(const char *url, size_t max_len);

/* DNS name validation for a certificate/ACME identifier. */
bool signet_cert_domain_ok(const char *domain);

/* Copy src to dst replacing control bytes, quotes and backslashes with
 * spaces so server-provided text cannot corrupt logs or JSON. */
void signet_cert_sanitize_text(char *dst, size_t cap, const char *src);

static inline void signet_cert_secure_zero(void *p, size_t n)
{
    if (!p) return;
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

#ifdef __cplusplus
}
#endif
