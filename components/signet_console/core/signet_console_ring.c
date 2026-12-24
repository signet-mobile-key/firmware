#include "signet_console_ring.h"

#include <string.h>

void signet_console_ring_init(signet_console_ring_t *rb, uint8_t *buf, size_t cap)
{
    if (!rb) return;
    rb->buf = buf;
    rb->cap = buf ? cap : 0;
    rb->len = 0;
    rb->head = 0;
    rb->cursor = 0;
}

void signet_console_ring_append(signet_console_ring_t *rb, const uint8_t *data, size_t len)
{
    if (!rb || !rb->buf || rb->cap == 0 || !data || len == 0) return;

    rb->cursor = (uint32_t)(rb->cursor + (uint32_t)len);

    if (len >= rb->cap) {
        /* Keep only the newest cap bytes; overwrite-oldest semantics. */
        memcpy(rb->buf, data + (len - rb->cap), rb->cap);
        rb->head = 0;
        rb->len = rb->cap;
        return;
    }

    size_t first = rb->cap - rb->head;
    if (first > len) first = len;
    memcpy(rb->buf + rb->head, data, first);
    if (len > first) memcpy(rb->buf, data + first, len - first);
    rb->head = (rb->head + len) % rb->cap;
    rb->len += len;
    if (rb->len > rb->cap) rb->len = rb->cap;
}

uint32_t signet_console_ring_cursor(const signet_console_ring_t *rb)
{
    return rb ? rb->cursor : 0;
}

void signet_console_ring_read(const signet_console_ring_t *rb, bool has_after,
                              uint32_t after, uint8_t *out, size_t out_cap,
                              signet_console_ring_read_t *result)
{
    signet_console_ring_read_t local;
    if (!result) result = &local;
    memset(result, 0, sizeof *result);
    if (!rb || !rb->buf || rb->cap == 0) {
        result->next_cursor = rb ? rb->cursor : 0;
        return;
    }

    size_t avail = 0;
    uint32_t start = rb->cursor;
    uint32_t dropped = 0;
    bool resynced = false;

    if (!has_after) {
        avail = rb->len;
        start = rb->cursor - (uint32_t)rb->len;
    } else {
        int32_t delta = (int32_t)(rb->cursor - after);
        if (delta < 0) {
            /* Cursor is ahead of the latest byte (for example after a device
             * reboot reset the counter): resynchronise with the full buffer. */
            resynced = true;
            avail = rb->len;
            start = rb->cursor - (uint32_t)rb->len;
        } else if (delta == 0) {
            avail = 0;
            start = rb->cursor;
        } else {
            uint32_t d = (uint32_t)delta;
            if (d > rb->len) {
                dropped = d - (uint32_t)rb->len;
                avail = rb->len;
                start = rb->cursor - (uint32_t)rb->len;
            } else {
                avail = (size_t)d;
                start = after;
            }
        }
    }

    size_t to_copy = avail < out_cap ? avail : out_cap;
    if (out && to_copy > 0) {
        size_t tail_idx = (rb->head + rb->cap - rb->len) % rb->cap;
        size_t skip = rb->len - avail;
        size_t idx = (tail_idx + skip) % rb->cap;
        size_t first = rb->cap - idx;
        if (first > to_copy) first = to_copy;
        memcpy(out, rb->buf + idx, first);
        if (to_copy > first) memcpy(out + first, rb->buf, to_copy - first);
    }

    result->len = to_copy;
    result->next_cursor = start + (uint32_t)to_copy;
    result->dropped = dropped;
    result->resynced = resynced;
}
