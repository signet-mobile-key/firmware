#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Fixed-capacity byte ring with a monotonic 32-bit byte cursor. The cursor is
 * the total number of bytes ever appended modulo 2^32. Cursors are compared
 * by signed 32-bit difference, which is unambiguous for any window smaller
 * than 2^31 bytes. */
typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;      /* retained bytes, <= cap */
    size_t head;     /* next write offset in buf */
    uint32_t cursor; /* total bytes appended modulo 2^32 */
} signet_console_ring_t;

typedef struct {
    size_t len;           /* bytes copied to the caller's output buffer */
    uint32_t next_cursor; /* cursor to pass to the next read */
    uint32_t dropped;     /* bytes overwritten before this read's data */
    bool resynced;        /* requested cursor was ahead; full snapshot returned */
} signet_console_ring_read_t;

void signet_console_ring_init(signet_console_ring_t *rb, uint8_t *buf, size_t cap);
void signet_console_ring_append(signet_console_ring_t *rb, const uint8_t *data, size_t len);
uint32_t signet_console_ring_cursor(const signet_console_ring_t *rb);

/* Reads retained bytes newer than `after` when has_after is true, or the whole
 * retained snapshot when has_after is false. If `out_cap` is smaller than the
 * available range, the oldest available bytes are copied and next_cursor
 * advances by the copied length so the caller can continue the read. */
void signet_console_ring_read(const signet_console_ring_t *rb, bool has_after,
                              uint32_t after, uint8_t *out, size_t out_cap,
                              signet_console_ring_read_t *result);
