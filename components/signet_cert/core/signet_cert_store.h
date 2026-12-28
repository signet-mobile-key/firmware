#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Preserved certificate NVS namespace, unchanged for existing devices.
 * Stored keys also remain unchanged: cert, key, domain, acct_url, acct_dir. */
#define SIGNET_CERT_NVS_NAMESPACE "mira_cert"

const char *signet_cert_store_namespace(void);

bool signet_cert_store_load_blob(const char *key, char *buf, size_t cap,
                                 size_t *out_len);
bool signet_cert_store_load_str(const char *key, char *buf, size_t cap);
bool signet_cert_store_save_blob(const char *key, const char *data, size_t len);
bool signet_cert_store_save_str(const char *key, const char *value);
void signet_cert_store_erase(const char *key);

/* Factory-reset shutdown latch: once enabled, every mutating store operation
 * is refused before touching NVS so an in-flight certificate worker cannot
 * recreate certificate/private-key/ACME state during or after NVS erase. */
void signet_cert_store_set_factory_reset_shutdown(bool shutdown);
bool signet_cert_store_factory_reset_shutdown(void);

/* Load the stored certificate/key/domain trio from the preserved namespace.
 * Returns false if any required field is absent; never erases stored data. */
bool signet_cert_store_load_identity(char *cert, size_t cert_cap, size_t *cert_len,
                                     char *key, size_t key_cap, size_t *key_len,
                                     char *domain, size_t domain_cap);

#ifdef __cplusplus
}
#endif
