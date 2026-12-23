#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SIGNET_PORTAL_OP_NONE = 0,
    SIGNET_PORTAL_OP_OTA,
    SIGNET_PORTAL_OP_AGENT,
} signet_portal_op_t;

/* Cross-task-safe portal busy state backed by GCC atomics. begin succeeds only
 * when no operation is active and op != NONE; end clears the state only when it
 * matches the active operation. */
bool signet_portal_busy_begin(signet_portal_op_t op);
void signet_portal_busy_end(signet_portal_op_t op);
signet_portal_op_t signet_portal_busy_active(void);

#ifdef __cplusplus
}
#endif
