#pragma once

#include "signet_agent_proto.h"
#include "signet_agent_types.h"
#include "signet_ctap2.h"
#include "signet_ctaphid.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*signet_sha256_fn)(const uint8_t *data, size_t len, uint8_t out[32]);
typedef void (*signet_agent_phase_fn)(void *ctx, signet_agent_phase_t phase);

#define SIGNET_AGENT_MAX_RESIDENTS 8
#define SIGNET_AGENT_TOUCH_TIMEOUT_MS 30000

typedef struct {
    const signet_hid_transport_ops_t *hid;
    void *hid_ctx;
    signet_sha256_fn sha256;
    signet_agent_phase_fn on_phase;
    void *phase_ctx;
    uint32_t cid;
    bool cid_valid;
    uint32_t nonce_counter;
    bool residents_loaded;
    size_t resident_count;
    signet_ctap2_resident_t residents[SIGNET_AGENT_MAX_RESIDENTS];
} signet_agent_session_t;

void signet_agent_session_init(signet_agent_session_t *s,
                             const signet_hid_transport_ops_t *hid,
                             void *hid_ctx, signet_sha256_fn sha256,
                             signet_agent_phase_fn on_phase, void *phase_ctx);
void signet_agent_session_usb_reset(signet_agent_session_t *s);
bool signet_agent_session_handle(signet_agent_session_t *s,
                               const uint8_t *req, size_t req_len,
                               uint8_t *resp, size_t resp_cap,
                               size_t *resp_len);

#ifdef __cplusplus
}
#endif
