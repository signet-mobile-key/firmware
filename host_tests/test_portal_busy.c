#include "test_util.h"
#include "signet_portal_busy.h"

static void test_busy_guard(void)
{
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_NONE);

    /* NONE is never a valid operation to begin or end. */
    TEST_ASSERT(!signet_portal_busy_begin(SIGNET_PORTAL_OP_NONE));
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_NONE);
    signet_portal_busy_end(SIGNET_PORTAL_OP_NONE);
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_NONE);

    /* OTA acquires the guard and blocks all other operations. */
    TEST_ASSERT(signet_portal_busy_begin(SIGNET_PORTAL_OP_OTA));
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_OTA);
    TEST_ASSERT(!signet_portal_busy_begin(SIGNET_PORTAL_OP_OTA));
    TEST_ASSERT(!signet_portal_busy_begin(SIGNET_PORTAL_OP_AGENT));
    TEST_ASSERT(!signet_portal_busy_begin(SIGNET_PORTAL_OP_NONE));
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_OTA);

    /* Ending with the wrong operation must not clear the guard. */
    signet_portal_busy_end(SIGNET_PORTAL_OP_AGENT);
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_OTA);
    signet_portal_busy_end(SIGNET_PORTAL_OP_NONE);
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_OTA);

    /* Ending with the active operation clears the guard. */
    signet_portal_busy_end(SIGNET_PORTAL_OP_OTA);
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_NONE);

    /* Agent acquires the guard and blocks OTA and duplicate agent requests. */
    TEST_ASSERT(signet_portal_busy_begin(SIGNET_PORTAL_OP_AGENT));
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_AGENT);
    TEST_ASSERT(!signet_portal_busy_begin(SIGNET_PORTAL_OP_OTA));
    TEST_ASSERT(!signet_portal_busy_begin(SIGNET_PORTAL_OP_AGENT));
    TEST_ASSERT(!signet_portal_busy_begin(SIGNET_PORTAL_OP_NONE));
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_AGENT);

    /* Ending the wrong operation must not clear an active agent guard. */
    signet_portal_busy_end(SIGNET_PORTAL_OP_OTA);
    signet_portal_busy_end(SIGNET_PORTAL_OP_NONE);
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_AGENT);

    signet_portal_busy_end(SIGNET_PORTAL_OP_AGENT);
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_NONE);

    /* A stale end after release is a no-op. */
    signet_portal_busy_end(SIGNET_PORTAL_OP_AGENT);
    TEST_ASSERT(signet_portal_busy_active() == SIGNET_PORTAL_OP_NONE);
}

int main(void)
{
    RUN_TEST(test_busy_guard);
    return 0;
}
