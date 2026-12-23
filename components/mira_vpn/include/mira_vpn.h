#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "mira_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Shared with the network-state mapping in mira_net_logic.h. */
typedef enum {
    MIRA_VPN_DISABLED = 0,
    MIRA_VPN_CONNECTING,
    MIRA_VPN_CONNECTED,
    MIRA_VPN_ERROR,
    MIRA_VPN_NEEDS_LOGIN,
} mira_vpn_phase_t;

#define MIRA_VPN_LOGIN_URL_MAX 256
#define MIRA_VPN_FQDN_MAX 128

typedef mira_vpn_phase_t mira_vpn_state_t;
#define MIRA_VPN_STOPPED MIRA_VPN_DISABLED

typedef void (*mira_vpn_state_cb_t)(mira_vpn_state_t state, const char *error, void *ctx);

esp_err_t mira_vpn_start(const mira_config_t *cfg, mira_vpn_state_cb_t cb, void *ctx);
void mira_vpn_stop(void);
mira_vpn_state_t mira_vpn_get_state(void);
bool mira_vpn_get_ipv4(char out[16]);
bool mira_vpn_get_ipv6(char out[64]);
/* Copy the pending interactive-login URL. The URL is a credential until it
 * is used; false when no login is pending or the buffer is too small. */
bool mira_vpn_get_login_url(char *out, size_t cap);
/* Full MagicDNS node FQDN and the first control-provided CertDomains entry. */
bool mira_vpn_get_fqdn(char *out, size_t cap);
bool mira_vpn_get_cert_domain(char *out, size_t cap);
/* Ask the control plane to publish an ACME DNS-01 TXT record. */
esp_err_t mira_vpn_set_dns(const char *name, const char *type, const char *value,
                           uint32_t timeout_ms);
/* Confirm a pending OTA image after a healthy boot so the bootloader keeps it. */
void mira_vpn_confirm_ota(void);

#ifdef __cplusplus
}
#endif
