#include "mira_portal_busy.h"

static mira_portal_op_t s_active = MIRA_PORTAL_OP_NONE;

bool mira_portal_busy_begin(mira_portal_op_t op)
{
    if (op == MIRA_PORTAL_OP_NONE || s_active != MIRA_PORTAL_OP_NONE)
        return false;
    s_active = op;
    return true;
}

void mira_portal_busy_end(mira_portal_op_t op)
{
    if (op == MIRA_PORTAL_OP_NONE || s_active != op)
        return;
    s_active = MIRA_PORTAL_OP_NONE;
}

mira_portal_op_t mira_portal_busy_active(void)
{
    return s_active;
}
