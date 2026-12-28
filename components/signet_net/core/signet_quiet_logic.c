#include "signet_quiet_logic.h"

#include <stddef.h>

void signet_quiet_init(signet_quiet_state_t *st, uint32_t now_ms)
{
    if (st == NULL)
        return;
    st->quiet = false;
    st->last_active_ms = now_ms;
}

void signet_quiet_touch(signet_quiet_state_t *st, uint32_t now_ms)
{
    if (st == NULL)
        return;
    st->quiet = false;
    st->last_active_ms = now_ms;
}

signet_quiet_action_t signet_quiet_step(signet_quiet_state_t *st, uint32_t now_ms,
                                    uint32_t grace_ms, bool usb_present,
                                    bool portal_busy, bool setup_active)
{
    if (st == NULL || grace_ms == 0)
        return SIGNET_QUIET_ACTION_NONE;

    if (st->quiet) {
        if (!usb_present && !portal_busy && !setup_active)
            return SIGNET_QUIET_ACTION_NONE;
        st->quiet = false;
        st->last_active_ms = now_ms;
        return SIGNET_QUIET_ACTION_WAKE;
    }

    if (usb_present || portal_busy || setup_active) {
        st->last_active_ms = now_ms;
        return SIGNET_QUIET_ACTION_NONE;
    }

    if ((uint32_t)(now_ms - st->last_active_ms) >= grace_ms) {
        st->quiet = true;
        return SIGNET_QUIET_ACTION_SLEEP;
    }

    return SIGNET_QUIET_ACTION_NONE;
}

bool signet_quiet_is_quiet(const signet_quiet_state_t *st)
{
    return st != NULL && st->quiet;
}

uint32_t signet_quiet_grace_ms(bool quiet_enabled, uint32_t quiet_grace_seconds)
{
    if (!quiet_enabled)
        return 0u;
    if (quiet_grace_seconds > UINT32_MAX / 1000u)
        return UINT32_MAX;
    return quiet_grace_seconds * 1000u;
}
