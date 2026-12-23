#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MIRA_PORTAL_OP_NONE = 0,
    MIRA_PORTAL_OP_OTA,
    MIRA_PORTAL_OP_AGENT,
} mira_portal_op_t;

/* Single-threaded portal busy state (HTTPD serializes handler execution).
 * begin succeeds only when no operation is active and op != NONE; end clears
 * the state only when it matches the active operation. */
bool mira_portal_busy_begin(mira_portal_op_t op);
void mira_portal_busy_end(mira_portal_op_t op);
mira_portal_op_t mira_portal_busy_active(void);

#ifdef __cplusplus
}
#endif
