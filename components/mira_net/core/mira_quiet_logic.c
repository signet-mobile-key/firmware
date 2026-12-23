#include "mira_quiet_logic.h"

#include <stddef.h>

void mira_quiet_init(mira_quiet_state_t *st, uint32_t now_ms)
{
    if (st == NULL)
        return;
    st->quiet = false;
    st->last_active_ms = now_ms;
}

void mira_quiet_touch(mira_quiet_state_t *st, uint32_t now_ms)
{
    if (st == NULL)
        return;
    st->last_active_ms = now_ms;
}

mira_quiet_action_t mira_quiet_step(mira_quiet_state_t *st, uint32_t now_ms,
                                    uint32_t grace_ms, bool usb_present,
                                    bool portal_busy, bool setup_active)
{
    if (st == NULL || grace_ms == 0)
        return MIRA_QUIET_ACTION_NONE;

    if (st->quiet) {
        if (!usb_present)
            return MIRA_QUIET_ACTION_NONE;
        st->quiet = false;
        st->last_active_ms = now_ms;
        return MIRA_QUIET_ACTION_WAKE;
    }

    if (usb_present || portal_busy || setup_active) {
        st->last_active_ms = now_ms;
        return MIRA_QUIET_ACTION_NONE;
    }

    if ((uint32_t)(now_ms - st->last_active_ms) >= grace_ms) {
        st->quiet = true;
        return MIRA_QUIET_ACTION_SLEEP;
    }

    return MIRA_QUIET_ACTION_NONE;
}

bool mira_quiet_is_quiet(const mira_quiet_state_t *st)
{
    return st != NULL && st->quiet;
}
