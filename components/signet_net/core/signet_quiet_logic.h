#ifndef SIGNET_QUIET_LOGIC_H
#define SIGNET_QUIET_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SIGNET_QUIET_ACTION_NONE = 0,
    SIGNET_QUIET_ACTION_SLEEP,
    SIGNET_QUIET_ACTION_WAKE,
} signet_quiet_action_t;

typedef struct {
    bool quiet;
    uint32_t last_active_ms;
} signet_quiet_state_t;

void signet_quiet_init(signet_quiet_state_t *st, uint32_t now_ms);
void signet_quiet_touch(signet_quiet_state_t *st, uint32_t now_ms);
signet_quiet_action_t signet_quiet_step(signet_quiet_state_t *st, uint32_t now_ms,
                                    uint32_t grace_ms, bool usb_present,
                                    bool portal_busy, bool setup_active);
bool signet_quiet_is_quiet(const signet_quiet_state_t *st);

/* Convert persisted quiet settings to the millisecond grace period used by
 * signet_quiet_step(). Disabled quiet mode (or a zero grace) yields 0, which
 * disables quiet transitions. */
uint32_t signet_quiet_grace_ms(bool quiet_enabled, uint32_t quiet_grace_seconds);

#ifdef __cplusplus
}
#endif

#endif /* SIGNET_QUIET_LOGIC_H */
