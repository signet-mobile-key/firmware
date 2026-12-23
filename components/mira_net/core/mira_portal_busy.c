#include "mira_portal_busy.h"

static mira_portal_op_t s_active = MIRA_PORTAL_OP_NONE;

bool mira_portal_busy_begin(mira_portal_op_t op)
{
    if (op == MIRA_PORTAL_OP_NONE) return false;
    mira_portal_op_t expected = MIRA_PORTAL_OP_NONE;
    return __atomic_compare_exchange_n(&s_active, &expected, op, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

void mira_portal_busy_end(mira_portal_op_t op)
{
    if (op == MIRA_PORTAL_OP_NONE) return;
    mira_portal_op_t expected = op;
    (void)__atomic_compare_exchange_n(&s_active, &expected, MIRA_PORTAL_OP_NONE,
                                      false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

mira_portal_op_t mira_portal_busy_active(void)
{
    return __atomic_load_n(&s_active, __ATOMIC_ACQUIRE);
}
