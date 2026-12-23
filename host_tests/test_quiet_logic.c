#include <stdio.h>

#include "mira_quiet_logic.h"
#include "test_util.h"

static void test_grace_sleep_once(void)
{
    mira_quiet_state_t st;
    mira_quiet_init(&st, 1000);
    CHECK(!mira_quiet_is_quiet(&st));
    CHECK(mira_quiet_step(&st, 60999, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(!mira_quiet_is_quiet(&st));
    CHECK(mira_quiet_step(&st, 61000, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_SLEEP);
    CHECK(mira_quiet_is_quiet(&st));
    CHECK(mira_quiet_step(&st, 61000, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(mira_quiet_is_quiet(&st));
}

static void test_touch_postpones_sleep(void)
{
    mira_quiet_state_t st;
    mira_quiet_init(&st, 1000);
    mira_quiet_touch(&st, 5000);
    CHECK(mira_quiet_step(&st, 64999, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(mira_quiet_step(&st, 65000, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_SLEEP);
}

static void test_active_inputs_block_and_reset_grace(void)
{
    for (unsigned i = 0; i < 3; i++) {
        mira_quiet_state_t st;
        mira_quiet_init(&st, 0);
        bool usb = (i == 0);
        bool busy = (i == 1);
        bool setup = (i == 2);
        CHECK(mira_quiet_step(&st, 100000, 60000, usb, busy, setup) ==
              MIRA_QUIET_ACTION_NONE);
        CHECK(!mira_quiet_is_quiet(&st));
        CHECK(mira_quiet_step(&st, 159999, 60000, false, false, false) ==
              MIRA_QUIET_ACTION_NONE);
        CHECK(mira_quiet_step(&st, 160000, 60000, false, false, false) ==
              MIRA_QUIET_ACTION_SLEEP);
    }
}

static void test_wake_on_usb_and_new_grace(void)
{
    mira_quiet_state_t st;
    mira_quiet_init(&st, 0);
    CHECK(mira_quiet_step(&st, 61000, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_SLEEP);
    CHECK(mira_quiet_step(&st, 70000, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(mira_quiet_is_quiet(&st));
    CHECK(mira_quiet_step(&st, 70000, 60000, true, false, false) ==
          MIRA_QUIET_ACTION_WAKE);
    CHECK(!mira_quiet_is_quiet(&st));
    CHECK(mira_quiet_step(&st, 70000, 60000, true, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(mira_quiet_step(&st, 129999, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(mira_quiet_step(&st, 130000, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_SLEEP);
}

static void test_wrap_safe_elapsed(void)
{
    mira_quiet_state_t st;
    mira_quiet_init(&st, 0xFFFFFF00u);
    CHECK(mira_quiet_step(&st, 0x00000100u, 513, false, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(!mira_quiet_is_quiet(&st));

    mira_quiet_init(&st, 0xFFFFFF00u);
    CHECK(mira_quiet_step(&st, 0x00000100u, 500, false, false, false) ==
          MIRA_QUIET_ACTION_SLEEP);
}

static void test_disabled_and_null_safe(void)
{
    mira_quiet_state_t st;
    mira_quiet_init(&st, 0);
    CHECK(mira_quiet_step(&st, 0xFFFFFFFFu, 0, false, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(!mira_quiet_is_quiet(&st));

    mira_quiet_init(NULL, 0);
    mira_quiet_touch(NULL, 100);
    CHECK(mira_quiet_step(NULL, 100000, 60000, false, false, false) ==
          MIRA_QUIET_ACTION_NONE);
    CHECK(!mira_quiet_is_quiet(NULL));
}

int main(void)
{
    test_grace_sleep_once();
    test_touch_postpones_sleep();
    test_active_inputs_block_and_reset_grace();
    test_wake_on_usb_and_new_grace();
    test_wrap_safe_elapsed();
    test_disabled_and_null_safe();
    printf("test_quiet_logic: all tests passed\n");
    return 0;
}
