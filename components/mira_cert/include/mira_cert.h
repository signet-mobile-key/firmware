#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MIRA_CERT_DISABLED = 0,
    MIRA_CERT_WAITING_VPN,
    MIRA_CERT_WAITING_DOMAIN,
    MIRA_CERT_SYNCING_TIME,
    MIRA_CERT_REQUESTING,
    MIRA_CERT_READY,
    MIRA_CERT_ERROR,
} mira_cert_phase_t;

/* Start (or enable) the background certificate manager. When enabled is false
 * the cached certificate is ignored and no HTTPS material is reported. */
void mira_cert_start(bool enabled);
void mira_cert_set_enabled(bool enabled);
void mira_cert_stop(void);

mira_cert_phase_t mira_cert_get_phase(void);
const char *mira_cert_phase_name(mira_cert_phase_t phase);
bool mira_cert_get_error(char *out, size_t cap);
bool mira_cert_get_domain(char *out, size_t cap);

/* True when a certificate for expected_domain (or any domain when NULL/empty)
 * is loaded and currently valid. */
bool mira_cert_is_ready(const char *expected_domain);
uint32_t mira_cert_generation(void);

/* Maximum PEM sizes exposed for HTTPS server startup. */
#define MIRA_CERT_PEM_MAX 8192
#define MIRA_CERT_KEY_MAX 2048

/* Copy the current certificate chain and private key into caller buffers
 * under the certificate mutex, so a concurrent renewal cannot change them
 * while a server copies the PEM data. Returns false when not available or
 * the caller buffers are too small. */
bool mira_cert_copy_pem(char *cert, size_t cert_cap, size_t *cert_len,
                        char *key, size_t key_cap, size_t *key_len);

/* Allocate exact-sized copies of the current certificate chain and private
 * key under the certificate mutex. The caller owns both buffers (and must
 * wipe/free the key). Returns false when no certificate is available or
 * memory allocation failed. */
bool mira_cert_copy_pem_alloc(char **cert, size_t *cert_len,
                              char **key, size_t *key_len);

#ifdef __cplusplus
}
#endif
