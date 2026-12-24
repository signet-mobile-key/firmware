#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Small bounded JSON writer. Every append checks capacity before writing and
 * marks the builder failed instead of truncating or underflowing. */
typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    bool failed;
} signet_jbuf_t;

void signet_jbuf_init(signet_jbuf_t *jb, char *buf, size_t cap);
bool signet_jbuf_ok(const signet_jbuf_t *jb);
bool signet_jbuf_append(signet_jbuf_t *jb, const char *s);
bool signet_jbuf_append_char(signet_jbuf_t *jb, char c);
bool signet_jbuf_append_escaped(signet_jbuf_t *jb, const char *s);
bool signet_jbuf_append_json_string(signet_jbuf_t *jb, const char *s);
bool signet_jbuf_append_fmt(signet_jbuf_t *jb, const char *fmt, ...);

/* Request checks used to reject cross-site form/fetch requests. */
bool signet_portal_content_type_json(const char *ct);
bool signet_portal_origin_matches(const char *origin, const char *host, bool https);

/* Validate the custom request guard headers. Both the canonical
 * X-Signet-Request header and legacy X-MIRA-Request are accepted; any
 * present guard header must have value "1", and at least one must be present. */
bool signet_portal_request_headers_ok(bool has_signet, const char *signet_value,
                                      bool has_legacy, const char *legacy_value);

/* Validate the optional /api/console query string (empty or
 * "after=<decimal uint32>") and format decimal uint32 response headers. */
bool signet_portal_console_query(const char *query, bool *has_after, uint32_t *after);
bool signet_portal_format_u32(uint32_t value, char *out, size_t cap);

static inline void signet_portal_secure_zero(void *p, size_t n)
{
    if (!p) return;
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

#ifdef __cplusplus
}
#endif
