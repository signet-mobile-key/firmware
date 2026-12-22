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

#ifdef __cplusplus
}
#endif
