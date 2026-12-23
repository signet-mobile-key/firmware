#ifndef MIRA_QUIET_LOGIC_H
#define MIRA_QUIET_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MIRA_QUIET_ACTION_NONE = 0,
    MIRA_QUIET_ACTION_SLEEP,
    MIRA_QUIET_ACTION_WAKE,
} mira_quiet_action_t;

typedef struct {
    bool quiet;
    uint32_t last_active_ms;
} mira_quiet_state_t;

void mira_quiet_init(mira_quiet_state_t *st, uint32_t now_ms);
void mira_quiet_touch(mira_quiet_state_t *st, uint32_t now_ms);
mira_quiet_action_t mira_quiet_step(mira_quiet_state_t *st, uint32_t now_ms,
                                    uint32_t grace_ms, bool usb_present,
                                    bool portal_busy, bool setup_active);
bool mira_quiet_is_quiet(const mira_quiet_state_t *st);

#ifdef __cplusplus
}
#endif

#endif /* MIRA_QUIET_LOGIC_H */
