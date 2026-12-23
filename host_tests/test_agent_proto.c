#include "test_util.h"
#include "signet_agent_proto.h"
#include <stdint.h>
#include <string.h>

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get_u32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void test_parse_sign_frame(void)
{
    const uint8_t key_blob[] = {0x11, 0x22, 0x33};
    const uint8_t data[] = {'h', 'e', 'l', 'l', 'o'};
    uint8_t frame[64];

    put_u32(frame, 1 + 4 + sizeof(key_blob) + 4 + sizeof(data) + 4);
    frame[4] = SIGNET_AGENTC_SIGN_REQUEST;
    size_t pos = 5;
    put_u32(frame + pos, (uint32_t)sizeof(key_blob));
    pos += 4;
    memcpy(frame + pos, key_blob, sizeof(key_blob));
    pos += sizeof(key_blob);
    put_u32(frame + pos, (uint32_t)sizeof(data));
    pos += 4;
    memcpy(frame + pos, data, sizeof(data));
    pos += sizeof(data);
    put_u32(frame + pos, 0x04u);
    pos += 4;

    signet_agent_req_t req;
    memset(&req, 0xaa, sizeof(req));
    TEST_ASSERT(signet_agent_parse_request(frame, pos, &req));
    TEST_ASSERT(req.type == SIGNET_AGENTC_SIGN_REQUEST);
    TEST_ASSERT(req.payload == frame + 5);
    TEST_ASSERT(req.payload_len == pos - 5);

    signet_agent_sign_req_t sign;
    memset(&sign, 0xaa, sizeof(sign));
    TEST_ASSERT(signet_agent_parse_sign_request(&req, &sign));
    TEST_ASSERT(sign.key_blob == req.payload + 4);
    TEST_ASSERT(sign.key_blob_len == sizeof(key_blob));
    TEST_ASSERT(memcmp(sign.key_blob, key_blob, sizeof(key_blob)) == 0);
    TEST_ASSERT(sign.data == req.payload + 4 + sizeof(key_blob) + 4);
    TEST_ASSERT(sign.data_len == sizeof(data));
    TEST_ASSERT(memcmp(sign.data, data, sizeof(data)) == 0);
    TEST_ASSERT(sign.flags == 0x04u);
}

static void test_reject_bad_frames(void)
{
    signet_agent_req_t req;

    /* Length-prefix mismatch: prefix says 3, actual payload is 5 bytes. */
    const uint8_t mismatch[] = {0, 0, 0, 3, 13, 0xaa, 0xbb, 0xcc, 0xdd};
    TEST_ASSERT(!signet_agent_parse_request(mismatch, sizeof(mismatch), &req));

    /* Empty and too-short frames. */
    TEST_ASSERT(!signet_agent_parse_request(NULL, 0, &req));
    TEST_ASSERT(!signet_agent_parse_request(mismatch, 0, &req));
    const uint8_t short_frame[] = {0, 0, 0, 0};
    TEST_ASSERT(!signet_agent_parse_request(short_frame, sizeof(short_frame), &req));
    /* Prefix zero would mean an empty payload with no type byte. */
    const uint8_t zero_payload[] = {0, 0, 0, 0, 13};
    TEST_ASSERT(!signet_agent_parse_request(zero_payload, sizeof(zero_payload), &req));

    /* Truncated inner string in a sign request. */
    const uint8_t truncated[] = {
        0, 0, 0, 3,
        SIGNET_AGENTC_SIGN_REQUEST,
        0, 0,
    };
    TEST_ASSERT(signet_agent_parse_request(truncated, sizeof(truncated), &req));
    signet_agent_sign_req_t sign;
    TEST_ASSERT(!signet_agent_parse_sign_request(&req, &sign));

    /* Frame length 4097 exceeds SIGNET_AGENT_MAX_MESSAGE. */
    uint8_t oversized[SIGNET_AGENT_MAX_MESSAGE + 1];
    memset(oversized, 0, sizeof(oversized));
    put_u32(oversized, (uint32_t)(sizeof(oversized) - 4));
    oversized[4] = SIGNET_AGENTC_REQUEST_IDENTITIES;
    TEST_ASSERT(!signet_agent_parse_request(oversized, sizeof(oversized), &req));
    TEST_ASSERT(sizeof(oversized) == 4097);

    /* Exactly max size is accepted when its prefix matches. */
    uint8_t max_frame[SIGNET_AGENT_MAX_MESSAGE];
    memset(max_frame, 0, sizeof(max_frame));
    put_u32(max_frame, (uint32_t)(sizeof(max_frame) - 4));
    max_frame[4] = SIGNET_AGENTC_REQUEST_IDENTITIES;
    TEST_ASSERT(signet_agent_parse_request(max_frame, sizeof(max_frame), &req));
    TEST_ASSERT(req.type == SIGNET_AGENTC_REQUEST_IDENTITIES);
    TEST_ASSERT(req.payload_len == sizeof(max_frame) - 5);

    /* NULL arguments. */
    TEST_ASSERT(!signet_agent_parse_request(max_frame, sizeof(max_frame), NULL));
    TEST_ASSERT(!signet_agent_parse_request(NULL, sizeof(max_frame), &req));
    TEST_ASSERT(!signet_agent_parse_sign_request(NULL, &sign));
    TEST_ASSERT(!signet_agent_parse_sign_request(&req, NULL));

    /* Wrong request type and trailing bytes in a sign request. */
    const uint8_t identities_req[] = {
        0, 0, 0, 1, SIGNET_AGENTC_REQUEST_IDENTITIES,
    };
    TEST_ASSERT(signet_agent_parse_request(identities_req, sizeof(identities_req), &req));
    TEST_ASSERT(!signet_agent_parse_sign_request(&req, &sign));

    uint8_t trailing[64];
    put_u32(trailing, 1 + 4 + 3 + 4 + 1 + 4 + 1);
    trailing[4] = SIGNET_AGENTC_SIGN_REQUEST;
    put_u32(trailing + 5, 3);
    memcpy(trailing + 9, "key", 3);
    put_u32(trailing + 12, 1);
    trailing[16] = 'd';
    put_u32(trailing + 17, 4);
    trailing[21] = 0xee;
    TEST_ASSERT(signet_agent_parse_request(trailing, 22, &req));
    TEST_ASSERT(!signet_agent_parse_sign_request(&req, &sign));
}

static void test_pubkey_blob(void)
{
    uint8_t pubkey[32];
    for (size_t i = 0; i < sizeof(pubkey); i++)
        pubkey[i] = (uint8_t)i;
    const char application[] = "ssh:";

    uint8_t buf[128];
    size_t n = signet_agent_build_pubkey_blob(buf, sizeof(buf), pubkey, application);
    TEST_ASSERT(n == 74);

    TEST_ASSERT(get_u32(buf) == 26);
    TEST_ASSERT(memcmp(buf + 4, SIGNET_AGENT_SK_ALG, 26) == 0);
    TEST_ASSERT(get_u32(buf + 30) == 32);
    TEST_ASSERT(memcmp(buf + 34, pubkey, 32) == 0);
    TEST_ASSERT(get_u32(buf + 66) == 4);
    TEST_ASSERT(memcmp(buf + 70, application, 4) == 0);

    signet_agent_sk_pubkey_t parsed;
    memset(&parsed, 0xaa, sizeof(parsed));
    TEST_ASSERT(signet_agent_parse_sk_pubkey_blob(buf, n, &parsed));
    TEST_ASSERT(memcmp(parsed.pubkey, pubkey, 32) == 0);
    TEST_ASSERT(parsed.application_len == 4);
    TEST_ASSERT(memcmp(parsed.application, application, 4) == 0);

    /* NULL and insufficient capacity handling. */
    TEST_ASSERT(signet_agent_build_pubkey_blob(NULL, sizeof(buf), pubkey, application) == 0);
    TEST_ASSERT(signet_agent_build_pubkey_blob(buf, sizeof(buf), NULL, application) == 0);
    TEST_ASSERT(signet_agent_build_pubkey_blob(buf, sizeof(buf), pubkey, NULL) == 0);
    TEST_ASSERT(signet_agent_build_pubkey_blob(buf, n - 1, pubkey, application) == 0);

    /* Parser rejects truncated, wrong-algorithm, wrong-key-length, oversized. */
    TEST_ASSERT(!signet_agent_parse_sk_pubkey_blob(NULL, n, &parsed));
    TEST_ASSERT(!signet_agent_parse_sk_pubkey_blob(buf, n, NULL));
    TEST_ASSERT(!signet_agent_parse_sk_pubkey_blob(buf, n - 1, &parsed));
    uint8_t bad_alg[128];
    memcpy(bad_alg, buf, n);
    bad_alg[4] ^= 0xff;
    TEST_ASSERT(!signet_agent_parse_sk_pubkey_blob(bad_alg, n, &parsed));
    uint8_t bad_key_len[128];
    memcpy(bad_key_len, buf, n);
    bad_key_len[33] = 31;
    TEST_ASSERT(!signet_agent_parse_sk_pubkey_blob(bad_key_len, n, &parsed));
    uint8_t extra[128];
    memcpy(extra, buf, n);
    extra[n] = 0;
    TEST_ASSERT(!signet_agent_parse_sk_pubkey_blob(extra, n + 1, &parsed));
    uint8_t huge[SIGNET_AGENT_MAX_MESSAGE + 1];
    memset(huge, 0, sizeof(huge));
    TEST_ASSERT(!signet_agent_parse_sk_pubkey_blob(huge, sizeof(huge), &parsed));
}

static void test_identities_answer(void)
{
    const uint8_t key1[] = {1, 2, 3};
    const uint8_t key2[] = {4, 5, 6, 7, 8};
    const uint8_t *blobs[2] = {key1, key2};
    const size_t lens[2] = {sizeof(key1), sizeof(key2)};
    const char *comments[2] = {"one", "two"};

    uint8_t buf[256];
    size_t n = signet_agent_build_identities_answer(buf, sizeof(buf), blobs, lens, comments, 2);
    /* prefix(4) + type(1) + count(4) + (4+3+4+3) + (4+5+4+3) = 39 */
    TEST_ASSERT(n == 39);
    TEST_ASSERT(get_u32(buf) == 35);
    TEST_ASSERT(buf[4] == SIGNET_AGENT_IDENTITIES_ANSWER);
    TEST_ASSERT(get_u32(buf + 5) == 2);
    size_t pos = 9;
    TEST_ASSERT(get_u32(buf + pos) == 3);
    pos += 4;
    TEST_ASSERT(memcmp(buf + pos, key1, 3) == 0);
    pos += 3;
    TEST_ASSERT(get_u32(buf + pos) == 3);
    pos += 4;
    TEST_ASSERT(memcmp(buf + pos, "one", 3) == 0);
    pos += 3;
    TEST_ASSERT(get_u32(buf + pos) == 5);
    pos += 4;
    TEST_ASSERT(memcmp(buf + pos, key2, 5) == 0);
    pos += 5;
    TEST_ASSERT(get_u32(buf + pos) == 3);
    pos += 4;
    TEST_ASSERT(memcmp(buf + pos, "two", 3) == 0);
    pos += 3;
    TEST_ASSERT(pos == n);

    TEST_ASSERT(signet_agent_build_identities_answer(NULL, sizeof(buf), blobs, lens, comments, 2) == 0);
    TEST_ASSERT(signet_agent_build_identities_answer(buf, sizeof(buf), NULL, lens, comments, 2) == 0);
    TEST_ASSERT(signet_agent_build_identities_answer(buf, sizeof(buf), blobs, NULL, comments, 2) == 0);
    TEST_ASSERT(signet_agent_build_identities_answer(buf, sizeof(buf), blobs, lens, NULL, 2) == 0);
    TEST_ASSERT(signet_agent_build_identities_answer(buf, n - 1, blobs, lens, comments, 2) == 0);
    TEST_ASSERT(signet_agent_build_identities_answer(buf, sizeof(buf), blobs, lens, comments,
                                                  SIGNET_AGENT_MAX_IDENTITIES + 1) == 0);
}

static void test_signature_and_sign_response(void)
{
    uint8_t sig64[64];
    memset(sig64, 0xab, sizeof(sig64));

    uint8_t blob[256];
    size_t n = signet_agent_build_sk_signature_blob(blob, sizeof(blob), sig64, 0x01, 0x01020304u);
    /* alg string (4+26) + sig string (4+64) + flags(1) + counter(4) = 103 */
    TEST_ASSERT(n == 103);
    TEST_ASSERT(get_u32(blob) == 26);
    TEST_ASSERT(memcmp(blob + 4, SIGNET_AGENT_SK_ALG, 26) == 0);
    TEST_ASSERT(get_u32(blob + 30) == 64);
    TEST_ASSERT(memcmp(blob + 34, sig64, 64) == 0);
    TEST_ASSERT(blob[98] == 0x01);
    TEST_ASSERT(blob[99] == 0x01 && blob[100] == 0x02 &&
                blob[101] == 0x03 && blob[102] == 0x04);

    TEST_ASSERT(signet_agent_build_sk_signature_blob(NULL, sizeof(blob), sig64, 1, 1) == 0);
    TEST_ASSERT(signet_agent_build_sk_signature_blob(blob, sizeof(blob), NULL, 1, 1) == 0);
    TEST_ASSERT(signet_agent_build_sk_signature_blob(blob, n - 1, sig64, 1, 1) == 0);

    uint8_t resp[256];
    size_t rn = signet_agent_build_sign_response(resp, sizeof(resp), blob, n);
    /* frame len prefix = type(1) + string header(4) + blob(103) = 108; total 112 */
    TEST_ASSERT(rn == 112);
    TEST_ASSERT(get_u32(resp) == 108);
    TEST_ASSERT(resp[4] == SIGNET_AGENT_SIGN_RESPONSE);
    TEST_ASSERT(get_u32(resp + 5) == 103);
    TEST_ASSERT(memcmp(resp + 9, blob, n) == 0);

    TEST_ASSERT(signet_agent_build_sign_response(NULL, sizeof(resp), blob, n) == 0);
    TEST_ASSERT(signet_agent_build_sign_response(resp, sizeof(resp), NULL, n) == 0);
    TEST_ASSERT(signet_agent_build_sign_response(resp, rn - 1, blob, n) == 0);
}

static void test_failure_response(void)
{
    uint8_t buf[16];
    memset(buf, 0xaa, sizeof(buf));
    size_t n = signet_agent_build_failure(buf, sizeof(buf));
    TEST_ASSERT(n == 5);
    const uint8_t expected[] = {0x00, 0x00, 0x00, 0x01, SIGNET_AGENT_FAILURE};
    TEST_ASSERT(memcmp(buf, expected, sizeof(expected)) == 0);

    TEST_ASSERT(signet_agent_build_failure(NULL, sizeof(buf)) == 0);
    TEST_ASSERT(signet_agent_build_failure(buf, 4) == 0);
    TEST_ASSERT(signet_agent_build_failure(buf, 0) == 0);
}

int main(void)
{
    RUN_TEST(test_parse_sign_frame);
    RUN_TEST(test_reject_bad_frames);
    RUN_TEST(test_pubkey_blob);
    RUN_TEST(test_identities_answer);
    RUN_TEST(test_signature_and_sign_response);
    RUN_TEST(test_failure_response);
    return 0;
}
