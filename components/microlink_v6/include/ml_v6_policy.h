#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ML_ADDR_OK = 0,
    ML_ADDR_NONE,
    ML_ADDR_ERR_BAD_V6,
} ml_addr_err_t;

typedef struct {
    bool has_v4;
    bool has_v6;
    char v4[16];
    char v6[64];
} ml_addr_set_t;

ml_addr_err_t ml_addr_select(const char *v4_text, const char *v6_text, ml_addr_set_t *out);
bool ml_addr_usable_v6(const uint8_t addr[16]);
bool ml_should_install_v6(bool has_device_v6, bool exit_node, bool subnet_route);
size_t ml_peer_allowed_ips(const char *v4_text, const char *v6_text,
                           char out[4][64], size_t cap);
bool ml_socket_family_allowed(int family);
bool ml_same_user_allowed(bool enabled, bool self_valid, int64_t self_user,
                          bool peer_valid, int64_t peer_user);

/* Parsed DERP map (kept here so the region-selection policy is host-testable). */
#define ML_MAX_DERP_REGIONS     32
#define ML_MAX_DERP_NODES       4

typedef struct {
    char hostname[64];
    char ipv4[16];
    char ipv6[46];
    uint16_t stun_port;     /* 0 = default 3478 */
    uint16_t derp_port;     /* 0 = default 443 */
    bool stun_only;         /* true if node only serves STUN, not DERP */
} ml_derp_node_t;

typedef struct {
    uint16_t region_id;
    char code[8];           /* e.g. "dfw", "nyc", "sfo" */
    ml_derp_node_t nodes[ML_MAX_DERP_NODES];
    uint8_t node_count;
    bool avoid;             /* true if region should be avoided */
} ml_derp_region_t;

typedef struct {
    uint16_t region_id;
    uint8_t node_index;
    const ml_derp_node_t *node;
} ml_derp_choice_t;

/* Choose the preferred region from a parsed DERPMap. Returns true and fills
 * out when a usable region exists: preferred if it is present and usable,
 * otherwise the first usable region in DERPMap order. Avoided regions are
 * skipped. A DERP choice requires a non-stun-only node with a hostname;
 * a STUN choice accepts any node with a hostname or literal address. */
bool ml_derp_select_region(const ml_derp_region_t *regions, size_t count,
                           uint16_t preferred, bool for_stun,
                           ml_derp_choice_t *out);

#ifdef __cplusplus
}
#endif
