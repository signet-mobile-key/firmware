#include "test_util.h"
#include "ml_v6_policy.h"
#include <string.h>
#include <sys/socket.h>
#include <arpa/inet.h>

static void test_addr_policy_keeps_ipv4_only(void) {
    ml_addr_set_t out;
    memset(&out, 0xaa, sizeof out);
    CHECK(ml_addr_select("100.64.0.2", NULL, &out) == ML_ADDR_OK);
    CHECK(out.has_v4);
    CHECK(!out.has_v6);
    CHECK(strcmp(out.v4, "100.64.0.2") == 0);
    CHECK(out.v6[0] == '\0');
}

static void test_addr_policy_allows_ipv6_only(void) {
    ml_addr_set_t out;
    CHECK(ml_addr_select(NULL, "fd7a:115c:a1e0:1::2", &out) == ML_ADDR_OK);
    CHECK(!out.has_v4);
    CHECK(out.has_v6);
    CHECK(out.v4[0] == '\0');
    CHECK(strcmp(out.v6, "fd7a:115c:a1e0:1::2") == 0);
}

static void test_addr_policy_installs_both_families(void) {
    ml_addr_set_t out;
    CHECK(ml_addr_select("100.64.0.2", "fd7a:115c:a1e0:1::2", &out) == ML_ADDR_OK);
    CHECK(out.has_v4 && out.has_v6);
    CHECK(strcmp(out.v4, "100.64.0.2") == 0);
    CHECK(strcmp(out.v6, "fd7a:115c:a1e0:1::2") == 0);
    CHECK(ml_addr_select(NULL, NULL, &out) == ML_ADDR_NONE);
    CHECK(!out.has_v4 && !out.has_v6);
    CHECK(ml_addr_select(NULL, "::1", &out) == ML_ADDR_ERR_BAD_V6);
    CHECK(ml_addr_select(NULL, "fe80::1", &out) == ML_ADDR_ERR_BAD_V6);
    CHECK(ml_addr_select(NULL, "::ffff:100.64.0.2", &out) == ML_ADDR_ERR_BAD_V6);
}

static void test_peer_ipv6_installed_without_router_mode(void) {
    uint8_t good[16], bad[16];
    CHECK(inet_pton(AF_INET6, "fd7a:115c:a1e0:1::2", good) == 1);
    CHECK(ml_addr_usable_v6(good));
    CHECK(inet_pton(AF_INET6, "fd7a:115c:a1e0:1::1", good) == 1);
    CHECK(ml_addr_usable_v6(good));
    CHECK(inet_pton(AF_INET6, "::", bad) == 1);
    CHECK(!ml_addr_usable_v6(bad));
    CHECK(inet_pton(AF_INET6, "::1", bad) == 1);
    CHECK(!ml_addr_usable_v6(bad));
    CHECK(inet_pton(AF_INET6, "fe80::1", bad) == 1);
    CHECK(!ml_addr_usable_v6(bad));
    CHECK(inet_pton(AF_INET6, "::ffff:100.64.0.2", bad) == 1);
    CHECK(!ml_addr_usable_v6(bad));
    CHECK(ml_should_install_v6(true, false, false));
    CHECK(!ml_should_install_v6(false, true, true));

    char out[4][64];
    CHECK(ml_peer_allowed_ips("100.64.0.2", "fd7a:115c:a1e0:1::3", out, 4) == 2);
    CHECK(strcmp(out[0], "100.64.0.2") == 0);
    CHECK(strcmp(out[1], "fd7a:115c:a1e0:1::3/128") == 0);
    CHECK(ml_peer_allowed_ips(NULL, "fd7a:115c:a1e0:1::3", out, 4) == 1);
    CHECK(strcmp(out[0], "fd7a:115c:a1e0:1::3/128") == 0);
    CHECK(ml_peer_allowed_ips("100.64.0.2", NULL, out, 4) == 1);
    CHECK(strcmp(out[0], "100.64.0.2") == 0);
    CHECK(ml_peer_allowed_ips(NULL, NULL, out, 4) == 0);
}

static void test_socket_family_accepts_both(void) {
    CHECK(ml_socket_family_allowed(AF_INET));
    CHECK(ml_socket_family_allowed(AF_INET6));
    CHECK(!ml_socket_family_allowed(AF_UNSPEC));
}

static void test_same_user_policy(void) {
    CHECK(ml_same_user_allowed(false, false, 0, false, 0));
    CHECK(ml_same_user_allowed(false, true, 7, false, 0));
    CHECK(!ml_same_user_allowed(true, false, 7, true, 7));
    CHECK(!ml_same_user_allowed(true, true, 7, false, 0));
    CHECK(!ml_same_user_allowed(true, true, 7, true, 8));
    CHECK(ml_same_user_allowed(true, true, 7, true, 7));
}


static void test_derp_select_prefers_usable_region(void) {
    ml_derp_region_t r[3];
    memset(r, 0, sizeof r);
    r[0].region_id = 9; r[0].avoid = false; r[0].node_count = 1;
    strcpy(r[0].nodes[0].hostname, "derp9.example");
    r[1].region_id = 999; r[1].avoid = false; r[1].node_count = 1;
    strcpy(r[1].nodes[0].hostname, "derp999.example");
    r[1].nodes[0].derp_port = 8443;
    r[2].region_id = 1000; r[2].avoid = false; r[2].node_count = 1;
    strcpy(r[2].nodes[0].hostname, "derp1000.example");

    ml_derp_choice_t c;
    CHECK(ml_derp_select_region(r, 3, 9, false, &c));
    CHECK(c.region_id == 9 && c.node_index == 0);
    CHECK(c.node && strcmp(c.node->hostname, "derp9.example") == 0);
}

static void test_derp_select_falls_back_when_preferred_missing_or_unusable(void) {
    ml_derp_region_t r[3];
    memset(r, 0, sizeof r);
    r[0].region_id = 9; r[0].avoid = true; r[0].node_count = 1;
    strcpy(r[0].nodes[0].hostname, "derp9.example");
    r[1].region_id = 900; r[1].avoid = false; r[1].node_count = 1;
    r[1].nodes[0].stun_only = true;
    strcpy(r[1].nodes[0].hostname, "stun900.example");
    r[2].region_id = 999; r[2].avoid = false; r[2].node_count = 1;
    strcpy(r[2].nodes[0].hostname, "derp999.example");

    ml_derp_choice_t c;
    /* Preferred 9 is absent; 900 is stun-only, so DERP picks 999. */
    CHECK(ml_derp_select_region(r, 3, 9, false, &c));
    CHECK(c.region_id == 999 && c.node_index == 0);
    /* Preferred 9 is present but avoided: still skip it. */
    CHECK(ml_derp_select_region(r, 3, 900, false, &c));
    CHECK(c.region_id == 999);
    /* For STUN, the stun-only region is usable and preferred. */
    CHECK(ml_derp_select_region(r, 3, 900, true, &c));
    CHECK(c.region_id == 900);
    CHECK(c.node && c.node->stun_only);
    /* No usable DERP region at all -> false. */
    r[2].avoid = true;
    CHECK(!ml_derp_select_region(r, 3, 9, false, &c));
    CHECK(!ml_derp_select_region(r, 0, 9, false, &c));
    CHECK(!ml_derp_select_region(NULL, 3, 9, false, &c));
}

int main(void) {
    RUN_TEST(test_addr_policy_keeps_ipv4_only);
    RUN_TEST(test_addr_policy_allows_ipv6_only);
    RUN_TEST(test_addr_policy_installs_both_families);
    RUN_TEST(test_peer_ipv6_installed_without_router_mode);
    RUN_TEST(test_socket_family_accepts_both);
    RUN_TEST(test_same_user_policy);
    RUN_TEST(test_derp_select_prefers_usable_region);
    RUN_TEST(test_derp_select_falls_back_when_preferred_missing_or_unusable);
    return 0;
}
