#pragma once

#include "esp_err.h"
#include "signet_agent_proto.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize the agent runtime. Idempotent. */
esp_err_t signet_agent_init(void);

/* Handle one bounded SSH-agent request frame (including its 4-byte length
 * prefix). Returns true when a response was produced in resp/resp_len,
 * including a valid SSH_AGENT_FAILURE reply for malformed requests. Returns
 * false for invalid arguments/oversized inputs or when no response fits. */
bool signet_agent_handle_http_request(const uint8_t *req, size_t req_len,
                                    uint8_t *resp, size_t resp_cap,
                                    size_t *resp_len);

/* True while a FIDO2 USB HID interface is present and claimed. */
bool signet_agent_present(void);

#ifdef __cplusplus
}
#endif
