#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIRA_CBOR_MAX_DEPTH 16u

typedef enum {
    MIRA_CBOR_UINT,
    MIRA_CBOR_NEGINT,
    MIRA_CBOR_BYTES,
    MIRA_CBOR_TEXT,
    MIRA_CBOR_ARRAY,
    MIRA_CBOR_MAP,
    MIRA_CBOR_BOOL,
    MIRA_CBOR_NULL,
    MIRA_CBOR_OTHER
} mira_cbor_type_t;

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool err;
} mira_cbor_writer_t;

typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
} mira_cbor_reader_t;

void mira_cbor_writer_init(mira_cbor_writer_t *w, uint8_t *buf, size_t cap);
bool mira_cbor_put_uint(mira_cbor_writer_t *w, uint64_t value);
bool mira_cbor_put_bytes(mira_cbor_writer_t *w, const void *data, size_t len);
bool mira_cbor_put_text(mira_cbor_writer_t *w, const char *text);
bool mira_cbor_put_bool(mira_cbor_writer_t *w, bool value);
bool mira_cbor_put_null(mira_cbor_writer_t *w);
bool mira_cbor_put_array(mira_cbor_writer_t *w, size_t count);
bool mira_cbor_put_map(mira_cbor_writer_t *w, size_t count);

void mira_cbor_reader_init(mira_cbor_reader_t *r, const uint8_t *buf, size_t len);
bool mira_cbor_peek_type(mira_cbor_reader_t *r, mira_cbor_type_t *type);
bool mira_cbor_read_uint(mira_cbor_reader_t *r, uint64_t *value);
bool mira_cbor_read_int(mira_cbor_reader_t *r, int64_t *value);
bool mira_cbor_read_bytes(mira_cbor_reader_t *r, const uint8_t **data, size_t *len);
bool mira_cbor_read_text(mira_cbor_reader_t *r, const char **text, size_t *len);
bool mira_cbor_read_bool(mira_cbor_reader_t *r, bool *value);
bool mira_cbor_read_array_len(mira_cbor_reader_t *r, size_t *count);
bool mira_cbor_read_map_len(mira_cbor_reader_t *r, size_t *count);
bool mira_cbor_skip(mira_cbor_reader_t *r);

#ifdef __cplusplus
}
#endif
