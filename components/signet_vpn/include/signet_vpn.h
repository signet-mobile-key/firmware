#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "signet_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Shared with the network-state mapping in signet_net_logic.h. */
typedef enum {
    SIGNET_VPN_DISABLED = 0,
    SIGNET_VPN_CONNECTING,
    SIGNET_VPN_CONNECTED,
    SIGNET_VPN_ERROR,
    SIGNET_VPN_NEEDS_LOGIN,
} signet_vpn_phase_t;

#define SIGNET_VPN_LOGIN_URL_MAX 256
#define SIGNET_VPN_FQDN_MAX 128

typedef signet_vpn_phase_t signet_vpn_state_t;
#define SIGNET_VPN_STOPPED SIGNET_VPN_DISABLED

typedef void (*signet_vpn_state_cb_t)(signet_vpn_state_t state, const char *error, void *ctx);

esp_err_t signet_vpn_start(const signet_config_t *cfg, signet_vpn_state_cb_t cb, void *ctx);
void signet_vpn_stop(void);
signet_vpn_state_t signet_vpn_get_state(void);
bool signet_vpn_get_ipv4(char out[16]);
bool signet_vpn_get_ipv6(char out[64]);
/* Copy the pending interactive-login URL. The URL is a credential until it
 * is used; false when no login is pending or the buffer is too small. */
bool signet_vpn_get_login_url(char *out, size_t cap);
/* Full MagicDNS node FQDN and the first control-provided CertDomains entry. */
bool signet_vpn_get_fqdn(char *out, size_t cap);
bool signet_vpn_get_cert_domain(char *out, size_t cap);
/* Ask the control plane to publish an ACME DNS-01 TXT record. */
esp_err_t signet_vpn_set_dns(const char *name, const char *type, const char *value,
                           uint32_t timeout_ms);
/* Confirm a pending OTA image after a healthy boot so the bootloader keeps it. */
void signet_vpn_confirm_ota(void);

#ifdef __cplusplus
}
#endif
