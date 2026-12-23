#include "signet_cbor.h"

#include <limits.h>
#include <string.h>

static size_t encode_header(uint8_t major, uint64_t value, uint8_t out[9])
{
    if (value < 24) {
        out[0] = (uint8_t)((major << 5) | value);
        return 1;
    }
    if (value <= 0xffu) {
        out[0] = (uint8_t)((major << 5) | 24u);
        out[1] = (uint8_t)value;
        return 2;
    }
    if (value <= 0xffffu) {
        out[0] = (uint8_t)((major << 5) | 25u);
        out[1] = (uint8_t)(value >> 8);
        out[2] = (uint8_t)value;
        return 3;
    }
    if (value <= 0xffffffffu) {
        out[0] = (uint8_t)((major << 5) | 26u);
        out[1] = (uint8_t)(value >> 24);
        out[2] = (uint8_t)(value >> 16);
        out[3] = (uint8_t)(value >> 8);
        out[4] = (uint8_t)value;
        return 5;
    }
    out[0] = (uint8_t)((major << 5) | 27u);
    for (size_t i = 0; i < 8; ++i) {
        out[1 + i] = (uint8_t)(value >> (56 - 8 * i));
    }
    return 9;
}

static bool writer_append(signet_cbor_writer_t *w, const uint8_t *data, size_t len)
{
    if (w == NULL) {
        return false;
    }
    if (w->err || w->buf == NULL || len > w->cap - w->len) {
        if (w != NULL) {
            w->err = true;
        }
        return false;
    }
    if (len > 0) {
        memcpy(w->buf + w->len, data, len);
        w->len += len;
    }
    return true;
}

static bool writer_put_header(signet_cbor_writer_t *w, uint8_t major, uint64_t value)
{
    uint8_t hdr[9];
    size_t hlen = encode_header(major, value, hdr);
    return writer_append(w, hdr, hlen);
}

void signet_cbor_writer_init(signet_cbor_writer_t *w, uint8_t *buf, size_t cap)
{
    if (w == NULL) {
        return;
    }
    w->buf = buf;
    w->cap = (buf != NULL) ? cap : 0;
    w->len = 0;
    w->err = false;
}

bool signet_cbor_put_uint(signet_cbor_writer_t *w, uint64_t value)
{
    return writer_put_header(w, 0, value);
}

static bool put_string(signet_cbor_writer_t *w, uint8_t major,
                       const void *data, size_t len)
{
    if (w == NULL) {
        return false;
    }
    if (w->err) {
        return false;
    }
    if (data == NULL && len > 0) {
        w->err = true;
        return false;
    }
    if (w->buf == NULL) {
        w->err = true;
        return false;
    }
    uint8_t hdr[9];
    size_t hlen = encode_header(major, (uint64_t)len, hdr);
    if (len > w->cap || hlen > w->cap - len || w->len > w->cap - len - hlen) {
        w->err = true;
        return false;
    }
    memcpy(w->buf + w->len, hdr, hlen);
    w->len += hlen;
    if (len > 0) {
        memcpy(w->buf + w->len, data, len);
        w->len += len;
    }
    return true;
}

bool signet_cbor_put_bytes(signet_cbor_writer_t *w, const void *data, size_t len)
{
    return put_string(w, 2, data, len);
}

bool signet_cbor_put_text(signet_cbor_writer_t *w, const char *text)
{
    if (text == NULL) {
        if (w != NULL) {
            w->err = true;
        }
        return false;
    }
    return put_string(w, 3, text, strlen(text));
}

bool signet_cbor_put_bool(signet_cbor_writer_t *w, bool value)
{
    uint8_t b = value ? 0xf5u : 0xf4u;
    return writer_append(w, &b, 1);
}

bool signet_cbor_put_null(signet_cbor_writer_t *w)
{
    uint8_t b = 0xf6u;
    return writer_append(w, &b, 1);
}

bool signet_cbor_put_array(signet_cbor_writer_t *w, size_t count)
{
    return writer_put_header(w, 4, (uint64_t)count);
}

bool signet_cbor_put_map(signet_cbor_writer_t *w, size_t count)
{
    return writer_put_header(w, 5, (uint64_t)count);
}

void signet_cbor_reader_init(signet_cbor_reader_t *r, const uint8_t *buf, size_t len)
{
    if (r == NULL) {
        return;
    }
    r->buf = buf;
    r->len = (buf != NULL) ? len : 0;
    r->pos = 0;
}

static bool peek_header(const signet_cbor_reader_t *r, uint8_t *major,
                        uint64_t *value, size_t *hlen)
{
    if (r == NULL || r->buf == NULL || r->pos >= r->len) {
        return false;
    }
    uint8_t b = r->buf[r->pos];
    uint8_t maj = (uint8_t)(b >> 5);
    uint8_t ai = (uint8_t)(b & 0x1fu);
    size_t need = 1;
    uint64_t arg = 0;

    if (ai < 24) {
        arg = ai;
    } else if (ai == 24) {
        need = 2;
        if (r->len - r->pos < need) {
            return false;
        }
        arg = r->buf[r->pos + 1];
    } else if (ai == 25) {
        need = 3;
        if (r->len - r->pos < need) {
            return false;
        }
        arg = ((uint64_t)r->buf[r->pos + 1] << 8) |
              (uint64_t)r->buf[r->pos + 2];
    } else if (ai == 26) {
        need = 5;
        if (r->len - r->pos < need) {
            return false;
        }
        arg = ((uint64_t)r->buf[r->pos + 1] << 24) |
              ((uint64_t)r->buf[r->pos + 2] << 16) |
              ((uint64_t)r->buf[r->pos + 3] << 8) |
              (uint64_t)r->buf[r->pos + 4];
    } else if (ai == 27) {
        need = 9;
        if (r->len - r->pos < need) {
            return false;
        }
        for (size_t i = 0; i < 8; ++i) {
            arg = (arg << 8) | (uint64_t)r->buf[r->pos + 1 + i];
        }
    } else {
        /* Reserved additional information 28-30 and indefinite 31. */
        return false;
    }

    if (major != NULL) {
        *major = maj;
    }
    if (value != NULL) {
        *value = arg;
    }
    if (hlen != NULL) {
        *hlen = need;
    }
    return true;
}

static bool read_string(signet_cbor_reader_t *r, uint8_t want_major,
                        const uint8_t **data, size_t *len)
{
    if (data == NULL || len == NULL) {
        return false;
    }
    uint8_t major = 0;
    uint64_t arg = 0;
    size_t hlen = 0;
    if (!peek_header(r, &major, &arg, &hlen) || major != want_major) {
        return false;
    }
    size_t avail = r->len - (r->pos + hlen);
    if (arg > (uint64_t)avail) {
        return false;
    }
    *data = r->buf + r->pos + hlen;
    *len = (size_t)arg;
    r->pos += hlen + (size_t)arg;
    return true;
}

bool signet_cbor_peek_type(signet_cbor_reader_t *r, signet_cbor_type_t *type)
{
    if (type == NULL) {
        return false;
    }
    uint8_t major = 0;
    uint64_t arg = 0;
    if (!peek_header(r, &major, &arg, NULL)) {
        return false;
    }
    switch (major) {
    case 0:
        *type = SIGNET_CBOR_UINT;
        return true;
    case 1:
        *type = SIGNET_CBOR_NEGINT;
        return true;
    case 2:
        *type = SIGNET_CBOR_BYTES;
        return true;
    case 3:
        *type = SIGNET_CBOR_TEXT;
        return true;
    case 4:
        *type = SIGNET_CBOR_ARRAY;
        return true;
    case 5:
        *type = SIGNET_CBOR_MAP;
        return true;
    case 7:
        if (arg == 20 || arg == 21) {
            *type = SIGNET_CBOR_BOOL;
        } else if (arg == 22) {
            *type = SIGNET_CBOR_NULL;
        } else {
            *type = SIGNET_CBOR_OTHER;
        }
        return true;
    default:
        *type = SIGNET_CBOR_OTHER;
        return true;
    }
}

bool signet_cbor_read_uint(signet_cbor_reader_t *r, uint64_t *value)
{
    if (value == NULL) {
        return false;
    }
    uint8_t major = 0;
    uint64_t arg = 0;
    size_t hlen = 0;
    if (!peek_header(r, &major, &arg, &hlen) || major != 0) {
        return false;
    }
    r->pos += hlen;
    *value = arg;
    return true;
}

bool signet_cbor_read_int(signet_cbor_reader_t *r, int64_t *value)
{
    if (value == NULL) {
        return false;
    }
    uint8_t major = 0;
    uint64_t arg = 0;
    size_t hlen = 0;
    if (!peek_header(r, &major, &arg, &hlen) || major > 1) {
        return false;
    }
    if (arg > (uint64_t)INT64_MAX) {
        return false;
    }
    r->pos += hlen;
    if (major == 0) {
        *value = (int64_t)arg;
    } else {
        *value = -1 - (int64_t)arg;
    }
    return true;
}

bool signet_cbor_read_bytes(signet_cbor_reader_t *r, const uint8_t **data, size_t *len)
{
    return read_string(r, 2, data, len);
}

bool signet_cbor_read_text(signet_cbor_reader_t *r, const char **text, size_t *len)
{
    const uint8_t *data = NULL;
    if (text == NULL) {
        return false;
    }
    if (!read_string(r, 3, &data, len)) {
        return false;
    }
    *text = (const char *)data;
    return true;
}

bool signet_cbor_read_bool(signet_cbor_reader_t *r, bool *value)
{
    if (value == NULL) {
        return false;
    }
    uint8_t major = 0;
    uint64_t arg = 0;
    size_t hlen = 0;
    if (!peek_header(r, &major, &arg, &hlen) || major != 7) {
        return false;
    }
    if (arg != 20 && arg != 21) {
        return false;
    }
    r->pos += hlen;
    *value = (arg == 21);
    return true;
}

static bool read_count(signet_cbor_reader_t *r, uint8_t want_major, size_t *count)
{
    if (count == NULL) {
        return false;
    }
    uint8_t major = 0;
    uint64_t arg = 0;
    size_t hlen = 0;
    if (!peek_header(r, &major, &arg, &hlen) || major != want_major) {
        return false;
    }
    if (arg > (uint64_t)SIZE_MAX) {
        return false;
    }
    r->pos += hlen;
    *count = (size_t)arg;
    return true;
}

bool signet_cbor_read_array_len(signet_cbor_reader_t *r, size_t *count)
{
    return read_count(r, 4, count);
}

bool signet_cbor_read_map_len(signet_cbor_reader_t *r, size_t *count)
{
    return read_count(r, 5, count);
}

static bool skip_depth(signet_cbor_reader_t *r, size_t depth)
{
    if (depth > SIGNET_CBOR_MAX_DEPTH) {
        return false;
    }
    uint8_t major = 0;
    uint64_t arg = 0;
    size_t hlen = 0;
    if (!peek_header(r, &major, &arg, &hlen)) {
        return false;
    }
    if (major == 0 || major == 1 || major == 7) {
        r->pos += hlen;
        return true;
    }
    if (major == 2 || major == 3) {
        size_t avail = r->len - (r->pos + hlen);
        if (arg > (uint64_t)avail) {
            return false;
        }
        r->pos += hlen + (size_t)arg;
        return true;
    }
    if (major == 4 || major == 5) {
        if (major == 5 && arg > UINT64_MAX / 2u) {
            return false;
        }
        r->pos += hlen;
        uint64_t items = (major == 5) ? arg * 2u : arg;
        for (uint64_t i = 0; i < items; ++i) {
            if (!skip_depth(r, depth + 1)) {
                return false;
            }
        }
        return true;
    }
    if (major == 6) {
        r->pos += hlen;
        return skip_depth(r, depth + 1);
    }
    return false;
}

bool signet_cbor_skip(signet_cbor_reader_t *r)
{
    return skip_depth(r, 0);
}
