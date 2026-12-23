#include "signet_ctaphid.h"

#include <string.h>

#define CTAPHID_INIT_HEADER 7u
#define CTAPHID_CONT_HEADER 5u
#define CTAPHID_INIT_DATA (SIGNET_CTAPHID_REPORT_SIZE - CTAPHID_INIT_HEADER)
#define CTAPHID_CONT_DATA (SIGNET_CTAPHID_REPORT_SIZE - CTAPHID_CONT_HEADER)

static uint16_t read_u16_be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_u32_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void write_u16_be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void write_u32_be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

size_t signet_ctaphid_build_reports(signet_ctaphid_report_t *out, size_t max_reports,
                                  uint32_t cid, uint8_t cmd,
                                  const uint8_t *payload, size_t payload_len)
{
    if (!out || max_reports == 0)
        return 0;
    if (payload_len > SIGNET_CTAPHID_MAX_PAYLOAD)
        return 0;
    if (payload_len > 0 && !payload)
        return 0;

    size_t remaining = payload_len > CTAPHID_INIT_DATA
                           ? payload_len - CTAPHID_INIT_DATA
                           : 0;
    size_t reports_needed = 1 + (remaining + CTAPHID_CONT_DATA - 1) / CTAPHID_CONT_DATA;
    if (reports_needed > max_reports)
        return 0;

    memset(&out[0], 0, sizeof(out[0]));
    write_u32_be(out[0].report, cid);
    out[0].report[4] = (uint8_t)(cmd | 0x80u);
    write_u16_be(out[0].report + 5, (uint16_t)payload_len);

    size_t first = payload_len < CTAPHID_INIT_DATA ? payload_len : CTAPHID_INIT_DATA;
    if (first > 0)
        memcpy(out[0].report + CTAPHID_INIT_HEADER, payload, first);

    size_t pos = first;
    uint8_t seq = 0;
    for (size_t i = 1; i < reports_needed; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        write_u32_be(out[i].report, cid);
        out[i].report[4] = seq++;
        size_t chunk = payload_len - pos;
        if (chunk > CTAPHID_CONT_DATA)
            chunk = CTAPHID_CONT_DATA;
        if (chunk > 0)
            memcpy(out[i].report + CTAPHID_CONT_HEADER, payload + pos, chunk);
        pos += chunk;
    }
    return reports_needed;
}

bool signet_ctaphid_parse_init_response(const uint8_t *payload, size_t payload_len,
                                      const uint8_t nonce[8], uint32_t *assigned_cid)
{
    if (!payload || !nonce || !assigned_cid)
        return false;
    if (payload_len < 8 + 4 + 1)
        return false;
    if (memcmp(payload, nonce, 8) != 0)
        return false;
    uint32_t cid = read_u32_be(payload + 8);
    if (cid == 0 || cid == SIGNET_CTAPHID_BROADCAST_CID)
        return false;
    if (payload[12] < 2)
        return false;

    *assigned_cid = cid;
    return true;
}

void signet_ctaphid_rx_reset(signet_ctaphid_rx_t *rx)
{
    if (!rx)
        return;
    memset(rx, 0, sizeof(*rx));
}

static int ctaphid_rx_fail(signet_ctaphid_rx_t *rx)
{
    signet_ctaphid_rx_reset(rx);
    return -1;
}

int signet_ctaphid_rx_feed(signet_ctaphid_rx_t *rx, const uint8_t report[64],
                         uint8_t *payload, size_t payload_cap, size_t *payload_len)
{
    if (!rx)
        return -1;
    if (payload_len)
        *payload_len = 0;
    if (!report || !payload || !payload_len)
        return ctaphid_rx_fail(rx);

    uint32_t cid = read_u32_be(report);

    if (!rx->active) {
        uint8_t cmd = report[4];
        if ((cmd & 0x80u) == 0)
            return ctaphid_rx_fail(rx);

        size_t total = read_u16_be(report + 5);
        if (total > SIGNET_CTAPHID_MAX_PAYLOAD)
            return ctaphid_rx_fail(rx);
        if (total > payload_cap)
            return ctaphid_rx_fail(rx);

        rx->cid = cid;
        rx->cmd = cmd;
        rx->total = total;
        rx->got = 0;
        rx->next_seq = 0;

        size_t copy = total < CTAPHID_INIT_DATA ? total : CTAPHID_INIT_DATA;
        if (copy > 0)
            memcpy(payload, report + CTAPHID_INIT_HEADER, copy);
        rx->got = copy;

        if (rx->got == rx->total) {
            rx->active = false;
            *payload_len = rx->got;
            return 1;
        }
        rx->active = true;
        return 0;
    }

    if (cid != rx->cid)
        return ctaphid_rx_fail(rx);

    uint8_t seq = report[4];
    if (seq > 127 || seq != rx->next_seq)
        return ctaphid_rx_fail(rx);
    if (rx->got >= rx->total)
        return ctaphid_rx_fail(rx);

    size_t remaining = rx->total - rx->got;
    size_t copy = remaining < CTAPHID_CONT_DATA ? remaining : CTAPHID_CONT_DATA;
    if (copy > 0)
        memcpy(payload + rx->got, report + CTAPHID_CONT_HEADER, copy);
    rx->got += copy;
    rx->next_seq++;

    if (rx->got == rx->total) {
        rx->active = false;
        *payload_len = rx->got;
        return 1;
    }
    return 0;
}
