#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Fixed in-RAM mirror of the ESP_LOG stream. The device keeps the most recent
 * SIGNET_CONSOLE_RING_SIZE bytes; older output is overwritten. The mirror is
 * output-only and resets on every boot. */
#define SIGNET_CONSOLE_RING_SIZE 8192u

typedef struct {
    size_t len;           /* bytes copied to the caller's buffer */
    uint32_t next_cursor; /* cursor to request next */
    uint32_t dropped;     /* bytes overwritten before this data */
    bool resynced;        /* requested cursor was ahead of the device cursor */
} signet_console_read_t;

/* Installs the ESP_LOG vprintf tee into the ring while preserving the original
 * UART console output. Call once as early as possible in app_main(). */
void signet_console_init(void);

/* Reads bytes newer than `after` (or the full retained snapshot when
 * has_after is false) into out. `out` is not NUL-terminated. */
void signet_console_read(bool has_after, uint32_t after, char *out, size_t out_cap,
                         signet_console_read_t *result);
