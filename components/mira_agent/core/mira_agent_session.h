#pragma once

#include "mira_agent_proto.h"
#include "mira_agent_types.h"
#include "mira_ctap2.h"
#include "mira_ctaphid.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*mira_sha256_fn)(const uint8_t *data, size_t len, uint8_t out[32]);
typedef void (*mira_agent_phase_fn)(void *ctx, mira_agent_phase_t phase);

#define MIRA_AGENT_MAX_RESIDENTS 8
#define MIRA_AGENT_TOUCH_TIMEOUT_MS 30000

typedef struct {
    const mira_hid_transport_ops_t *hid;
    void *hid_ctx;
    mira_sha256_fn sha256;
    mira_agent_phase_fn on_phase;
    void *phase_ctx;
    uint32_t cid;
    bool cid_valid;
    uint32_t nonce_counter;
    bool residents_loaded;
    size_t resident_count;
    mira_ctap2_resident_t residents[MIRA_AGENT_MAX_RESIDENTS];
} mira_agent_session_t;

void mira_agent_session_init(mira_agent_session_t *s,
                             const mira_hid_transport_ops_t *hid,
                             void *hid_ctx, mira_sha256_fn sha256,
                             mira_agent_phase_fn on_phase, void *phase_ctx);
void mira_agent_session_usb_reset(mira_agent_session_t *s);
bool mira_agent_session_handle(mira_agent_session_t *s,
                               const uint8_t *req, size_t req_len,
                               uint8_t *resp, size_t resp_cap,
                               size_t *resp_len);

#ifdef __cplusplus
}
#endif
