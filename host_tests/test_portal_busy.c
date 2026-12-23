#include "test_util.h"
#include "mira_portal_busy.h"

static void test_busy_guard(void)
{
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_NONE);

    /* NONE is never a valid operation to begin or end. */
    TEST_ASSERT(!mira_portal_busy_begin(MIRA_PORTAL_OP_NONE));
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_NONE);
    mira_portal_busy_end(MIRA_PORTAL_OP_NONE);
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_NONE);

    /* OTA acquires the guard and blocks all other operations. */
    TEST_ASSERT(mira_portal_busy_begin(MIRA_PORTAL_OP_OTA));
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_OTA);
    TEST_ASSERT(!mira_portal_busy_begin(MIRA_PORTAL_OP_OTA));
    TEST_ASSERT(!mira_portal_busy_begin(MIRA_PORTAL_OP_AGENT));
    TEST_ASSERT(!mira_portal_busy_begin(MIRA_PORTAL_OP_NONE));
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_OTA);

    /* Ending with the wrong operation must not clear the guard. */
    mira_portal_busy_end(MIRA_PORTAL_OP_AGENT);
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_OTA);
    mira_portal_busy_end(MIRA_PORTAL_OP_NONE);
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_OTA);

    /* Ending with the active operation clears the guard. */
    mira_portal_busy_end(MIRA_PORTAL_OP_OTA);
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_NONE);

    /* Agent acquires the guard and blocks OTA and duplicate agent requests. */
    TEST_ASSERT(mira_portal_busy_begin(MIRA_PORTAL_OP_AGENT));
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_AGENT);
    TEST_ASSERT(!mira_portal_busy_begin(MIRA_PORTAL_OP_OTA));
    TEST_ASSERT(!mira_portal_busy_begin(MIRA_PORTAL_OP_AGENT));
    TEST_ASSERT(!mira_portal_busy_begin(MIRA_PORTAL_OP_NONE));
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_AGENT);

    /* Ending the wrong operation must not clear an active agent guard. */
    mira_portal_busy_end(MIRA_PORTAL_OP_OTA);
    mira_portal_busy_end(MIRA_PORTAL_OP_NONE);
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_AGENT);

    mira_portal_busy_end(MIRA_PORTAL_OP_AGENT);
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_NONE);

    /* A stale end after release is a no-op. */
    mira_portal_busy_end(MIRA_PORTAL_OP_AGENT);
    TEST_ASSERT(mira_portal_busy_active() == MIRA_PORTAL_OP_NONE);
}

int main(void)
{
    RUN_TEST(test_busy_guard);
    return 0;
}
