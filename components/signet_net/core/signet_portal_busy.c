#include "signet_portal_busy.h"

static signet_portal_op_t s_active = SIGNET_PORTAL_OP_NONE;

bool signet_portal_busy_begin(signet_portal_op_t op)
{
    if (op == SIGNET_PORTAL_OP_NONE) return false;
    signet_portal_op_t expected = SIGNET_PORTAL_OP_NONE;
    return __atomic_compare_exchange_n(&s_active, &expected, op, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

void signet_portal_busy_end(signet_portal_op_t op)
{
    if (op == SIGNET_PORTAL_OP_NONE) return;
    signet_portal_op_t expected = op;
    (void)__atomic_compare_exchange_n(&s_active, &expected, SIGNET_PORTAL_OP_NONE,
                                      false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

signet_portal_op_t signet_portal_busy_active(void)
{
    return __atomic_load_n(&s_active, __ATOMIC_ACQUIRE);
}
