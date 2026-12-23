#include "test_util.h"

#include "signet_agent_proto.h"
#include "signet_agent_session.h"
#include "signet_cbor.h"
#include "signet_ctap2.h"
#include "signet_ctaphid.h"

#include <stdint.h>
#include <string.h>

#define FAKE_MAX_REPORTS 64
#define FAKE_MAX_REQUESTS 16
#define FAKE_MAX_PAYLOAD 1024

typedef struct {
    uint32_t cid;
    uint8_t cmd;
    uint8_t payload[FAKE_MAX_PAYLOAD];
    size_t len;
} fake_req_t;

typedef struct {
    fake_req_t reqs[FAKE_MAX_REQUESTS];
    size_t req_count;

    uint32_t tx_cid;
    uint8_t tx_cmd;
    size_t tx_total;
    size_t tx_got;
    bool tx_active;
    uint8_t tx_payload[FAKE_MAX_PAYLOAD];

    signet_ctaphid_report_t rx_reports[FAKE_MAX_REPORTS];
    size_t rx_count;
    size_t rx_pos;

    uint32_t send_timeouts[FAKE_MAX_REPORTS];
    size_t send_calls;
    uint32_t recv_timeouts[FAKE_MAX_REPORTS];
    size_t recv_calls;

    size_t fail_send_at_call;
    size_t fail_recv_at_call;
} fake_transport_t;

typedef struct {
    signet_agent_phase_t phases[16];
    size_t count;
} phase_log_t;

static uint32_t g_sha_calls;
static uint8_t g_sha_input[512];
static size_t g_sha_input_len;
static bool g_sha_fail;

static uint32_t read_u32_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static uint16_t read_u16_be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void write_u32_be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void expected_sha(const uint8_t *data, size_t len, uint8_t out[32])
{
    memset(out, 0xA5, 32);
    for (size_t i = 0; i < len; i++) {
        out[i % 32] ^= data[i];
    }
    out[0] ^= (uint8_t)len;
}

static void reset_sha(void)
{
    g_sha_calls = 0;
    memset(g_sha_input, 0, sizeof(g_sha_input));
    g_sha_input_len = 0;
    g_sha_fail = false;
}

static bool fake_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    g_sha_calls++;
    g_sha_input_len = len;
    if (len <= sizeof(g_sha_input) && data != NULL) {
        memcpy(g_sha_input, data, len);
    }
    if (g_sha_fail) {
        return false;
    }
    expected_sha(data, len, out);
    return true;
}

static void record_phase(void *ctx, signet_agent_phase_t phase)
{
    phase_log_t *log = ctx;
    TEST_ASSERT(log->count < 16);
    log->phases[log->count++] = phase;
}

static bool phases_contain(const phase_log_t *log, signet_agent_phase_t phase)
{
    for (size_t i = 0; i < log->count; i++) {
        if (log->phases[i] == phase) {
            return true;
        }
    }
    return false;
}

static bool fake_send(void *ctx, const uint8_t report[64], uint32_t timeout_ms)
{
    fake_transport_t *f = ctx;
    f->send_calls++;
    if (f->send_calls <= FAKE_MAX_REPORTS) {
        f->send_timeouts[f->send_calls - 1] = timeout_ms;
    }
    if (f->fail_send_at_call != 0 && f->send_calls == f->fail_send_at_call) {
        return false;
    }

    uint32_t cid = read_u32_be(report);
    uint8_t cmd = report[4];
    if ((cmd & 0x80u) != 0) {
        f->tx_cid = cid;
        f->tx_cmd = cmd;
        f->tx_total = read_u16_be(report + 5);
        f->tx_got = 0;
        f->tx_active = true;
        if (f->tx_total > FAKE_MAX_PAYLOAD) {
            return false;
        }
        size_t copy = f->tx_total < 57 ? f->tx_total : 57;
        if (copy > 0) {
            memcpy(f->tx_payload, report + 7, copy);
        }
        f->tx_got = copy;
    } else {
        if (!f->tx_active || cid != f->tx_cid) {
            return false;
        }
        size_t remaining = f->tx_total - f->tx_got;
        size_t copy = remaining < 59 ? remaining : 59;
        if (copy > 0) {
            memcpy(f->tx_payload + f->tx_got, report + 5, copy);
        }
        f->tx_got += copy;
    }

    if (f->tx_got == f->tx_total) {
        TEST_ASSERT(f->req_count < FAKE_MAX_REQUESTS);
        fake_req_t *r = &f->reqs[f->req_count++];
        r->cid = f->tx_cid;
        r->cmd = f->tx_cmd;
        r->len = f->tx_total;
        if (f->tx_total > 0) {
            memcpy(r->payload, f->tx_payload, f->tx_total);
        }
        f->tx_active = false;
    }
    return true;
}

static bool fake_recv(void *ctx, uint8_t report[64], uint32_t timeout_ms)
{
    fake_transport_t *f = ctx;
    f->recv_calls++;
    if (f->recv_calls <= FAKE_MAX_REPORTS) {
        f->recv_timeouts[f->recv_calls - 1] = timeout_ms;
    }
    if (f->fail_recv_at_call != 0 && f->recv_calls == f->fail_recv_at_call) {
        return false;
    }
    if (f->rx_pos >= f->rx_count) {
        return false;
    }
    memcpy(report, f->rx_reports[f->rx_pos++].report, 64);
    return true;
}

static const signet_hid_transport_ops_t kFakeOps = {
    .send = fake_send,
    .recv = fake_recv,
};

static void fake_reset(fake_transport_t *f)
{
    memset(f, 0, sizeof(*f));
}

static void fake_push_reply(fake_transport_t *f, uint32_t cid, uint8_t cmd,
                            const uint8_t *payload, size_t len)
{
    signet_ctaphid_report_t tmp[32];
    size_t n = signet_ctaphid_build_reports(tmp, 32, cid, cmd, payload, len);
    TEST_ASSERT(n > 0);
    TEST_ASSERT(f->rx_count + n <= FAKE_MAX_REPORTS);
    for (size_t i = 0; i < n; i++) {
        f->rx_reports[f->rx_count++] = tmp[i];
    }
}

static void fake_push_init_reply(fake_transport_t *f, uint32_t nonce_counter,
                                 uint32_t assigned_cid)
{
    uint8_t payload[13];
    memset(payload, 0, sizeof(payload));
    payload[4] = (uint8_t)(nonce_counter >> 24);
    payload[5] = (uint8_t)(nonce_counter >> 16);
    payload[6] = (uint8_t)(nonce_counter >> 8);
    payload[7] = (uint8_t)nonce_counter;
    write_u32_be(payload + 8, assigned_cid);
    payload[12] = 2;
    fake_push_reply(f, SIGNET_CTAPHID_BROADCAST_CID, SIGNET_CTAPHID_CMD_INIT,
                    payload, sizeof(payload));
}

static void put_raw(signet_cbor_writer_t *w, const uint8_t *p, size_t n)
{
    if (w->err || w->len + n > w->cap) {
        w->err = true;
        return;
    }
    memcpy(w->buf + w->len, p, n);
    w->len += n;
}

static void put_signed(signet_cbor_writer_t *w, int64_t value)
{
    if (value >= 0) {
        signet_cbor_put_uint(w, (uint64_t)value);
        return;
    }
    uint64_t n = (uint64_t)(-1 - value);
    if (n <= 23) {
        uint8_t b = (uint8_t)(0x20u | n);
        put_raw(w, &b, 1);
    } else {
        w->err = true;
    }
}

static size_t build_metadata_response(uint8_t *buf, size_t cap,
                                      uint32_t existing_rks,
                                      uint32_t max_remaining)
{
    buf[0] = SIGNET_CTAP2_OK;
    signet_cbor_writer_t w;
    signet_cbor_writer_init(&w, buf + 1, cap - 1);
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "existingRKs"));
    TEST_ASSERT(signet_cbor_put_uint(&w, existing_rks));
    TEST_ASSERT(signet_cbor_put_text(&w, "maxRemainingRKs"));
    TEST_ASSERT(signet_cbor_put_uint(&w, max_remaining));
    TEST_ASSERT(!w.err);
    return 1 + w.len;
}

static size_t build_enumerate_entry(uint8_t *buf, size_t cap,
                                    const uint8_t pubkey[32],
                                    const uint8_t *cred_id, size_t cred_len,
                                    const char *rp_id)
{
    buf[0] = SIGNET_CTAP2_OK;
    signet_cbor_writer_t w;
    signet_cbor_writer_init(&w, buf + 1, cap - 1);
    TEST_ASSERT(signet_cbor_put_map(&w, 4));

    TEST_ASSERT(signet_cbor_put_text(&w, "credential"));
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "type"));
    TEST_ASSERT(signet_cbor_put_text(&w, "public-key"));
    TEST_ASSERT(signet_cbor_put_text(&w, "id"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, cred_id, cred_len));

    TEST_ASSERT(signet_cbor_put_text(&w, "rp"));
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "id"));
    TEST_ASSERT(signet_cbor_put_text(&w, rp_id));

    TEST_ASSERT(signet_cbor_put_text(&w, "user"));
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "id"));
    const uint8_t uid[] = {9};
    TEST_ASSERT(signet_cbor_put_bytes(&w, uid, sizeof(uid)));

    TEST_ASSERT(signet_cbor_put_text(&w, "publicKey"));
    TEST_ASSERT(signet_cbor_put_map(&w, 4));
    put_signed(&w, 1);
    put_signed(&w, 1);
    put_signed(&w, 3);
    put_signed(&w, -8);
    put_signed(&w, -1);
    put_signed(&w, 6);
    put_signed(&w, -2);
    TEST_ASSERT(signet_cbor_put_bytes(&w, pubkey, 32));
    TEST_ASSERT(!w.err);
    return 1 + w.len;
}

static size_t build_assertion_response(uint8_t *buf, size_t cap,
                                       const uint8_t sig[64], uint8_t flags,
                                       uint32_t sign_count)
{
    buf[0] = SIGNET_CTAP2_OK;
    signet_cbor_writer_t w;
    signet_cbor_writer_init(&w, buf + 1, cap - 1);
    TEST_ASSERT(signet_cbor_put_map(&w, 2));

    uint8_t auth[37];
    memset(auth, 0x11, sizeof(auth));
    auth[32] = flags;
    auth[33] = (uint8_t)(sign_count >> 24);
    auth[34] = (uint8_t)(sign_count >> 16);
    auth[35] = (uint8_t)(sign_count >> 8);
    auth[36] = (uint8_t)sign_count;
    TEST_ASSERT(signet_cbor_put_text(&w, "authData"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, auth, sizeof(auth)));
    TEST_ASSERT(signet_cbor_put_text(&w, "signature"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, sig, 64));
    TEST_ASSERT(!w.err);
    return 1 + w.len;
}

static void push_metadata(fake_transport_t *f, uint32_t cid,
                          uint32_t existing_rks)
{
    uint8_t buf[128];
    size_t n = build_metadata_response(buf, sizeof(buf), existing_rks, 9);
    fake_push_reply(f, cid, SIGNET_CTAPHID_CMD_CBOR, buf, n);
}

static void push_enumerate_begin_ok(fake_transport_t *f, uint32_t cid)
{
    uint8_t ok[1] = {SIGNET_CTAP2_OK};
    fake_push_reply(f, cid, SIGNET_CTAPHID_CMD_CBOR, ok, sizeof(ok));
}

static void push_enumerate_entry(fake_transport_t *f, uint32_t cid,
                                 const uint8_t pubkey[32],
                                 const uint8_t *cred_id, size_t cred_len,
                                 const char *rp_id)
{
    uint8_t buf[256];
    size_t n = build_enumerate_entry(buf, sizeof(buf), pubkey, cred_id,
                                     cred_len, rp_id);
    fake_push_reply(f, cid, SIGNET_CTAPHID_CMD_CBOR, buf, n);
}

static void push_enumerate_end(fake_transport_t *f, uint32_t cid)
{
    uint8_t end[1] = {SIGNET_CTAP2_ERR_NO_CREDENTIALS};
    fake_push_reply(f, cid, SIGNET_CTAPHID_CMD_CBOR, end, sizeof(end));
}

static void push_one_resident_enumeration(fake_transport_t *f, uint32_t cid,
                                          const uint8_t pubkey[32],
                                          const uint8_t *cred_id,
                                          size_t cred_len)
{
    push_metadata(f, cid, 1);
    push_enumerate_begin_ok(f, cid);
    push_enumerate_entry(f, cid, pubkey, cred_id, cred_len, "ssh:");
    push_enumerate_end(f, cid);
}

static size_t build_identities_request(uint8_t *out)
{
    uint8_t frame[5] = {0, 0, 0, 1, SIGNET_AGENTC_REQUEST_IDENTITIES};
    memcpy(out, frame, sizeof(frame));
    return sizeof(frame);
}

static size_t build_sign_request(uint8_t *out, size_t cap,
                                 const uint8_t pubkey[32],
                                 const char *application,
                                 const uint8_t *data, size_t data_len,
                                 uint32_t flags)
{
    uint8_t key_blob[256];
    size_t key_blob_len = signet_agent_build_pubkey_blob(key_blob,
                                                       sizeof(key_blob),
                                                       pubkey, application);
    TEST_ASSERT(key_blob_len > 0);
    size_t payload_len = 1 + 4 + key_blob_len + 4 + data_len + 4;
    TEST_ASSERT(4 + payload_len <= cap);
    TEST_ASSERT(payload_len <= SIGNET_AGENT_MAX_MESSAGE);
    write_u32_be(out, (uint32_t)payload_len);
    out[4] = SIGNET_AGENTC_SIGN_REQUEST;
    size_t pos = 5;
    write_u32_be(out + pos, (uint32_t)key_blob_len);
    pos += 4;
    memcpy(out + pos, key_blob, key_blob_len);
    pos += key_blob_len;
    write_u32_be(out + pos, (uint32_t)data_len);
    pos += 4;
    if (data_len > 0) {
        memcpy(out + pos, data, data_len);
        pos += data_len;
    }
    write_u32_be(out + pos, flags);
    pos += 4;
    return pos;
}

static bool read_string(const uint8_t *buf, size_t len, size_t *pos,
                        const uint8_t **out, size_t *out_len)
{
    if (*pos > len || len - *pos < 4) {
        return false;
    }
    uint32_t n = read_u32_be(buf + *pos);
    if ((size_t)n > len - *pos - 4) {
        return false;
    }
    *out = buf + *pos + 4;
    *out_len = (size_t)n;
    *pos += 4 + (size_t)n;
    return true;
}

static void check_identities_response_one(const uint8_t *resp, size_t resp_len,
                                          const uint8_t expected_pubkey[32])
{
    TEST_ASSERT(resp_len >= 5);
    TEST_ASSERT(read_u32_be(resp) == resp_len - 4);
    TEST_ASSERT(resp[4] == SIGNET_AGENT_IDENTITIES_ANSWER);
    TEST_ASSERT(read_u32_be(resp + 5) == 1);

    size_t pos = 9;
    const uint8_t *blob = NULL;
    size_t blob_len = 0;
    const uint8_t *comment = NULL;
    size_t comment_len = 0;
    TEST_ASSERT(read_string(resp, resp_len, &pos, &blob, &blob_len));
    TEST_ASSERT(read_string(resp, resp_len, &pos, &comment, &comment_len));
    TEST_ASSERT(pos == resp_len);
    TEST_ASSERT(comment_len == strlen("signet-yubikey") &&
                memcmp(comment, "signet-yubikey", comment_len) == 0);

    signet_agent_sk_pubkey_t key;
    TEST_ASSERT(signet_agent_parse_sk_pubkey_blob(blob, blob_len, &key));
    TEST_ASSERT(memcmp(key.pubkey, expected_pubkey, 32) == 0);
    TEST_ASSERT(key.application_len == strlen("ssh:") &&
                memcmp(key.application, "ssh:", strlen("ssh:")) == 0);
}

static void check_identities_response_zero(const uint8_t *resp, size_t resp_len)
{
    TEST_ASSERT(resp_len == 9);
    TEST_ASSERT(read_u32_be(resp) == resp_len - 4);
    TEST_ASSERT(resp[4] == SIGNET_AGENT_IDENTITIES_ANSWER);
    TEST_ASSERT(read_u32_be(resp + 5) == 0);
}

static void check_sign_response(const uint8_t *resp, size_t resp_len,
                                const uint8_t expected_sig[64],
                                uint8_t expected_flags, uint32_t expected_count)
{
    TEST_ASSERT(resp_len >= 9);
    TEST_ASSERT(read_u32_be(resp) == resp_len - 4);
    TEST_ASSERT(resp[4] == SIGNET_AGENT_SIGN_RESPONSE);
    size_t outer_len = read_u32_be(resp + 5);
    TEST_ASSERT(outer_len == resp_len - 9);

    size_t pos = 9;
    const uint8_t *alg = NULL;
    size_t alg_len = 0;
    const uint8_t *sig = NULL;
    size_t sig_len = 0;
    TEST_ASSERT(read_string(resp, resp_len, &pos, &alg, &alg_len));
    const char expected_alg[] = SIGNET_AGENT_SK_ALG;
    TEST_ASSERT(alg_len == sizeof(expected_alg) - 1 &&
                memcmp(alg, expected_alg, alg_len) == 0);
    TEST_ASSERT(read_string(resp, resp_len, &pos, &sig, &sig_len));
    TEST_ASSERT(sig_len == 64 && memcmp(sig, expected_sig, 64) == 0);
    TEST_ASSERT(pos + 5 == resp_len);
    TEST_ASSERT(resp[pos] == expected_flags);
    TEST_ASSERT(read_u32_be(resp + pos + 1) == expected_count);
}

static bool response_is_failure(const uint8_t *resp, size_t resp_len)
{
    TEST_ASSERT(resp_len >= 5);
    TEST_ASSERT(read_u32_be(resp) == resp_len - 4);
    TEST_ASSERT(resp_len == 5);
    return resp[4] == SIGNET_AGENT_FAILURE;
}

static const fake_req_t *find_request_with_command(const fake_transport_t *f,
                                                   uint8_t cbor_command)
{
    for (size_t i = 0; i < f->req_count; i++) {
        const fake_req_t *r = &f->reqs[i];
        if (r->cmd == SIGNET_CTAPHID_CMD_CBOR && r->len >= 1 &&
            r->payload[0] == cbor_command) {
            return r;
        }
    }
    return NULL;
}

static size_t count_requests_with_command(const fake_transport_t *f,
                                          uint8_t cmd)
{
    size_t count = 0;
    for (size_t i = 0; i < f->req_count; i++) {
        const fake_req_t *r = &f->reqs[i];
        if (r->cmd == cmd) {
            count++;
        }
    }
    return count;
}

static size_t count_cbor_requests(const fake_transport_t *f,
                                  uint8_t cbor_command)
{
    size_t count = 0;
    for (size_t i = 0; i < f->req_count; i++) {
        const fake_req_t *r = &f->reqs[i];
        if (r->cmd == SIGNET_CTAPHID_CMD_CBOR && r->len >= 1 &&
            r->payload[0] == cbor_command) {
            count++;
        }
    }
    return count;
}

static bool text_eq(const char *text, size_t len, const char *expected);

static const fake_req_t *find_cred_mgmt_subcommand(const fake_transport_t *f,
                                                   uint64_t expected_sub)
{
    for (size_t i = 0; i < f->req_count; i++) {
        const fake_req_t *r = &f->reqs[i];
        if (r->cmd != SIGNET_CTAPHID_CMD_CBOR || r->len < 2 ||
            r->payload[0] != SIGNET_CTAP2_CMD_CRED_MGMT) {
            continue;
        }
        signet_cbor_reader_t reader;
        signet_cbor_reader_init(&reader, r->payload + 1, r->len - 1);
        size_t map_len = 0;
        if (!signet_cbor_read_map_len(&reader, &map_len)) {
            continue;
        }
        for (size_t j = 0; j < map_len; j++) {
            const char *key = NULL;
            size_t klen = 0;
            if (!signet_cbor_read_text(&reader, &key, &klen)) {
                break;
            }
            if (text_eq(key, klen, "subCommand")) {
                uint64_t sub = 0;
                if (signet_cbor_read_uint(&reader, &sub) &&
                    sub == expected_sub) {
                    return r;
                }
            } else if (!signet_cbor_skip(&reader)) {
                break;
            }
        }
    }
    return NULL;
}

static bool text_eq(const char *text, size_t len, const char *expected)
{
    size_t elen = strlen(expected);
    return len == elen && memcmp(text, expected, len) == 0;
}

static void check_enumerate_begin_request(const fake_req_t *r,
                                          const uint8_t expected_hash[32])
{
    TEST_ASSERT(r != NULL);
    TEST_ASSERT(r->cmd == SIGNET_CTAPHID_CMD_CBOR);
    TEST_ASSERT(r->payload[0] == SIGNET_CTAP2_CMD_CRED_MGMT);
    signet_cbor_reader_t reader;
    signet_cbor_reader_init(&reader, r->payload + 1, r->len - 1);
    size_t map_len = 0;
    TEST_ASSERT(signet_cbor_read_map_len(&reader, &map_len) && map_len == 2);
    bool seen_sub = false;
    bool seen_hash = false;
    for (size_t i = 0; i < map_len; i++) {
        const char *key = NULL;
        size_t klen = 0;
        TEST_ASSERT(signet_cbor_read_text(&reader, &key, &klen));
        if (text_eq(key, klen, "subCommand")) {
            uint64_t sub = 0;
            TEST_ASSERT(signet_cbor_read_uint(&reader, &sub));
            TEST_ASSERT(sub == SIGNET_CTAP2_CM_ENUMERATE_RKS_BEGIN);
            seen_sub = true;
        } else if (text_eq(key, klen, "subCommandParams")) {
            size_t pcount = 0;
            TEST_ASSERT(signet_cbor_read_map_len(&reader, &pcount) && pcount == 1);
            const char *pk = NULL;
            size_t pklen = 0;
            TEST_ASSERT(signet_cbor_read_text(&reader, &pk, &pklen));
            TEST_ASSERT(text_eq(pk, pklen, "rpIdHash"));
            const uint8_t *hash = NULL;
            size_t hlen = 0;
            TEST_ASSERT(signet_cbor_read_bytes(&reader, &hash, &hlen));
            TEST_ASSERT(hlen == 32 && memcmp(hash, expected_hash, 32) == 0);
            seen_hash = true;
        } else {
            TEST_ASSERT(false);
        }
    }
    TEST_ASSERT(seen_sub && seen_hash);
    TEST_ASSERT(reader.pos == reader.len);
}

static void check_get_assertion_request(const fake_req_t *r,
                                        const uint8_t expected_hash[32],
                                        const uint8_t *cred, size_t cred_len)
{
    TEST_ASSERT(r != NULL);
    TEST_ASSERT(r->cmd == SIGNET_CTAPHID_CMD_CBOR);
    TEST_ASSERT(r->payload[0] == SIGNET_CTAP2_CMD_GET_ASSERTION);
    signet_cbor_reader_t reader;
    signet_cbor_reader_init(&reader, r->payload + 1, r->len - 1);
    size_t map_len = 0;
    TEST_ASSERT(signet_cbor_read_map_len(&reader, &map_len) && map_len == 4);
    bool seen_rp = false;
    bool seen_hash = false;
    bool seen_cred = false;
    bool seen_up = false;
    for (size_t i = 0; i < map_len; i++) {
        const char *key = NULL;
        size_t klen = 0;
        TEST_ASSERT(signet_cbor_read_text(&reader, &key, &klen));
        if (text_eq(key, klen, "rpId")) {
            const char *rp = NULL;
            size_t rplen = 0;
            TEST_ASSERT(signet_cbor_read_text(&reader, &rp, &rplen));
            TEST_ASSERT(text_eq(rp, rplen, "ssh:"));
            seen_rp = true;
        } else if (text_eq(key, klen, "clientDataHash")) {
            const uint8_t *hash = NULL;
            size_t hlen = 0;
            TEST_ASSERT(signet_cbor_read_bytes(&reader, &hash, &hlen));
            TEST_ASSERT(hlen == 32 && memcmp(hash, expected_hash, 32) == 0);
            seen_hash = true;
        } else if (text_eq(key, klen, "allowList")) {
            size_t alen = 0;
            TEST_ASSERT(signet_cbor_read_array_len(&reader, &alen) && alen == 1);
            size_t ccount = 0;
            TEST_ASSERT(signet_cbor_read_map_len(&reader, &ccount) && ccount == 2);
            bool seen_id = false;
            for (size_t j = 0; j < ccount; j++) {
                const char *ck = NULL;
                size_t cklen = 0;
                TEST_ASSERT(signet_cbor_read_text(&reader, &ck, &cklen));
                if (text_eq(ck, cklen, "id")) {
                    const uint8_t *id = NULL;
                    size_t idlen = 0;
                    TEST_ASSERT(signet_cbor_read_bytes(&reader, &id, &idlen));
                    TEST_ASSERT(idlen == cred_len &&
                                memcmp(id, cred, cred_len) == 0);
                    seen_id = true;
                } else if (text_eq(ck, cklen, "type")) {
                    const char *type = NULL;
                    size_t tlen = 0;
                    TEST_ASSERT(signet_cbor_read_text(&reader, &type, &tlen));
                    TEST_ASSERT(text_eq(type, tlen, "public-key"));
                } else {
                    TEST_ASSERT(false);
                }
            }
            TEST_ASSERT(seen_id);
            seen_cred = true;
        } else if (text_eq(key, klen, "options")) {
            size_t ocount = 0;
            TEST_ASSERT(signet_cbor_read_map_len(&reader, &ocount) && ocount == 1);
            const char *ok = NULL;
            size_t oklen = 0;
            TEST_ASSERT(signet_cbor_read_text(&reader, &ok, &oklen));
            TEST_ASSERT(text_eq(ok, oklen, "up"));
            bool up = false;
            TEST_ASSERT(signet_cbor_read_bool(&reader, &up) && up);
            seen_up = true;
        } else {
            TEST_ASSERT(false);
        }
    }
    TEST_ASSERT(seen_rp && seen_hash && seen_cred && seen_up);
    TEST_ASSERT(reader.pos == reader.len);
}

static bool any_recv_timeout(const fake_transport_t *f, uint32_t timeout_ms)
{
    for (size_t i = 0; i < f->recv_calls && i < FAKE_MAX_REPORTS; i++) {
        if (f->recv_timeouts[i] == timeout_ms) {
            return true;
        }
    }
    return false;
}

static bool any_send_timeout(const fake_transport_t *f, uint32_t timeout_ms)
{
    for (size_t i = 0; i < f->send_calls && i < FAKE_MAX_REPORTS; i++) {
        if (f->send_timeouts[i] == timeout_ms) {
            return true;
        }
    }
    return false;
}

static void init_session(signet_agent_session_t *s, fake_transport_t *f,
                         phase_log_t *log, uint32_t nonce_counter)
{
    fake_reset(f);
    memset(log, 0, sizeof(*log));
    reset_sha();
    signet_agent_session_init(s, &kFakeOps, f, fake_sha256, record_phase, log);
    s->nonce_counter = nonce_counter;
}

static void test_identities_returns_one_identity(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    const uint32_t nonce = 0x01020304u;
    const uint32_t cid = 0x11223344u;
    const uint8_t pubkey[32] = {0xAB};
    const uint8_t cred[] = {1, 2, 3};

    init_session(&session, &fake, &log, nonce);
    fake_push_init_reply(&fake, nonce, cid);
    push_one_resident_enumeration(&fake, cid, pubkey, cred, sizeof(cred));

    uint8_t req[64];
    size_t req_len = build_identities_request(req);
    uint8_t resp[512];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    check_identities_response_one(resp, resp_len, pubkey);

    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_KEY));
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_ERROR));
    TEST_ASSERT(log.count > 0);
    TEST_ASSERT(log.phases[log.count - 1] == SIGNET_AGENT_PHASE_IDLE);

    TEST_ASSERT(fake.req_count >= 4);
    const fake_req_t *init = &fake.reqs[0];
    TEST_ASSERT(init->cid == SIGNET_CTAPHID_BROADCAST_CID);
    TEST_ASSERT(init->cmd == SIGNET_CTAPHID_CMD_INIT);
    TEST_ASSERT(init->len == 8);
    uint8_t expected_nonce[8] = {0, 0, 0, 0, 0x01, 0x02, 0x03, 0x04};
    TEST_ASSERT(memcmp(init->payload, expected_nonce, 8) == 0);

    TEST_ASSERT(fake.reqs[1].cid == cid);
    TEST_ASSERT(fake.reqs[1].cmd == SIGNET_CTAPHID_CMD_CBOR);
    TEST_ASSERT(fake.reqs[1].payload[0] == SIGNET_CTAP2_CMD_CRED_MGMT);

    uint8_t expected_rp_hash[32];
    expected_sha((const uint8_t *)"ssh:", 4, expected_rp_hash);
    const fake_req_t *begin = find_cred_mgmt_subcommand(
        &fake, SIGNET_CTAP2_CM_ENUMERATE_RKS_BEGIN);
    check_enumerate_begin_request(begin, expected_rp_hash);

    TEST_ASSERT(any_send_timeout(&fake, 1000));
    TEST_ASSERT(any_recv_timeout(&fake, 1000));
    TEST_ASSERT(!any_recv_timeout(&fake, SIGNET_AGENT_TOUCH_TIMEOUT_MS));
}

static void test_identities_zero_residents(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    const uint32_t nonce = 7;
    const uint32_t cid = 0x55667788u;

    init_session(&session, &fake, &log, nonce);
    fake_push_init_reply(&fake, nonce, cid);
    push_metadata(&fake, cid, 0);

    uint8_t req[16];
    size_t req_len = build_identities_request(req);
    uint8_t resp[64];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    check_identities_response_zero(resp, resp_len);
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_KEY));
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_ERROR));
    TEST_ASSERT(log.count > 0 && log.phases[log.count - 1] == SIGNET_AGENT_PHASE_IDLE);
    TEST_ASSERT(count_cbor_requests(&fake, SIGNET_CTAP2_CMD_CRED_MGMT) == 1);
}

static void test_sign_success(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    const uint32_t nonce = 0xCAFEBABEu;
    const uint32_t cid = 0x13572468u;
    const uint8_t pubkey[32] = {0xAB};
    const uint8_t cred[] = {1, 2, 3};
    const uint8_t data[] = "sign this payload";
    uint8_t sig[64];
    for (size_t i = 0; i < sizeof(sig); i++) {
        sig[i] = (uint8_t)(0x30 + i);
    }

    init_session(&session, &fake, &log, nonce);
    fake_push_init_reply(&fake, nonce, cid);
    push_one_resident_enumeration(&fake, cid, pubkey, cred, sizeof(cred));
    uint8_t keepalive[1] = {1};
    fake_push_reply(&fake, cid, SIGNET_CTAPHID_CMD_KEEPALIVE, keepalive,
                    sizeof(keepalive));
    uint8_t assertion[256];
    size_t assertion_len = build_assertion_response(assertion, sizeof(assertion),
                                                    sig, 0x01, 0x2A);
    fake_push_reply(&fake, cid, SIGNET_CTAPHID_CMD_CBOR, assertion, assertion_len);

    uint8_t req[256];
    size_t req_len = build_sign_request(req, sizeof(req), pubkey, "ssh:",
                                        data, sizeof(data) - 1, 0);
    uint8_t resp[512];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    check_sign_response(resp, resp_len, sig, 0x01, 0x2A);

    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_TOUCH));
    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_SIGNED));
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_KEY));
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_ERROR));
    size_t touch_idx = 0;
    size_t signed_idx = 0;
    for (size_t i = 0; i < log.count; i++) {
        if (log.phases[i] == SIGNET_AGENT_PHASE_WAIT_TOUCH && touch_idx == 0) {
            touch_idx = i + 1;
        }
        if (log.phases[i] == SIGNET_AGENT_PHASE_SIGNED) {
            signed_idx = i + 1;
        }
    }
    TEST_ASSERT(touch_idx > 0 && signed_idx > touch_idx);
    TEST_ASSERT(log.phases[log.count - 1] == SIGNET_AGENT_PHASE_SIGNED);

    TEST_ASSERT(g_sha_calls >= 2);
    TEST_ASSERT(g_sha_input_len == sizeof(data) - 1);
    TEST_ASSERT(memcmp(g_sha_input, data, sizeof(data) - 1) == 0);

    uint8_t expected_hash[32];
    expected_sha(data, sizeof(data) - 1, expected_hash);
    const fake_req_t *assert_req = find_request_with_command(&fake,
                                                             SIGNET_CTAP2_CMD_GET_ASSERTION);
    check_get_assertion_request(assert_req, expected_hash, cred, sizeof(cred));
    TEST_ASSERT(any_recv_timeout(&fake, SIGNET_AGENT_TOUCH_TIMEOUT_MS));
    TEST_ASSERT(any_send_timeout(&fake, 1000));
}

static void test_missing_hid_returns_failure_and_wait_key(void)
{
    phase_log_t log;
    memset(&log, 0, sizeof(log));
    reset_sha();
    signet_agent_session_t session;
    signet_agent_session_init(&session, NULL, NULL, fake_sha256, record_phase, &log);

    uint8_t req[16];
    size_t req_len = build_identities_request(req);
    uint8_t resp[64];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_KEY));
    TEST_ASSERT(log.phases[log.count - 1] == SIGNET_AGENT_PHASE_WAIT_KEY);
}

static void test_no_matching_resident_returns_failure_and_error(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    const uint32_t nonce = 99;
    const uint32_t cid = 0x0A0B0C0Du;
    const uint8_t resident_pubkey[32] = {0xAB};
    const uint8_t requested_pubkey[32] = {0xCD};
    const uint8_t cred[] = {1, 2, 3};

    init_session(&session, &fake, &log, nonce);
    fake_push_init_reply(&fake, nonce, cid);
    push_one_resident_enumeration(&fake, cid, resident_pubkey, cred, sizeof(cred));
    /* Refresh after mismatch: same device/channel, same resident list. */
    push_one_resident_enumeration(&fake, cid, resident_pubkey, cred, sizeof(cred));

    const uint8_t data[] = "hello";
    uint8_t req[256];
    size_t req_len = build_sign_request(req, sizeof(req), requested_pubkey,
                                        "ssh:", data, sizeof(data) - 1, 0);
    uint8_t resp[128];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_ERROR));
    TEST_ASSERT(log.phases[log.count - 1] == SIGNET_AGENT_PHASE_ERROR);
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_TOUCH));
    TEST_ASSERT(count_requests_with_command(&fake, SIGNET_CTAPHID_CMD_INIT) == 1);
    TEST_ASSERT(count_cbor_requests(&fake, SIGNET_CTAP2_CMD_CRED_MGMT) == 8);
    TEST_ASSERT(count_cbor_requests(&fake, SIGNET_CTAP2_CMD_GET_ASSERTION) == 0);
}

static void test_pin_required_metadata_returns_failure_and_error(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    const uint32_t nonce = 123;
    const uint32_t cid = 0x11111111u;

    init_session(&session, &fake, &log, nonce);
    fake_push_init_reply(&fake, nonce, cid);
    uint8_t pin_req[1] = {SIGNET_CTAP2_ERR_PIN_REQUIRED};
    fake_push_reply(&fake, cid, SIGNET_CTAPHID_CMD_CBOR, pin_req, sizeof(pin_req));

    uint8_t req[16];
    size_t req_len = build_identities_request(req);
    uint8_t resp[64];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_ERROR));
    TEST_ASSERT(log.phases[log.count - 1] == SIGNET_AGENT_PHASE_ERROR);
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_KEY));
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_IDLE));
    TEST_ASSERT(count_cbor_requests(&fake, SIGNET_CTAP2_CMD_CRED_MGMT) == 1);
}

static void test_action_timeout_assertion_returns_failure_and_error(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    const uint32_t nonce = 321;
    const uint32_t cid = 0x22222222u;
    const uint8_t pubkey[32] = {0xAB};
    const uint8_t cred[] = {7, 8};

    init_session(&session, &fake, &log, nonce);
    fake_push_init_reply(&fake, nonce, cid);
    push_one_resident_enumeration(&fake, cid, pubkey, cred, sizeof(cred));
    uint8_t timeout_status[1] = {SIGNET_CTAP2_ERR_ACTION_TIMEOUT};
    fake_push_reply(&fake, cid, SIGNET_CTAPHID_CMD_CBOR, timeout_status,
                    sizeof(timeout_status));

    const uint8_t data[] = "touch?";
    uint8_t req[256];
    size_t req_len = build_sign_request(req, sizeof(req), pubkey, "ssh:",
                                        data, sizeof(data) - 1, 0);
    uint8_t resp[128];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_TOUCH));
    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_ERROR));
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_SIGNED));
    TEST_ASSERT(log.phases[log.count - 1] == SIGNET_AGENT_PHASE_ERROR);
}

static void test_transport_timeout_during_assertion_returns_error(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    const uint32_t nonce = 44;
    const uint32_t cid = 0x33333333u;
    const uint8_t pubkey[32] = {0xAB};
    const uint8_t cred[] = {7, 8};

    init_session(&session, &fake, &log, nonce);
    fake_push_init_reply(&fake, nonce, cid);
    push_one_resident_enumeration(&fake, cid, pubkey, cred, sizeof(cred));
    /* No assertion reply queued: recv times out at the 30 s touch timeout. */

    const uint8_t data[] = "timeout";
    uint8_t req[256];
    size_t req_len = build_sign_request(req, sizeof(req), pubkey, "ssh:",
                                        data, sizeof(data) - 1, 0);
    uint8_t resp[128];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_TOUCH));
    TEST_ASSERT(log.phases[log.count - 1] == SIGNET_AGENT_PHASE_ERROR);
    TEST_ASSERT(any_recv_timeout(&fake, SIGNET_AGENT_TOUCH_TIMEOUT_MS));
    TEST_ASSERT(!session.cid_valid);
    TEST_ASSERT(!session.residents_loaded);
}

static void test_missing_hid_sign_returns_wait_key(void)
{
    phase_log_t log;
    memset(&log, 0, sizeof(log));
    reset_sha();
    signet_agent_session_t session;
    signet_agent_session_init(&session, NULL, NULL, fake_sha256, record_phase, &log);

    const uint8_t pubkey[32] = {0xAB};
    const uint8_t data[] = "x";
    uint8_t req[256];
    size_t req_len = build_sign_request(req, sizeof(req), pubkey, "ssh:",
                                        data, sizeof(data) - 1, 0);
    uint8_t resp[64];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_KEY));
    TEST_ASSERT(log.phases[log.count - 1] == SIGNET_AGENT_PHASE_WAIT_KEY);
}

static void test_malformed_and_unknown_frames(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    uint8_t resp[64];
    size_t resp_len = 0;

    init_session(&session, &fake, &log, 1);

    /* Length prefix says 4, actual frame carries 1 payload byte. */
    const uint8_t malformed[] = {0, 0, 0, 4, SIGNET_AGENTC_REQUEST_IDENTITIES};
    TEST_ASSERT(signet_agent_session_handle(&session, malformed, sizeof(malformed),
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(log.count == 1 && log.phases[0] == SIGNET_AGENT_PHASE_IDLE);
    TEST_ASSERT(fake.send_calls == 0 && fake.recv_calls == 0);

    memset(&log, 0, sizeof(log));
    resp_len = 0;
    const uint8_t unknown[] = {0, 0, 0, 1, 0x7F};
    TEST_ASSERT(signet_agent_session_handle(&session, unknown, sizeof(unknown),
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(log.count == 1 && log.phases[0] == SIGNET_AGENT_PHASE_IDLE);
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_ERROR));
    TEST_ASSERT(!phases_contain(&log, SIGNET_AGENT_PHASE_WAIT_KEY));
    TEST_ASSERT(fake.send_calls == 0 && fake.recv_calls == 0);

    memset(&log, 0, sizeof(log));
    resp_len = 0;
    const uint8_t bad_sign[] = {
        0, 0, 0, 3, SIGNET_AGENTC_SIGN_REQUEST, 0, 0,
    };
    TEST_ASSERT(signet_agent_session_handle(&session, bad_sign, sizeof(bad_sign),
                                          resp, sizeof(resp), &resp_len));
    TEST_ASSERT(response_is_failure(resp, resp_len));
    TEST_ASSERT(log.count == 1 && log.phases[0] == SIGNET_AGENT_PHASE_IDLE);
    TEST_ASSERT(fake.send_calls == 0 && fake.recv_calls == 0);
}

static void test_usb_reset_forces_reenumeration(void)
{
    fake_transport_t fake;
    phase_log_t log;
    signet_agent_session_t session;
    const uint32_t nonce = 0x10203040u;
    const uint32_t cid = 0x24681357u;
    const uint8_t pubkey[32] = {0xAB};
    const uint8_t cred[] = {1, 2, 3};
    uint8_t sig[64];
    memset(sig, 0x5C, sizeof(sig));
    const uint8_t data[] = "again";

    init_session(&session, &fake, &log, nonce);
    fake_push_init_reply(&fake, nonce, cid);
    push_one_resident_enumeration(&fake, cid, pubkey, cred, sizeof(cred));
    uint8_t assertion[256];
    size_t assertion_len = build_assertion_response(assertion, sizeof(assertion),
                                                    sig, 0x01, 0x2A);
    fake_push_reply(&fake, cid, SIGNET_CTAPHID_CMD_CBOR, assertion, assertion_len);

    uint8_t req[256];
    size_t req_len = build_sign_request(req, sizeof(req), pubkey, "ssh:",
                                        data, sizeof(data) - 1, 0);
    uint8_t resp[512];
    size_t resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    check_sign_response(resp, resp_len, sig, 0x01, 0x2A);
    TEST_ASSERT(session.residents_loaded);
    TEST_ASSERT(session.resident_count == 1);
    TEST_ASSERT(session.cid_valid);
    size_t reqs_after_first = fake.req_count;
    size_t inits_after_first = count_requests_with_command(&fake,
                                                           SIGNET_CTAPHID_CMD_INIT);
    TEST_ASSERT(inits_after_first == 1);

    signet_agent_session_usb_reset(&session);
    TEST_ASSERT(!session.cid_valid);
    TEST_ASSERT(!session.residents_loaded);
    TEST_ASSERT(session.resident_count == 0);

    const uint32_t cid2 = 0x77777777u;
    fake_push_init_reply(&fake, nonce + 1, cid2);
    push_one_resident_enumeration(&fake, cid2, pubkey, cred, sizeof(cred));
    fake_push_reply(&fake, cid2, SIGNET_CTAPHID_CMD_CBOR, assertion, assertion_len);

    resp_len = 0;
    TEST_ASSERT(signet_agent_session_handle(&session, req, req_len,
                                          resp, sizeof(resp), &resp_len));
    check_sign_response(resp, resp_len, sig, 0x01, 0x2A);
    TEST_ASSERT(fake.req_count > reqs_after_first + 1);
    TEST_ASSERT(count_requests_with_command(&fake, SIGNET_CTAPHID_CMD_INIT) == 2);
    /* The first request after reset is a fresh INIT on the broadcast CID. */
    TEST_ASSERT(fake.reqs[reqs_after_first].cmd == SIGNET_CTAPHID_CMD_INIT);
    TEST_ASSERT(fake.reqs[reqs_after_first].cid == SIGNET_CTAPHID_BROADCAST_CID);
    TEST_ASSERT(fake.reqs[reqs_after_first].len == 8);
    uint8_t expected_nonce[8] = {0, 0, 0, 0, 0x10, 0x20, 0x30, 0x41};
    TEST_ASSERT(memcmp(fake.reqs[reqs_after_first].payload,
                       expected_nonce, 8) == 0);
    /* Re-enumeration happened on the new channel CID. */
    TEST_ASSERT(fake.reqs[reqs_after_first + 1].cid == cid2);
    TEST_ASSERT(count_cbor_requests(&fake, SIGNET_CTAP2_CMD_CRED_MGMT) == 8);
}

int main(void)
{
    RUN_TEST(test_identities_returns_one_identity);
    RUN_TEST(test_identities_zero_residents);
    RUN_TEST(test_sign_success);
    RUN_TEST(test_missing_hid_returns_failure_and_wait_key);
    RUN_TEST(test_no_matching_resident_returns_failure_and_error);
    RUN_TEST(test_pin_required_metadata_returns_failure_and_error);
    RUN_TEST(test_action_timeout_assertion_returns_failure_and_error);
    RUN_TEST(test_transport_timeout_during_assertion_returns_error);
    RUN_TEST(test_missing_hid_sign_returns_wait_key);
    RUN_TEST(test_malformed_and_unknown_frames);
    RUN_TEST(test_usb_reset_forces_reenumeration);
    printf("test_agent_session: all tests passed\n");
    return 0;
}
