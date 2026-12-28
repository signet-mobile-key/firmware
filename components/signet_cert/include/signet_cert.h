#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SIGNET_CERT_DISABLED = 0,
    SIGNET_CERT_WAITING_VPN,
    SIGNET_CERT_WAITING_DOMAIN,
    SIGNET_CERT_SYNCING_TIME,
    SIGNET_CERT_REQUESTING,
    SIGNET_CERT_READY,
    SIGNET_CERT_ERROR,
} signet_cert_phase_t;

/* Start (or enable) the background certificate manager. When enabled is false
 * the cached certificate is ignored and no HTTPS material is reported. */
void signet_cert_start(bool enabled);
void signet_cert_set_enabled(bool enabled);
void signet_cert_stop(void);

/* Reset-safe shutdown: permanently blocks certificate-store writes and waits
 * for both cert_task and any in-flight ACME worker to finish before returning.
 * Must be called before nvs_flash_erase() during factory reset. */
void signet_cert_quiesce_for_reset(void);

signet_cert_phase_t signet_cert_get_phase(void);
const char *signet_cert_phase_name(signet_cert_phase_t phase);
bool signet_cert_get_error(char *out, size_t cap);
bool signet_cert_get_domain(char *out, size_t cap);

/* True when a certificate for expected_domain (or any domain when NULL/empty)
 * is loaded and currently valid. */
bool signet_cert_is_ready(const char *expected_domain);
uint32_t signet_cert_generation(void);

/* Maximum PEM sizes exposed for HTTPS server startup. */
#define SIGNET_CERT_PEM_MAX 8192
#define SIGNET_CERT_KEY_MAX 2048

/* Copy the current certificate chain and private key into caller buffers
 * under the certificate mutex, so a concurrent renewal cannot change them
 * while a server copies the PEM data. Returns false when not available or
 * the caller buffers are too small. */
bool signet_cert_copy_pem(char *cert, size_t cert_cap, size_t *cert_len,
                        char *key, size_t key_cap, size_t *key_len);

/* Allocate exact-sized copies of the current certificate chain and private
 * key under the certificate mutex. The caller owns both buffers (and must
 * wipe/free the key). Returns false when no certificate is available or
 * memory allocation failed. */
bool signet_cert_copy_pem_alloc(char **cert, size_t *cert_len,
                              char **key, size_t *key_len);

#ifdef __cplusplus
}
#endif
