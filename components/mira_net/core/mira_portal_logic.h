#pragma once

#include <stdbool.h>
#include <stddef.h>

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
} mira_jbuf_t;

void mira_jbuf_init(mira_jbuf_t *jb, char *buf, size_t cap);
bool mira_jbuf_ok(const mira_jbuf_t *jb);
bool mira_jbuf_append(mira_jbuf_t *jb, const char *s);
bool mira_jbuf_append_char(mira_jbuf_t *jb, char c);
bool mira_jbuf_append_escaped(mira_jbuf_t *jb, const char *s);
bool mira_jbuf_append_json_string(mira_jbuf_t *jb, const char *s);
bool mira_jbuf_append_fmt(mira_jbuf_t *jb, const char *fmt, ...);

/* Request checks used to reject cross-site form/fetch requests. */
bool mira_portal_content_type_json(const char *ct);
bool mira_portal_origin_matches(const char *origin, const char *host, bool https);

static inline void mira_portal_secure_zero(void *p, size_t n)
{
    if (!p) return;
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

#ifdef __cplusplus
}
#endif
