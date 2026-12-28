#include <stdio.h>

#include "signet_quiet_logic.h"
#include "test_util.h"

static void test_grace_sleep_once(void)
{
    signet_quiet_state_t st;
    signet_quiet_init(&st, 1000);
    CHECK(!signet_quiet_is_quiet(&st));
    CHECK(signet_quiet_step(&st, 60999, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(!signet_quiet_is_quiet(&st));
    CHECK(signet_quiet_step(&st, 61000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_SLEEP);
    CHECK(signet_quiet_is_quiet(&st));
    CHECK(signet_quiet_step(&st, 61000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(signet_quiet_is_quiet(&st));
}

static void test_touch_postpones_sleep(void)
{
    signet_quiet_state_t st;
    signet_quiet_init(&st, 1000);
    signet_quiet_touch(&st, 5000);
    CHECK(signet_quiet_step(&st, 64999, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(signet_quiet_step(&st, 65000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_SLEEP);
}

static void test_active_inputs_block_and_reset_grace(void)
{
    for (unsigned i = 0; i < 3; i++) {
        signet_quiet_state_t st;
        signet_quiet_init(&st, 0);
        bool usb = (i == 0);
        bool busy = (i == 1);
        bool setup = (i == 2);
        CHECK(signet_quiet_step(&st, 100000, 60000, usb, busy, setup) ==
              SIGNET_QUIET_ACTION_NONE);
        CHECK(!signet_quiet_is_quiet(&st));
        CHECK(signet_quiet_step(&st, 159999, 60000, false, false, false) ==
              SIGNET_QUIET_ACTION_NONE);
        CHECK(signet_quiet_step(&st, 160000, 60000, false, false, false) ==
              SIGNET_QUIET_ACTION_SLEEP);
    }
}

static void test_wake_on_usb_and_new_grace(void)
{
    signet_quiet_state_t st;
    signet_quiet_init(&st, 0);
    CHECK(signet_quiet_step(&st, 61000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_SLEEP);
    CHECK(signet_quiet_step(&st, 70000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(signet_quiet_is_quiet(&st));
    CHECK(signet_quiet_step(&st, 70000, 60000, true, false, false) ==
          SIGNET_QUIET_ACTION_WAKE);
    CHECK(!signet_quiet_is_quiet(&st));
    CHECK(signet_quiet_step(&st, 70000, 60000, true, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(signet_quiet_step(&st, 129999, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(signet_quiet_step(&st, 130000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_SLEEP);
}

static void test_wake_on_portal_activity(void)
{
    signet_quiet_state_t st;
    signet_quiet_init(&st, 0);
    CHECK(signet_quiet_step(&st, 61000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_SLEEP);
    CHECK(signet_quiet_is_quiet(&st));

    signet_quiet_touch(&st, 70000);
    CHECK(!signet_quiet_is_quiet(&st));
    CHECK(signet_quiet_step(&st, 70000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(signet_quiet_step(&st, 129999, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(signet_quiet_step(&st, 130000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_SLEEP);
}

static void test_wake_on_portal_busy_and_setup(void)
{
    for (unsigned i = 0; i < 2; i++) {
        signet_quiet_state_t st;
        signet_quiet_init(&st, 0);
        CHECK(signet_quiet_step(&st, 61000, 60000, false, false, false) ==
              SIGNET_QUIET_ACTION_SLEEP);
        bool busy = (i == 0);
        bool setup = (i == 1);
        CHECK(signet_quiet_step(&st, 70000, 60000, false, busy, setup) ==
              SIGNET_QUIET_ACTION_WAKE);
        CHECK(!signet_quiet_is_quiet(&st));
        CHECK(signet_quiet_step(&st, 70000, 60000, false, busy, setup) ==
              SIGNET_QUIET_ACTION_NONE);
    }
}

static void test_wrap_safe_elapsed(void)
{
    signet_quiet_state_t st;
    signet_quiet_init(&st, 0xFFFFFF00u);
    CHECK(signet_quiet_step(&st, 0x00000100u, 513, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(!signet_quiet_is_quiet(&st));

    signet_quiet_init(&st, 0xFFFFFF00u);
    CHECK(signet_quiet_step(&st, 0x00000100u, 500, false, false, false) ==
          SIGNET_QUIET_ACTION_SLEEP);
}

static void test_disabled_and_null_safe(void)
{
    signet_quiet_state_t st;
    signet_quiet_init(&st, 0);
    CHECK(signet_quiet_step(&st, 0xFFFFFFFFu, 0, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(!signet_quiet_is_quiet(&st));

    signet_quiet_init(NULL, 0);
    signet_quiet_touch(NULL, 100);
    CHECK(signet_quiet_step(NULL, 100000, 60000, false, false, false) ==
          SIGNET_QUIET_ACTION_NONE);
    CHECK(!signet_quiet_is_quiet(NULL));
}

static void test_config_quiet_grace_ms(void)
{
    CHECK(signet_quiet_grace_ms(true, 60) == 60000u);
    CHECK(signet_quiet_grace_ms(false, 60) == 0u);
    CHECK(signet_quiet_grace_ms(true, 5) == 5000u);
    CHECK(signet_quiet_grace_ms(true, 86400) == 86400000u);
    CHECK(signet_quiet_grace_ms(true, 4294967u) == 4294967000u);
    CHECK(signet_quiet_grace_ms(true, 4294968u) == UINT32_MAX);
    CHECK(signet_quiet_grace_ms(true, UINT32_MAX) == UINT32_MAX);
}

int main(void)
{
    test_grace_sleep_once();
    test_touch_postpones_sleep();
    test_active_inputs_block_and_reset_grace();
    test_wake_on_usb_and_new_grace();
    test_wake_on_portal_activity();
    test_wake_on_portal_busy_and_setup();
    test_wrap_safe_elapsed();
    test_disabled_and_null_safe();
    test_config_quiet_grace_ms();
    printf("test_quiet_logic: all tests passed\n");
    return 0;
}
