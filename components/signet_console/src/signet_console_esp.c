#include "signet_console.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "signet_console_ring.h"

#define SIGNET_CONSOLE_LINE_MAX 256u

static uint8_t s_ring_buf[SIGNET_CONSOLE_RING_SIZE];
static signet_console_ring_t s_ring;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_original_vprintf;
static bool s_initialized;

static int console_log_vprintf(const char *fmt, va_list args)
{
    if (fmt) {
        char line[SIGNET_CONSOLE_LINE_MAX];
        va_list copy;
        va_copy(copy, args);
        int n = vsnprintf(line, sizeof line, fmt, copy);
        va_end(copy);
        if (n > 0) {
            size_t len = (size_t)n;
            if (len >= sizeof line) len = sizeof line - 1;
            portENTER_CRITICAL(&s_lock);
            signet_console_ring_append(&s_ring, (const uint8_t *)line, len);
            portEXIT_CRITICAL(&s_lock);
        }
    }
    return s_original_vprintf ? s_original_vprintf(fmt, args) : 0;
}

void signet_console_init(void)
{
    if (s_initialized) return;
    signet_console_ring_init(&s_ring, s_ring_buf, sizeof s_ring_buf);
    s_initialized = true;
    s_original_vprintf = vprintf;
    vprintf_like_t previous = esp_log_set_vprintf(console_log_vprintf);
    if (previous) s_original_vprintf = previous;
}

void signet_console_read(bool has_after, uint32_t after, char *out, size_t out_cap,
                         signet_console_read_t *result)
{
    signet_console_read_t local;
    if (!result) result = &local;
    memset(result, 0, sizeof *result);

    signet_console_ring_read_t rr;
    portENTER_CRITICAL(&s_lock);
    signet_console_ring_read(&s_ring, has_after, after, (uint8_t *)out, out_cap, &rr);
    portEXIT_CRITICAL(&s_lock);

    result->len = rr.len;
    result->next_cursor = rr.next_cursor;
    result->dropped = rr.dropped;
    result->resynced = rr.resynced;
}
