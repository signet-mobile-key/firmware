#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SIGNET_CBOR_MAX_DEPTH 16u

typedef enum {
    SIGNET_CBOR_UINT,
    SIGNET_CBOR_NEGINT,
    SIGNET_CBOR_BYTES,
    SIGNET_CBOR_TEXT,
    SIGNET_CBOR_ARRAY,
    SIGNET_CBOR_MAP,
    SIGNET_CBOR_BOOL,
    SIGNET_CBOR_NULL,
    SIGNET_CBOR_OTHER
} signet_cbor_type_t;

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool err;
} signet_cbor_writer_t;

typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
} signet_cbor_reader_t;

void signet_cbor_writer_init(signet_cbor_writer_t *w, uint8_t *buf, size_t cap);
bool signet_cbor_put_uint(signet_cbor_writer_t *w, uint64_t value);
bool signet_cbor_put_bytes(signet_cbor_writer_t *w, const void *data, size_t len);
bool signet_cbor_put_text(signet_cbor_writer_t *w, const char *text);
bool signet_cbor_put_bool(signet_cbor_writer_t *w, bool value);
bool signet_cbor_put_null(signet_cbor_writer_t *w);
bool signet_cbor_put_array(signet_cbor_writer_t *w, size_t count);
bool signet_cbor_put_map(signet_cbor_writer_t *w, size_t count);

void signet_cbor_reader_init(signet_cbor_reader_t *r, const uint8_t *buf, size_t len);
bool signet_cbor_peek_type(signet_cbor_reader_t *r, signet_cbor_type_t *type);
bool signet_cbor_read_uint(signet_cbor_reader_t *r, uint64_t *value);
bool signet_cbor_read_int(signet_cbor_reader_t *r, int64_t *value);
bool signet_cbor_read_bytes(signet_cbor_reader_t *r, const uint8_t **data, size_t *len);
bool signet_cbor_read_text(signet_cbor_reader_t *r, const char **text, size_t *len);
bool signet_cbor_read_bool(signet_cbor_reader_t *r, bool *value);
bool signet_cbor_read_array_len(signet_cbor_reader_t *r, size_t *count);
bool signet_cbor_read_map_len(signet_cbor_reader_t *r, size_t *count);
bool signet_cbor_skip(signet_cbor_reader_t *r);

#ifdef __cplusplus
}
#endif
