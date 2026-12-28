#include "ml_v6_policy.h"

#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "lwip/sockets.h"
#include "lwip/inet.h"
#else
#include <sys/socket.h>
#include <arpa/inet.h>
#endif

bool ml_addr_usable_v6(const uint8_t addr[16])
{
    if (!addr) return false;
    static const uint8_t zero[16] = {0};
    static const uint8_t loopback[16] = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1};
    if (memcmp(addr, zero, 16) == 0) return false;
    if (memcmp(addr, loopback, 16) == 0) return false;
    if (addr[0] == 0xfe && (addr[1] & 0xc0) == 0x80) return false; /* fe80::/10 */
    bool mapped = true;
    for (int i = 0; i < 10; i++) if (addr[i] != 0) mapped = false;
    if (addr[10] != 0xff || addr[11] != 0xff) mapped = false;
    return !mapped;
}

ml_addr_err_t ml_addr_select(const char *v4_text, const char *v6_text, ml_addr_set_t *out)
{
    if (!out) return ML_ADDR_NONE;
    memset(out, 0, sizeof *out);

    if (v4_text && v4_text[0]) {
        struct in_addr a4;
        if (inet_pton(AF_INET, v4_text, &a4) == 1 &&
            inet_ntop(AF_INET, &a4, out->v4, sizeof out->v4)) {
            out->has_v4 = true;
        }
    }
    if (v6_text && v6_text[0]) {
        struct in6_addr a6;
        if (inet_pton(AF_INET6, v6_text, &a6) != 1) return ML_ADDR_ERR_BAD_V6;
        if (!ml_addr_usable_v6(a6.s6_addr)) return ML_ADDR_ERR_BAD_V6;
        if (!inet_ntop(AF_INET6, &a6, out->v6, sizeof out->v6)) return ML_ADDR_ERR_BAD_V6;
        out->has_v6 = true;
    }
    if (out->has_v4 || out->has_v6) return ML_ADDR_OK;
    return ML_ADDR_NONE;
}

bool ml_should_install_v6(bool has_device_v6, bool exit_node, bool subnet_route)
{
    (void)exit_node;
    (void)subnet_route;
    return has_device_v6;
}

size_t ml_peer_allowed_ips(const char *v4_text, const char *v6_text,
                           char out[4][64], size_t cap)
{
    if (!out || cap == 0) return 0;
    ml_addr_set_t set;
    if (ml_addr_select(v4_text, v6_text, &set) != ML_ADDR_OK) return 0;
    size_t n = 0;
    if (set.has_v4 && n < cap) {
        snprintf(out[n], 64, "%s", set.v4);
        n++;
    }
    if (set.has_v6 && n < cap) {
        snprintf(out[n], 64, "%.59s/128", set.v6);
        n++;
    }
    return n;
}

bool ml_socket_family_allowed(int family)
{
    return family == AF_INET || family == AF_INET6;
}

bool ml_same_user_allowed(bool enabled, bool self_valid, int64_t self_user,
                          bool peer_valid, int64_t peer_user)
{
    if (!enabled) return true;
    return self_valid && peer_valid && self_user == peer_user;
}

static bool ml_derp_node_usable(const ml_derp_node_t *n, bool for_stun)
{
    if (!n) return false;
    if (for_stun) {
        return n->hostname[0] || n->ipv4[0] || n->ipv6[0];
    }
    return !n->stun_only && n->hostname[0];
}

static bool ml_derp_pick_node(const ml_derp_region_t *r, bool for_stun,
                              uint8_t *node_index_out)
{
    if (!r || r->region_id == 0 || r->avoid) return false;
    for (uint8_t i = 0; i < r->node_count && i < ML_MAX_DERP_NODES; i++) {
        if (ml_derp_node_usable(&r->nodes[i], for_stun)) {
            if (node_index_out) *node_index_out = i;
            return true;
        }
    }
    return false;
}

bool ml_derp_select_region(const ml_derp_region_t *regions, size_t count,
                           uint16_t preferred, bool for_stun,
                           ml_derp_choice_t *out)
{
    if (out) memset(out, 0, sizeof(*out));
    if (!regions || count == 0) return false;

    size_t first_usable = (size_t)-1;
    uint8_t first_node = 0;
    if (preferred != 0) {
        for (size_t i = 0; i < count; i++) {
            if (regions[i].region_id != preferred) continue;
            uint8_t node = 0;
            if (ml_derp_pick_node(&regions[i], for_stun, &node)) {
                if (out) {
                    out->region_id = regions[i].region_id;
                    out->node_index = node;
                    out->node = &regions[i].nodes[node];
                }
                return true;
            }
            break;  /* preferred exists but is unusable/avoided: fall back */
        }
    }

    for (size_t i = 0; i < count; i++) {
        uint8_t node = 0;
        if (ml_derp_pick_node(&regions[i], for_stun, &node)) {
            first_usable = i;
            first_node = node;
            break;
        }
    }
    if (first_usable == (size_t)-1) return false;
    if (out) {
        out->region_id = regions[first_usable].region_id;
        out->node_index = first_node;
        out->node = &regions[first_usable].nodes[first_node];
    }
    return true;
}
