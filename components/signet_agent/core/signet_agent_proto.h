#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SIGNET_AGENT_MAX_MESSAGE 4096u
#define SIGNET_AGENT_MAX_IDENTITIES 8u

#define SIGNET_AGENTC_REQUEST_IDENTITIES 11u
#define SIGNET_AGENTC_SIGN_REQUEST 13u
#define SIGNET_AGENT_IDENTITIES_ANSWER 12u
#define SIGNET_AGENT_SIGN_RESPONSE 14u
#define SIGNET_AGENT_FAILURE 5u

#define SIGNET_AGENT_SK_ALG "sk-ssh-ed25519@openssh.com"

typedef struct {
    uint8_t type;
    const uint8_t *payload;
    size_t payload_len;
} signet_agent_req_t;

typedef struct {
    const uint8_t *key_blob;
    size_t key_blob_len;
    const uint8_t *data;
    size_t data_len;
    uint32_t flags;
} signet_agent_sign_req_t;

typedef struct {
    uint8_t pubkey[32];
    const uint8_t *application;
    size_t application_len;
} signet_agent_sk_pubkey_t;

bool signet_agent_parse_request(const uint8_t *buf, size_t len, signet_agent_req_t *out);
bool signet_agent_parse_sign_request(const signet_agent_req_t *req, signet_agent_sign_req_t *out);
bool signet_agent_parse_sk_pubkey_blob(const uint8_t *blob, size_t len,
                                     signet_agent_sk_pubkey_t *out);

size_t signet_agent_build_failure(uint8_t *out, size_t cap);
size_t signet_agent_build_pubkey_blob(uint8_t *out, size_t cap,
                                    const uint8_t pubkey[32],
                                    const char *application);
size_t signet_agent_build_identities_answer(uint8_t *out, size_t cap,
                                          const uint8_t *const *key_blobs,
                                          const size_t *key_blob_lens,
                                          const char *const *comments, size_t count);
size_t signet_agent_build_sk_signature_blob(uint8_t *out, size_t cap,
                                          const uint8_t sig64[64], uint8_t flags,
                                          uint32_t counter);
size_t signet_agent_build_sign_response(uint8_t *out, size_t cap,
                                      const uint8_t *sig_blob, size_t sig_blob_len);

#ifdef __cplusplus
}
#endif
