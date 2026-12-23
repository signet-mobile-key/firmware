#include "test_util.h"
#include "signet_ctaphid.h"
#include <stdint.h>
#include <string.h>

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_u32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void test_build_init_broadcast(void)
{
    const uint8_t nonce[8] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    signet_ctaphid_report_t reports[1];
    memset(reports, 0xaa, sizeof(reports));

    size_t n = signet_ctaphid_build_reports(reports, 1, SIGNET_CTAPHID_BROADCAST_CID,
                                          SIGNET_CTAPHID_CMD_INIT, nonce, sizeof(nonce));
    TEST_ASSERT(n == 1);
    TEST_ASSERT(get_u32(reports[0].report) == SIGNET_CTAPHID_BROADCAST_CID);
    TEST_ASSERT(reports[0].report[4] == 0x86);
    TEST_ASSERT(get_u16(reports[0].report + 5) == 8);
    TEST_ASSERT(memcmp(reports[0].report + 7, nonce, sizeof(nonce)) == 0);
    for (size_t i = 15; i < SIGNET_CTAPHID_REPORT_SIZE; i++)
        TEST_ASSERT(reports[0].report[i] == 0);
}

static void test_build_cbor_fragments(void)
{
    uint8_t payload[120];
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (uint8_t)i;

    signet_ctaphid_report_t out[4];
    memset(out, 0xaa, sizeof(out));
    size_t n = signet_ctaphid_build_reports(out, 4, 0x11223344u,
                                          SIGNET_CTAPHID_CMD_CBOR, payload, 20);
    TEST_ASSERT(n == 1);
    TEST_ASSERT(get_u32(out[0].report) == 0x11223344u);
    TEST_ASSERT(out[0].report[4] == 0x90);
    TEST_ASSERT(get_u16(out[0].report + 5) == 20);
    TEST_ASSERT(memcmp(out[0].report + 7, payload, 20) == 0);
    for (size_t i = 7 + 20; i < SIGNET_CTAPHID_REPORT_SIZE; i++)
        TEST_ASSERT(out[0].report[i] == 0);

    memset(out, 0xaa, sizeof(out));
    n = signet_ctaphid_build_reports(out, 4, 0x11223344u,
                                   SIGNET_CTAPHID_CMD_CBOR, payload, 120);
    TEST_ASSERT(n == 3);

    /* First report: CID, 0x90, BCNT = 120 (0x0078), first 57 payload bytes. */
    TEST_ASSERT(get_u32(out[0].report) == 0x11223344u);
    TEST_ASSERT(out[0].report[4] == 0x90);
    TEST_ASSERT(out[0].report[5] == 0x00 && out[0].report[6] == 0x78);
    TEST_ASSERT(get_u16(out[0].report + 5) == 120);
    TEST_ASSERT(memcmp(out[0].report + 7, payload, 57) == 0);

    /* Continuation 0: sequence 0, 59 bytes. */
    TEST_ASSERT(get_u32(out[1].report) == 0x11223344u);
    TEST_ASSERT(out[1].report[4] == 0x00);
    TEST_ASSERT(memcmp(out[1].report + 5, payload + 57, 59) == 0);

    /* Continuation 1: sequence 1, remaining 4 bytes, zero padded. */
    TEST_ASSERT(get_u32(out[2].report) == 0x11223344u);
    TEST_ASSERT(out[2].report[4] == 0x01);
    TEST_ASSERT(memcmp(out[2].report + 5, payload + 116, 4) == 0);
    for (size_t i = 9; i < SIGNET_CTAPHID_REPORT_SIZE; i++)
        TEST_ASSERT(out[2].report[i] == 0);

    /* Empty payload still yields one init report with BCNT 0. */
    n = signet_ctaphid_build_reports(out, 4, 0x11223344u,
                                   SIGNET_CTAPHID_CMD_CBOR, NULL, 0);
    TEST_ASSERT(n == 1);
    TEST_ASSERT(out[0].report[4] == 0x90);
    TEST_ASSERT(get_u16(out[0].report + 5) == 0);
}

static void test_build_rejects(void)
{
    static uint8_t payload[SIGNET_CTAPHID_MAX_PAYLOAD + 1];
    static signet_ctaphid_report_t out[129];
    signet_ctaphid_report_t small[2];

    TEST_ASSERT(signet_ctaphid_build_reports(out, 129, 1u, SIGNET_CTAPHID_CMD_CBOR,
                                           payload, 7610) == 0);
    TEST_ASSERT(signet_ctaphid_build_reports(out, 129, 1u, SIGNET_CTAPHID_CMD_CBOR,
                                           payload, SIGNET_CTAPHID_MAX_PAYLOAD) == 129);
    TEST_ASSERT(signet_ctaphid_build_reports(small, 2, 1u, SIGNET_CTAPHID_CMD_CBOR,
                                           payload, SIGNET_CTAPHID_MAX_PAYLOAD) == 0);
    TEST_ASSERT(signet_ctaphid_build_reports(small, 2, 1u, SIGNET_CTAPHID_CMD_CBOR,
                                           payload, 61) == 2);
    TEST_ASSERT(signet_ctaphid_build_reports(small, 1, 1u, SIGNET_CTAPHID_CMD_CBOR,
                                           payload, 61) == 0);
    TEST_ASSERT(signet_ctaphid_build_reports(NULL, 2, 1u, SIGNET_CTAPHID_CMD_CBOR,
                                           payload, 4) == 0);
    TEST_ASSERT(signet_ctaphid_build_reports(small, 2, 1u, SIGNET_CTAPHID_CMD_CBOR,
                                           NULL, 4) == 0);
}

static void test_reassemble(void)
{
    uint8_t payload[120];
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (uint8_t)(0x40 + i);

    signet_ctaphid_report_t reports[3];
    size_t n = signet_ctaphid_build_reports(reports, 3, 0x11223344u,
                                          SIGNET_CTAPHID_CMD_CBOR, payload, sizeof(payload));
    TEST_ASSERT(n == 3);

    signet_ctaphid_rx_t rx;
    memset(&rx, 0xaa, sizeof(rx));
    signet_ctaphid_rx_reset(&rx);

    uint8_t got[120];
    size_t got_len = 0xdead;
    memset(got, 0, sizeof(got));

    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, got, sizeof(got),
                                     &got_len) == 0);
    TEST_ASSERT(got_len == 0);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[1].report, got, sizeof(got),
                                     &got_len) == 0);
    TEST_ASSERT(got_len == 0);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[2].report, got, sizeof(got),
                                     &got_len) == 1);
    TEST_ASSERT(got_len == sizeof(payload));
    TEST_ASSERT(memcmp(got, payload, sizeof(payload)) == 0);

    /* Single-report message completes immediately. */
    signet_ctaphid_rx_reset(&rx);
    signet_ctaphid_report_t one[1];
    TEST_ASSERT(signet_ctaphid_build_reports(one, 1, 0x55667788u,
                                           SIGNET_CTAPHID_CMD_CBOR, payload, 12) == 1);
    got_len = 0xdead;
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, one[0].report, got, sizeof(got),
                                     &got_len) == 1);
    TEST_ASSERT(got_len == 12);
    TEST_ASSERT(memcmp(got, payload, 12) == 0);

    /* Wrong CID on continuation is rejected. */
    signet_ctaphid_rx_reset(&rx);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, got, sizeof(got),
                                     &got_len) == 0);
    uint8_t bad_cid[64];
    memcpy(bad_cid, reports[1].report, sizeof(bad_cid));
    bad_cid[3] ^= 0x01;
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, bad_cid, got, sizeof(got), &got_len) == -1);

    /* Wrong sequence is rejected. */
    signet_ctaphid_rx_reset(&rx);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, got, sizeof(got),
                                     &got_len) == 0);
    uint8_t bad_seq[64];
    memcpy(bad_seq, reports[1].report, sizeof(bad_seq));
    bad_seq[4] = 0x01;
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, bad_seq, got, sizeof(got), &got_len) == -1);

    /* Payload capacity smaller than BCNT is rejected. */
    signet_ctaphid_rx_reset(&rx);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, got, sizeof(got) - 1,
                                     &got_len) == -1);

    /* Continuation without an active message is rejected. */
    signet_ctaphid_rx_reset(&rx);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[1].report, got, sizeof(got),
                                     &got_len) == -1);

    /* Wrong command on init packet is rejected. */
    signet_ctaphid_rx_reset(&rx);
    uint8_t bad_cmd[64];
    memcpy(bad_cmd, reports[0].report, sizeof(bad_cmd));
    bad_cmd[4] = 0x00;
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, bad_cmd, got, sizeof(got), &got_len) == -1);

    /* BCNT larger than SIGNET_CTAPHID_MAX_PAYLOAD is rejected. */
    signet_ctaphid_rx_reset(&rx);
    uint8_t bad_bcnt[64];
    memcpy(bad_bcnt, reports[0].report, sizeof(bad_bcnt));
    put_u16(bad_bcnt + 5, (uint16_t)(SIGNET_CTAPHID_MAX_PAYLOAD + 1));
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, bad_bcnt, got, sizeof(got), &got_len) == -1);

    /* NULL arguments are rejected. */
    TEST_ASSERT(signet_ctaphid_rx_feed(NULL, reports[0].report, got, sizeof(got),
                                     &got_len) == -1);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, NULL, got, sizeof(got), &got_len) == -1);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, NULL, sizeof(got),
                                     &got_len) == -1);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, got, sizeof(got),
                                     NULL) == -1);
}

static void test_other_commands(void)
{
    signet_ctaphid_rx_t rx;
    uint8_t got[64];
    size_t got_len = 0;

    /* Single-report KEEPALIVE completes and exposes cmd 0xBB + status byte. */
    signet_ctaphid_rx_reset(&rx);
    const uint8_t status = 0x01;
    signet_ctaphid_report_t keepalive[1];
    TEST_ASSERT(signet_ctaphid_build_reports(keepalive, 1, 0x11223344u,
                                           SIGNET_CTAPHID_CMD_KEEPALIVE,
                                           &status, 1) == 1);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, keepalive[0].report, got, sizeof(got),
                                     &got_len) == 1);
    TEST_ASSERT(rx.cmd == SIGNET_CTAPHID_CMD_KEEPALIVE);
    TEST_ASSERT(got_len == 1 && got[0] == status);
    TEST_ASSERT(!rx.active);

    /* Single-report ERROR completes and exposes cmd 0xBF + error code. */
    signet_ctaphid_rx_reset(&rx);
    const uint8_t err = 0x01;
    signet_ctaphid_report_t error[1];
    TEST_ASSERT(signet_ctaphid_build_reports(error, 1, 0x11223344u,
                                           SIGNET_CTAPHID_CMD_ERROR,
                                           &err, 1) == 1);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, error[0].report, got, sizeof(got),
                                     &got_len) == 1);
    TEST_ASSERT(rx.cmd == SIGNET_CTAPHID_CMD_ERROR);
    TEST_ASSERT(got_len == 1 && got[0] == err);
    TEST_ASSERT(!rx.active);

    /* INIT response completes and exposes cmd 0x86 + payload. */
    signet_ctaphid_rx_reset(&rx);
    uint8_t init_payload[13];
    for (size_t i = 0; i < 8; i++)
        init_payload[i] = (uint8_t)(i + 1);
    put_u32(init_payload + 8, 0x11223344u);
    init_payload[12] = 2;
    signet_ctaphid_report_t init[1];
    TEST_ASSERT(signet_ctaphid_build_reports(init, 1, SIGNET_CTAPHID_BROADCAST_CID,
                                           SIGNET_CTAPHID_CMD_INIT,
                                           init_payload, sizeof(init_payload)) == 1);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, init[0].report, got, sizeof(got),
                                     &got_len) == 1);
    TEST_ASSERT(rx.cmd == SIGNET_CTAPHID_CMD_INIT);
    TEST_ASSERT(got_len == sizeof(init_payload));
    TEST_ASSERT(memcmp(got, init_payload, sizeof(init_payload)) == 0);
    TEST_ASSERT(!rx.active);
}

static void test_error_auto_reset(void)
{
    uint8_t payload[120];
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (uint8_t)(0x80 + i);
    signet_ctaphid_report_t reports[3];
    TEST_ASSERT(signet_ctaphid_build_reports(reports, 3, 0x11223344u,
                                           SIGNET_CTAPHID_CMD_CBOR,
                                           payload, sizeof(payload)) == 3);

    signet_ctaphid_rx_t rx;
    signet_ctaphid_rx_reset(&rx);
    uint8_t got[120];
    size_t got_len = 0;

    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, got, sizeof(got),
                                     &got_len) == 0);
    uint8_t bad_seq[64];
    memcpy(bad_seq, reports[1].report, sizeof(bad_seq));
    bad_seq[4] = 0x05;
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, bad_seq, got, sizeof(got), &got_len) == -1);
    TEST_ASSERT(!rx.active);

    /* A fresh valid init/message works immediately without an explicit reset. */
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, got, sizeof(got),
                                     &got_len) == 0);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[1].report, got, sizeof(got),
                                     &got_len) == 0);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[2].report, got, sizeof(got),
                                     &got_len) == 1);
    TEST_ASSERT(got_len == sizeof(payload));
    TEST_ASSERT(memcmp(got, payload, sizeof(payload)) == 0);

    /* A command byte without bit 7 set is rejected and leaves state clean. */
    uint8_t bad_cmd[64];
    memcpy(bad_cmd, reports[0].report, sizeof(bad_cmd));
    bad_cmd[4] = 0x00;
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, bad_cmd, got, sizeof(got), &got_len) == -1);
    TEST_ASSERT(!rx.active);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[0].report, got, sizeof(got),
                                     &got_len) == 0);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[1].report, got, sizeof(got),
                                     &got_len) == 0);
    TEST_ASSERT(signet_ctaphid_rx_feed(&rx, reports[2].report, got, sizeof(got),
                                     &got_len) == 1);
    TEST_ASSERT(got_len == sizeof(payload));
    TEST_ASSERT(memcmp(got, payload, sizeof(payload)) == 0);
}

static void test_parse_init_response(void)
{
    const uint8_t nonce[8] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    uint8_t payload[13];
    memcpy(payload, nonce, sizeof(nonce));
    put_u32(payload + 8, 0x11223344u);
    payload[12] = 2;

    uint32_t cid = 0;
    TEST_ASSERT(signet_ctaphid_parse_init_response(payload, sizeof(payload), nonce, &cid));
    TEST_ASSERT(cid == 0x11223344u);

    /* Optional trailing device fields are accepted. */
    uint8_t with_fields[20];
    memcpy(with_fields, payload, sizeof(payload));
    memset(with_fields + sizeof(payload), 0x5a, sizeof(with_fields) - sizeof(payload));
    cid = 0;
    TEST_ASSERT(signet_ctaphid_parse_init_response(with_fields, sizeof(with_fields),
                                                 nonce, &cid));
    TEST_ASSERT(cid == 0x11223344u);

    /* Wrong nonce. */
    uint8_t bad_nonce[8];
    memcpy(bad_nonce, nonce, sizeof(nonce));
    bad_nonce[0] ^= 0x01;
    TEST_ASSERT(!signet_ctaphid_parse_init_response(payload, sizeof(payload),
                                                  bad_nonce, &cid));

    /* Version 1 is rejected; version 3 is accepted. */
    uint8_t version1[13];
    memcpy(version1, payload, sizeof(payload));
    version1[12] = 1;
    TEST_ASSERT(!signet_ctaphid_parse_init_response(version1, sizeof(version1),
                                                  nonce, &cid));
    version1[12] = 3;
    TEST_ASSERT(signet_ctaphid_parse_init_response(version1, sizeof(version1),
                                                 nonce, &cid));

    /* Assigned CID zero or broadcast is rejected. */
    uint8_t cid0[13];
    memcpy(cid0, payload, sizeof(payload));
    put_u32(cid0 + 8, 0);
    TEST_ASSERT(!signet_ctaphid_parse_init_response(cid0, sizeof(cid0), nonce, &cid));

    uint8_t cid_broadcast[13];
    memcpy(cid_broadcast, payload, sizeof(payload));
    put_u32(cid_broadcast + 8, SIGNET_CTAPHID_BROADCAST_CID);
    TEST_ASSERT(!signet_ctaphid_parse_init_response(cid_broadcast, sizeof(cid_broadcast),
                                                  nonce, &cid));

    /* Truncated and NULL arguments. */
    TEST_ASSERT(!signet_ctaphid_parse_init_response(payload, sizeof(payload) - 1,
                                                  nonce, &cid));
    TEST_ASSERT(!signet_ctaphid_parse_init_response(NULL, sizeof(payload), nonce, &cid));
    TEST_ASSERT(!signet_ctaphid_parse_init_response(payload, sizeof(payload), NULL, &cid));
    TEST_ASSERT(!signet_ctaphid_parse_init_response(payload, sizeof(payload), nonce, NULL));
}

int main(void)
{
    RUN_TEST(test_build_init_broadcast);
    RUN_TEST(test_build_cbor_fragments);
    RUN_TEST(test_build_rejects);
    RUN_TEST(test_reassemble);
    RUN_TEST(test_other_commands);
    RUN_TEST(test_error_auto_reset);
    RUN_TEST(test_parse_init_response);
    return 0;
}
