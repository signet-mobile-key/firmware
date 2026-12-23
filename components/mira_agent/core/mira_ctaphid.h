#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIRA_CTAPHID_REPORT_SIZE 64u
#define MIRA_CTAPHID_BROADCAST_CID 0xFFFFFFFFu
#define MIRA_CTAPHID_CMD_INIT 0x86u
#define MIRA_CTAPHID_CMD_CBOR 0x90u
#define MIRA_CTAPHID_CMD_CONT 0x00u
#define MIRA_CTAPHID_CMD_ERROR 0xBFu
#define MIRA_CTAPHID_CMD_KEEPALIVE 0xBBu
#define MIRA_CTAPHID_MAX_PAYLOAD 7609u

typedef struct {
    uint8_t report[64];
} mira_ctaphid_report_t;

typedef struct {
    uint32_t cid;
    uint8_t cmd;
    size_t total;
    size_t got;
    uint8_t next_seq;
    bool active;
} mira_ctaphid_rx_t;

size_t mira_ctaphid_build_reports(mira_ctaphid_report_t *out, size_t max_reports,
                                  uint32_t cid, uint8_t cmd,
                                  const uint8_t *payload, size_t payload_len);
bool mira_ctaphid_parse_init_response(const uint8_t *payload, size_t payload_len,
                                      const uint8_t nonce[8], uint32_t *assigned_cid);
void mira_ctaphid_rx_reset(mira_ctaphid_rx_t *rx);
/* Feeds one 64-byte report. Accepts init reports for any command with bit 7
 * set (INIT/CBOR/KEEPALIVE/ERROR) and stores it in rx->cmd. Returns 0 when
 * more reports are needed, 1 when a complete message is in payload, and -1 on
 * CID/sequence/command/BCNT/capacity error. Errors automatically reset RX
 * state so a subsequent valid init report starts a new message. */
int mira_ctaphid_rx_feed(mira_ctaphid_rx_t *rx, const uint8_t report[64],
                         uint8_t *payload, size_t payload_cap, size_t *payload_len);

#ifdef __cplusplus
}
#endif
