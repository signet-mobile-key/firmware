#include <stdio.h>
#include <string.h>

#include "signet_net_logic.h"
#include "test_util.h"

static void test_state_mapping(void)
{
    signet_net_status_t s = {SIGNET_WIFI_IDLE, SIGNET_VPN_DISABLED};
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_BOOT);
    s.wifi = SIGNET_WIFI_CONNECTING;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_WIFI_CONNECTING);
    s.wifi = SIGNET_WIFI_ERROR;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_WIFI_ERROR);
    s.wifi = SIGNET_WIFI_CONNECTED;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_READY);
    s.vpn = SIGNET_VPN_CONNECTING;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_VPN_CONNECTING);
    s.vpn = SIGNET_VPN_NEEDS_LOGIN;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_VPN_CONNECTING);
    s.vpn = SIGNET_VPN_ERROR;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_VPN_ERROR);
    s.vpn = SIGNET_VPN_CONNECTED;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_ONLINE);
    s.wifi = SIGNET_WIFI_ERROR;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_WIFI_ERROR);
    s.wifi = SIGNET_WIFI_CONNECTING;
    s.vpn = SIGNET_VPN_CONNECTED;
    CHECK(signet_net_logic_map_state(&s) == SIGNET_STATE_WIFI_CONNECTING);
}

static void test_backoff_schedule(void)
{
    const uint32_t exp[] = {1000, 2000, 4000, 8000, 15000, 30000};
    for (unsigned i = 0; i < 6; i++) {
        CHECK(signet_net_logic_backoff_ms(i) == exp[i]);
    }
    CHECK(signet_net_logic_backoff_ms(6) == 30000);
    CHECK(signet_net_logic_backoff_ms(100) == 30000);
}

static void test_recovery_and_setup_timeout(void)
{
    signet_recovery_t r;
    signet_recovery_init(&r, 0);
    CHECK(!signet_recovery_on_failure(&r, 1000));
    CHECK(!signet_recovery_on_failure(&r, 60999));
    CHECK(signet_recovery_on_failure(&r, 61000));
    CHECK(signet_recovery_on_failure(&r, 70000));
    signet_recovery_on_progress(&r);
    CHECK(!r.failing);
    CHECK(!signet_recovery_on_failure(&r, 80000));
    CHECK(!signet_recovery_on_failure(&r, 139999));
    CHECK(signet_recovery_on_failure(&r, 140000));
    CHECK(!signet_recovery_setup_expired(1000, 600999));
    CHECK(signet_recovery_setup_expired(1000, 601000));
    /* Wrap-safe around uint32_t. */
    CHECK(!signet_recovery_setup_expired(0xFFFFFF00u, 0x00000100u));
    CHECK(signet_recovery_setup_expired(0xFFFF0000u, (uint32_t)(0xFFFF0000u + 600000u)));
    CHECK(!signet_recovery_setup_expired(0xFFFF0000u, (uint32_t)(0xFFFF0000u + 599999u)));
}

static void test_boot_button_requires_three_seconds_after_start(void)
{
    signet_boot_button_t b;
    signet_boot_button_init(&b);
    CHECK(!signet_boot_button_update(&b, 100, false));
    CHECK(!signet_boot_button_update(&b, 5000, true));
    CHECK(!signet_boot_button_update(&b, 7999, true));
    CHECK(signet_boot_button_update(&b, 8000, true));
    CHECK(!signet_boot_button_update(&b, 9000, true));
    CHECK(!signet_boot_button_update(&b, 9500, false));
    CHECK(!signet_boot_button_update(&b, 10000, true));
    CHECK(!signet_boot_button_update(&b, 12999, true));
    CHECK(signet_boot_button_update(&b, 13000, true));
    /* Holding from the very first call cannot fire before 3 s. */
    signet_boot_button_init(&b);
    CHECK(!signet_boot_button_update(&b, 0, true));
    CHECK(!signet_boot_button_update(&b, 2999, true));
    CHECK(signet_boot_button_update(&b, 3000, true));
    /* Wrap-safe long hold. */
    signet_boot_button_init(&b);
    CHECK(!signet_boot_button_update(&b, 0xFFFFFF00u, true));
    CHECK(!signet_boot_button_update(&b, 0x00000010u, true));
    CHECK(!signet_boot_button_update(&b, 0x00000AB7u, true));
    CHECK(signet_boot_button_update(&b, 0x00000AB8u, true));
}

static void test_boot_button_holds_three_and_eight_seconds(void)
{
    CHECK(SIGNET_BOOT_SETUP_HOLD_MS == 3000u);
    CHECK(SIGNET_BOOT_RESET_HOLD_MS == 8000u);

    /* 8 s setup-active reset threshold fires once, not at 7999 ms. */
    signet_boot_button_t b;
    signet_boot_button_init(&b);
    CHECK(!signet_boot_button_update_hold(&b, 100, true,
                                          SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(!signet_boot_button_update_hold(&b, 8099, true,
                                          SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(signet_boot_button_update_hold(&b, 8100, true,
                                         SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(!signet_boot_button_update_hold(&b, 9100, true,
                                          SIGNET_BOOT_RESET_HOLD_MS));

    /* Release resets the gesture: the next press needs a fresh 8 s. */
    CHECK(!signet_boot_button_update_hold(&b, 9500, false,
                                          SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(!signet_boot_button_update_hold(&b, 10000, true,
                                          SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(!signet_boot_button_update_hold(&b, 17999, true,
                                          SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(signet_boot_button_update_hold(&b, 18000, true,
                                         SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(!signet_boot_button_update_hold(&b, 19000, true,
                                          SIGNET_BOOT_RESET_HOLD_MS));

    /* The 3 s setup threshold still fires at 3000 ms, not 2999 ms. */
    signet_boot_button_init(&b);
    CHECK(!signet_boot_button_update_hold(&b, 5000, true,
                                          SIGNET_BOOT_SETUP_HOLD_MS));
    CHECK(!signet_boot_button_update_hold(&b, 7999, true,
                                          SIGNET_BOOT_SETUP_HOLD_MS));
    CHECK(signet_boot_button_update_hold(&b, 8000, true,
                                         SIGNET_BOOT_SETUP_HOLD_MS));
    /* Delegating wrapper keeps the existing 3 s behavior. */
    signet_boot_button_init(&b);
    CHECK(!signet_boot_button_update(&b, 0, true));
    CHECK(!signet_boot_button_update(&b, 2999, true));
    CHECK(signet_boot_button_update(&b, 3000, true));
    CHECK(!signet_boot_button_update(&b, 4000, true));

    /* Both thresholds are wrap-safe around uint32_t. */
    signet_boot_button_init(&b);
    CHECK(!signet_boot_button_update_hold(&b, 0xFFFFF000u, true,
                                          SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(!signet_boot_button_update_hold(
        &b, (uint32_t)(0xFFFFF000u + SIGNET_BOOT_RESET_HOLD_MS - 1u), true,
        SIGNET_BOOT_RESET_HOLD_MS));
    CHECK(signet_boot_button_update_hold(
        &b, (uint32_t)(0xFFFFF000u + SIGNET_BOOT_RESET_HOLD_MS), true,
        SIGNET_BOOT_RESET_HOLD_MS));

    signet_boot_button_init(&b);
    CHECK(!signet_boot_button_update_hold(&b, 0xFFFFF800u, true,
                                          SIGNET_BOOT_SETUP_HOLD_MS));
    CHECK(!signet_boot_button_update_hold(
        &b, (uint32_t)(0xFFFFF800u + SIGNET_BOOT_SETUP_HOLD_MS - 1u), true,
        SIGNET_BOOT_SETUP_HOLD_MS));
    CHECK(signet_boot_button_update_hold(
        &b, (uint32_t)(0xFFFFF800u + SIGNET_BOOT_SETUP_HOLD_MS), true,
        SIGNET_BOOT_SETUP_HOLD_MS));
}

static void test_setup_decision_and_ssid(void)
{
    CHECK(signet_boot_should_enter_setup(false));
    CHECK(!signet_boot_should_enter_setup(true));
    const uint8_t mac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xAB, 0x12};
    char out[20];
    memset(out, 'x', sizeof out);
    signet_net_format_setup_ssid(mac, out);
    CHECK(strcmp(out, "SIGNET-ONE-AB12") == 0);
    CHECK(strlen(out) == 15);
    const uint8_t mac2[6] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x0A};
    signet_net_format_setup_ssid(mac2, out);
    CHECK(strcmp(out, "SIGNET-ONE-040A") == 0);
}

static void test_resolve_setup_ssid(void)
{
    const uint8_t mac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xAB, 0x12};
    char out[SIGNET_WIFI_SSID_MAX + 1];

    memset(out, 'x', sizeof out);
    signet_net_resolve_setup_ssid(mac, NULL, out);
    CHECK(strcmp(out, "SIGNET-ONE-AB12") == 0);

    memset(out, 'x', sizeof out);
    signet_net_resolve_setup_ssid(mac, "", out);
    CHECK(strcmp(out, "SIGNET-ONE-AB12") == 0);

    memset(out, 'x', sizeof out);
    signet_net_resolve_setup_ssid(mac, "MySetup", out);
    CHECK(strcmp(out, "MySetup") == 0);

    char cc[sizeof out + 4];
    memset(cc, 'x', sizeof cc);
    const char *custom32 = "0123456789abcdef0123456789abcdef";
    CHECK(strlen(custom32) == SIGNET_WIFI_SSID_MAX);
    signet_net_resolve_setup_ssid(mac, custom32, cc);
    CHECK(strcmp(cc, custom32) == 0);
    CHECK(cc[SIGNET_WIFI_SSID_MAX] == '\0');
    for (size_t i = 0; i < 4; i++) {
        CHECK(cc[SIGNET_WIFI_SSID_MAX + 1 + i] == 'x');
    }

    memset(cc, 'x', sizeof cc);
    const char *too_long = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    signet_net_resolve_setup_ssid(mac, too_long, cc);
    CHECK(strlen(cc) == SIGNET_WIFI_SSID_MAX);
    CHECK(strncmp(cc, too_long, SIGNET_WIFI_SSID_MAX) == 0);
    for (size_t i = 0; i < 4; i++) {
        CHECK(cc[SIGNET_WIFI_SSID_MAX + 1 + i] == 'x');
    }
}

static void test_tailnet_addresses(void)
{
    const uint8_t v4_ok[][4] = {{100, 64, 0, 1}, {100, 100, 1, 2}, {100, 127, 255, 254}};
    for (size_t i = 0; i < sizeof v4_ok / sizeof v4_ok[0]; i++)
        CHECK(signet_net_is_tailnet_v4(v4_ok[i]));
    const uint8_t v4_no[][4] = {{100, 63, 255, 255}, {100, 128, 0, 1}, {192, 168, 1, 1}, {0, 0, 0, 0}};
    for (size_t i = 0; i < sizeof v4_no / sizeof v4_no[0]; i++)
        CHECK(!signet_net_is_tailnet_v4(v4_no[i]));
    const uint8_t v6_ok[16] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    CHECK(signet_net_is_tailnet_v6(v6_ok));
    const uint8_t v6_no[16] = {0xfd, 0x7a, 0x11, 0x5c, 0xa1, 0xe1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    CHECK(!signet_net_is_tailnet_v6(v6_no));
    CHECK(!signet_net_is_tailnet_v4(NULL));
    CHECK(!signet_net_is_tailnet_v6(NULL));
}

static void test_setup_ready_matrix(void)
{
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_IDLE, false, SIGNET_VPN_DISABLED));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTING, false, SIGNET_VPN_DISABLED));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_ERROR, false, SIGNET_VPN_DISABLED));
    CHECK(signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTED, false, SIGNET_VPN_DISABLED));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTED, false, SIGNET_VPN_CONNECTED));

    const signet_vpn_phase_t not_ready[] = {
        SIGNET_VPN_DISABLED, SIGNET_VPN_CONNECTING, SIGNET_VPN_NEEDS_LOGIN, SIGNET_VPN_ERROR
    };
    for (size_t i = 0; i < sizeof not_ready / sizeof not_ready[0]; i++)
        CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTED, true, not_ready[i]));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTING, true, SIGNET_VPN_CONNECTED));
    CHECK(!signet_net_logic_setup_ready(SIGNET_WIFI_ERROR, true, SIGNET_VPN_CONNECTED));
    CHECK(signet_net_logic_setup_ready(SIGNET_WIFI_CONNECTED, true, SIGNET_VPN_CONNECTED));
}

static void test_format_mac(void)
{
    char out[18] = "garbage";
    const uint8_t mac[6] = {0x28, 0x84, 0x85, 0x68, 0xc6, 0x70};
    signet_net_format_mac(mac, out);
    CHECK(strcmp(out, "28:84:85:68:C6:70") == 0);
    CHECK(strlen(out) == 17);
    out[0] = 'x';
    signet_net_format_mac(NULL, out);
    CHECK(out[0] == '\0');
}

static void test_factory_reset_retry_gate(void)
{
    signet_factory_reset_retry_t r;
    signet_factory_reset_retry_init(&r);
    CHECK(signet_factory_reset_retry_delay_ms(&r) == 100);
    CHECK(!signet_factory_reset_ready_to_restart(&r, false, false));
    CHECK(r.failed_attempts == 1);
    CHECK(signet_factory_reset_retry_delay_ms(&r) == 100);
    CHECK(!signet_factory_reset_ready_to_restart(&r, true, false));
    CHECK(!signet_factory_reset_ready_to_restart(&r, false, true));
    CHECK(r.failed_attempts == 3);
    CHECK(signet_factory_reset_retry_delay_ms(&r) == 500);
    for (int i = 0; i < 100; i++) {
        CHECK(!signet_factory_reset_ready_to_restart(&r, false, true));
    }
    CHECK(r.failed_attempts == 103);
    CHECK(signet_factory_reset_retry_delay_ms(&r) == 1000);
    CHECK(signet_factory_reset_ready_to_restart(&r, true, true));
    CHECK(r.failed_attempts == 0);
    CHECK(signet_factory_reset_retry_delay_ms(&r) == 100);
}

int main(void)
{
    test_state_mapping();
    test_backoff_schedule();
    test_recovery_and_setup_timeout();
    test_boot_button_requires_three_seconds_after_start();
    test_boot_button_holds_three_and_eight_seconds();
    test_setup_decision_and_ssid();
    test_resolve_setup_ssid();
    test_tailnet_addresses();
    test_setup_ready_matrix();
    test_format_mac();
    test_factory_reset_retry_gate();
    printf("test_net_logic: all tests passed\n");
    return 0;
}
