#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SIGNET_CTAP2_CMD_GET_ASSERTION 0x02u
#define SIGNET_CTAP2_CMD_GET_INFO 0x04u
#define SIGNET_CTAP2_CMD_CRED_MGMT 0x0Au

#define SIGNET_CTAP2_CM_GET_METADATA 0x01u
#define SIGNET_CTAP2_CM_ENUMERATE_RKS_BEGIN 0x02u
#define SIGNET_CTAP2_CM_ENUMERATE_RKS_NEXT 0x03u

#define SIGNET_CTAP2_OK 0x00u
#define SIGNET_CTAP2_ERR_UP_REQUIRED 0x19u
#define SIGNET_CTAP2_ERR_NO_CREDENTIALS 0x2Eu
#define SIGNET_CTAP2_ERR_PIN_REQUIRED 0x36u
#define SIGNET_CTAP2_ERR_ACTION_TIMEOUT 0x3Au
#define SIGNET_CTAP2_STATUS_INVALID 0xFFu

#define SIGNET_CTAP2_MAX_CRED_ID 256u

typedef struct {
    uint8_t credential_id[256];
    size_t credential_id_len;
    char rp_id[64];
    uint8_t pubkey[32];
    uint8_t user_id[64];
    size_t user_id_len;
} signet_ctap2_resident_t;

typedef struct {
    uint8_t flags;
    uint32_t sign_count;
    uint8_t signature[64];
} signet_ctap2_assertion_t;

typedef struct {
    bool fido2;
    bool client_pin_set;
} signet_ctap2_info_t;

typedef struct {
    uint32_t existing_rks;
    uint32_t max_remaining_rks;
} signet_ctap2_cred_metadata_t;

size_t signet_ctap2_build_get_info(uint8_t *out, size_t cap);
size_t signet_ctap2_build_get_assertion(uint8_t *out, size_t cap, const char *rp_id,
    const uint8_t client_data_hash[32], const uint8_t *credential_id, size_t credential_id_len,
    bool require_touch);
size_t signet_ctap2_build_cred_mgmt_get_metadata(uint8_t *out, size_t cap);
size_t signet_ctap2_build_cred_mgmt_enumerate_begin(uint8_t *out, size_t cap, const uint8_t rp_id_hash[32]);
size_t signet_ctap2_build_cred_mgmt_enumerate_next(uint8_t *out, size_t cap);
uint8_t signet_ctap2_response_status(const uint8_t *msg, size_t len);
bool signet_ctap2_parse_get_info(const uint8_t *msg, size_t len, signet_ctap2_info_t *out);
bool signet_ctap2_parse_get_assertion(const uint8_t *msg, size_t len, signet_ctap2_assertion_t *out);
bool signet_ctap2_parse_cred_metadata(const uint8_t *msg, size_t len, signet_ctap2_cred_metadata_t *out);
int signet_ctap2_parse_enumerate_response(const uint8_t *msg, size_t len, signet_ctap2_resident_t *out);

#ifdef __cplusplus
}
#endif
