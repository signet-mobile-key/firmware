#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MIRA_AGENT_PHASE_IDLE = 0,
    MIRA_AGENT_PHASE_WAIT_KEY,
    MIRA_AGENT_PHASE_WAIT_TOUCH,
    MIRA_AGENT_PHASE_SIGNED,
    MIRA_AGENT_PHASE_ERROR
} mira_agent_phase_t;

/* Transport operations used by the CTAPHID/CTAP2 session core. Reports are
 * fixed 64-byte USB HID interrupt reports; callers bound every wait with
 * timeout_ms. */
typedef struct {
    bool (*send)(void *ctx, const uint8_t report[64], uint32_t timeout_ms);
    bool (*recv)(void *ctx, uint8_t report[64], uint32_t timeout_ms);
} mira_hid_transport_ops_t;

#ifdef __cplusplus
}
#endif
