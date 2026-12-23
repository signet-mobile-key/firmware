#include "test_util.h"
#include "signet_cbor.h"
#include "signet_ctap2.h"
#include <stdint.h>
#include <string.h>

static bool text_eq(const char *text, size_t len, const char *expected)
{
    size_t elen = strlen(expected);
    return len == elen && memcmp(text, expected, len) == 0;
}

/* Append raw CBOR bytes to a writer. Used only to encode negative integers
 * because the minimal writer API intentionally exposes put_uint only. */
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

static void begin_ok_response(uint8_t *buf, size_t cap, signet_cbor_writer_t *w)
{
    TEST_ASSERT(cap >= 2);
    buf[0] = SIGNET_CTAP2_OK;
    signet_cbor_writer_init(w, buf + 1, cap - 1);
}

static size_t finish_response(signet_cbor_writer_t *w)
{
    TEST_ASSERT(!w->err);
    return 1 + w->len;
}

static void check_get_assertion_request(const uint8_t *buf, size_t len,
                                        const uint8_t hash[32],
                                        const uint8_t *cred, size_t cred_len,
                                        bool expect_options)
{
    TEST_ASSERT(buf != NULL && len > 1);
    TEST_ASSERT(buf[0] == SIGNET_CTAP2_CMD_GET_ASSERTION);
    signet_cbor_reader_t r;
    signet_cbor_reader_init(&r, buf + 1, len - 1);
    size_t map_len = 0;
    TEST_ASSERT(signet_cbor_read_map_len(&r, &map_len));
    TEST_ASSERT(map_len == (expect_options ? 4u : 3u));

    bool seen_rp = false, seen_hash = false, seen_allow = false;
    bool seen_options = false;
    for (size_t i = 0; i < map_len; ++i) {
        const char *key = NULL;
        size_t klen = 0;
        TEST_ASSERT(signet_cbor_read_text(&r, &key, &klen));
        if (text_eq(key, klen, "rpId")) {
            const char *rp = NULL;
            size_t rplen = 0;
            TEST_ASSERT(signet_cbor_read_text(&r, &rp, &rplen));
            TEST_ASSERT(text_eq(rp, rplen, "example.test"));
            seen_rp = true;
        } else if (text_eq(key, klen, "clientDataHash")) {
            const uint8_t *data = NULL;
            size_t dlen = 0;
            TEST_ASSERT(signet_cbor_read_bytes(&r, &data, &dlen));
            TEST_ASSERT(dlen == 32 && memcmp(data, hash, 32) == 0);
            seen_hash = true;
        } else if (text_eq(key, klen, "allowList")) {
            size_t alen = 0;
            TEST_ASSERT(signet_cbor_read_array_len(&r, &alen) && alen == 1);
            size_t ccount = 0;
            TEST_ASSERT(signet_cbor_read_map_len(&r, &ccount) && ccount == 2);
            bool seen_type = false, seen_id = false;
            for (size_t j = 0; j < ccount; ++j) {
                const char *ck = NULL;
                size_t cklen = 0;
                TEST_ASSERT(signet_cbor_read_text(&r, &ck, &cklen));
                if (text_eq(ck, cklen, "type")) {
                    const char *ct = NULL;
                    size_t ctlen = 0;
                    TEST_ASSERT(signet_cbor_read_text(&r, &ct, &ctlen));
                    TEST_ASSERT(text_eq(ct, ctlen, "public-key"));
                    seen_type = true;
                } else if (text_eq(ck, cklen, "id")) {
                    const uint8_t *id = NULL;
                    size_t idlen = 0;
                    TEST_ASSERT(signet_cbor_read_bytes(&r, &id, &idlen));
                    TEST_ASSERT(idlen == cred_len &&
                                memcmp(id, cred, cred_len) == 0);
                    seen_id = true;
                } else {
                    TEST_ASSERT(false);
                }
            }
            TEST_ASSERT(seen_type && seen_id);
            seen_allow = true;
        } else if (text_eq(key, klen, "options")) {
            size_t ocount = 0;
            TEST_ASSERT(signet_cbor_read_map_len(&r, &ocount) && ocount == 1);
            const char *ok = NULL;
            size_t oklen = 0;
            TEST_ASSERT(signet_cbor_read_text(&r, &ok, &oklen));
            TEST_ASSERT(text_eq(ok, oklen, "up"));
            bool up = false;
            TEST_ASSERT(signet_cbor_read_bool(&r, &up) && up);
            seen_options = true;
        } else {
            TEST_ASSERT(false);
        }
    }
    TEST_ASSERT(seen_rp && seen_hash && seen_allow);
    TEST_ASSERT(seen_options == expect_options);
    TEST_ASSERT(r.pos == len - 1);
}

static void check_cred_mgmt_subcommand(const uint8_t *buf, size_t len,
                                       uint64_t expected_sub,
                                       bool expected_params,
                                       const uint8_t rp_hash[32])
{
    TEST_ASSERT(buf != NULL && len > 1);
    TEST_ASSERT(buf[0] == SIGNET_CTAP2_CMD_CRED_MGMT);
    signet_cbor_reader_t r;
    signet_cbor_reader_init(&r, buf + 1, len - 1);
    size_t map_len = 0;
    TEST_ASSERT(signet_cbor_read_map_len(&r, &map_len));
    TEST_ASSERT(map_len == (expected_params ? 2u : 1u));
    bool seen_sub = false, seen_params = false;
    for (size_t i = 0; i < map_len; ++i) {
        const char *key = NULL;
        size_t klen = 0;
        TEST_ASSERT(signet_cbor_read_text(&r, &key, &klen));
        if (text_eq(key, klen, "subCommand")) {
            uint64_t sub = 0;
            TEST_ASSERT(signet_cbor_read_uint(&r, &sub));
            TEST_ASSERT(sub == expected_sub);
            seen_sub = true;
        } else if (text_eq(key, klen, "subCommandParams")) {
            size_t pcount = 0;
            TEST_ASSERT(signet_cbor_read_map_len(&r, &pcount) && pcount == 1);
            const char *pk = NULL;
            size_t pklen = 0;
            TEST_ASSERT(signet_cbor_read_text(&r, &pk, &pklen));
            TEST_ASSERT(text_eq(pk, pklen, "rpIdHash"));
            const uint8_t *h = NULL;
            size_t hlen = 0;
            TEST_ASSERT(signet_cbor_read_bytes(&r, &h, &hlen));
            TEST_ASSERT(hlen == 32 && memcmp(h, rp_hash, 32) == 0);
            seen_params = true;
        } else {
            TEST_ASSERT(false);
        }
    }
    TEST_ASSERT(seen_sub && seen_params == expected_params);
    TEST_ASSERT(r.pos == len - 1);
}

static void test_build_get_info(void)
{
    uint8_t buf[8];
    size_t n = signet_ctap2_build_get_info(buf, sizeof(buf));
    TEST_ASSERT(n == 2);
    TEST_ASSERT(buf[0] == SIGNET_CTAP2_CMD_GET_INFO);
    TEST_ASSERT(buf[1] == 0xA0);
    TEST_ASSERT(signet_ctap2_build_get_info(buf, 1) == 0);
    TEST_ASSERT(signet_ctap2_build_get_info(NULL, sizeof(buf)) == 0);
}

static void test_parse_get_info(void)
{
    uint8_t buf[128];
    signet_ctap2_info_t info;

    /* Valid response with FIDO_2_1 and clientPin true. */
    signet_cbor_writer_t w;
    begin_ok_response(buf, sizeof(buf), &w);
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "versions"));
    TEST_ASSERT(signet_cbor_put_array(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "FIDO_2_1"));
    TEST_ASSERT(signet_cbor_put_text(&w, "options"));
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "clientPin"));
    TEST_ASSERT(signet_cbor_put_bool(&w, true));
    size_t len = finish_response(&w);
    memset(&info, 0xaa, sizeof(info));
    TEST_ASSERT(signet_ctap2_parse_get_info(buf, len, &info));
    TEST_ASSERT(info.fido2);
    TEST_ASSERT(info.client_pin_set);

    /* FIDO_2_0 is also recognized; clientPin false stays false. */
    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "versions"));
    TEST_ASSERT(signet_cbor_put_array(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "FIDO_2_0"));
    TEST_ASSERT(signet_cbor_put_text(&w, "options"));
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "clientPin"));
    TEST_ASSERT(signet_cbor_put_bool(&w, false));
    len = 1 + w.len;
    memset(&info, 0xaa, sizeof(info));
    TEST_ASSERT(signet_ctap2_parse_get_info(buf, len, &info));
    TEST_ASSERT(info.fido2);
    TEST_ASSERT(!info.client_pin_set);

    /* Missing versions leaves fido2 false. */
    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "options"));
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "clientPin"));
    TEST_ASSERT(signet_cbor_put_bool(&w, true));
    len = 1 + w.len;
    memset(&info, 0xaa, sizeof(info));
    TEST_ASSERT(signet_ctap2_parse_get_info(buf, len, &info));
    TEST_ASSERT(!info.fido2);
    TEST_ASSERT(info.client_pin_set);

    /* Unrelated version strings leave fido2 false. */
    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "versions"));
    TEST_ASSERT(signet_cbor_put_array(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "U2F_V2"));
    len = 1 + w.len;
    TEST_ASSERT(signet_ctap2_parse_get_info(buf, len, &info));
    TEST_ASSERT(!info.fido2);
    TEST_ASSERT(!info.client_pin_set);

    /* Error status, too-short, truncated, wrong top-level type. */
    uint8_t err_status[2] = {SIGNET_CTAP2_ERR_PIN_REQUIRED, 0xA0};
    TEST_ASSERT(!signet_ctap2_parse_get_info(err_status, sizeof(err_status), &info));
    uint8_t too_short[1] = {SIGNET_CTAP2_OK};
    TEST_ASSERT(!signet_ctap2_parse_get_info(too_short, sizeof(too_short), &info));
    TEST_ASSERT(!signet_ctap2_parse_get_info(NULL, 0, &info));
    uint8_t truncated[6] = {SIGNET_CTAP2_OK, 0xA1, 0x68, 'v', 'e', 'r'};
    TEST_ASSERT(!signet_ctap2_parse_get_info(truncated, sizeof(truncated), &info));
    uint8_t wrong_type[2] = {SIGNET_CTAP2_OK, 0x80};
    TEST_ASSERT(!signet_ctap2_parse_get_info(wrong_type, sizeof(wrong_type), &info));
}

static void test_build_get_assertion(void)
{
    uint8_t buf[256];
    const uint8_t hash[32] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
        16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
    };
    const uint8_t cred[] = {0xde, 0xad, 0xbe, 0xef};

    size_t n = signet_ctap2_build_get_assertion(buf, sizeof(buf), "example.test",
                                              hash, cred, sizeof(cred), true);
    TEST_ASSERT(n > 0);
    check_get_assertion_request(buf, n, hash, cred, sizeof(cred), true);

    n = signet_ctap2_build_get_assertion(buf, sizeof(buf), "example.test",
                                       hash, cred, sizeof(cred), false);
    TEST_ASSERT(n > 0);
    check_get_assertion_request(buf, n, hash, cred, sizeof(cred), false);

    TEST_ASSERT(signet_ctap2_build_get_assertion(buf, 4, "example.test", hash,
                                               cred, sizeof(cred), true) == 0);
    TEST_ASSERT(signet_ctap2_build_get_assertion(NULL, sizeof(buf), "example.test",
                                               hash, cred, sizeof(cred), true) == 0);
    TEST_ASSERT(signet_ctap2_build_get_assertion(buf, sizeof(buf), "example.test",
                                               NULL, cred, sizeof(cred), true) == 0);
    TEST_ASSERT(signet_ctap2_build_get_assertion(buf, sizeof(buf), "example.test",
                                               hash, NULL, sizeof(cred), true) == 0);
}

static void test_parse_get_assertion(void)
{
    uint8_t buf[256];
    signet_cbor_writer_t w;
    begin_ok_response(buf, sizeof(buf), &w);
    uint8_t auth[37];
    memset(auth, 0xaa, sizeof(auth));
    auth[32] = 0x01;
    auth[33] = 0x00;
    auth[34] = 0x00;
    auth[35] = 0x00;
    auth[36] = 0x2a;
    uint8_t sig[64];
    memset(sig, 0x55, sizeof(sig));

    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "authData"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, auth, sizeof(auth)));
    TEST_ASSERT(signet_cbor_put_text(&w, "signature"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, sig, sizeof(sig)));
    size_t len = finish_response(&w);

    signet_ctap2_assertion_t a;
    memset(&a, 0, sizeof(a));
    TEST_ASSERT(signet_ctap2_parse_get_assertion(buf, len, &a));
    TEST_ASSERT(a.flags == 0x01);
    TEST_ASSERT(a.sign_count == 0x2a);
    TEST_ASSERT(memcmp(a.signature, sig, sizeof(sig)) == 0);

    /* Extra unknown fields are skipped. */
    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 3));
    TEST_ASSERT(signet_cbor_put_text(&w, "authData"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, auth, sizeof(auth)));
    TEST_ASSERT(signet_cbor_put_text(&w, "signature"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, sig, sizeof(sig)));
    TEST_ASSERT(signet_cbor_put_text(&w, "credential"));
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "id"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, sig, 4));
    len = 1 + w.len;
    TEST_ASSERT(signet_ctap2_parse_get_assertion(buf, len, &a));

    /* Short signature, short authData, missing field, error status, truncation. */
    uint8_t sig_short[63];
    memset(sig_short, 0x55, sizeof(sig_short));
    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "authData"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, auth, sizeof(auth)));
    TEST_ASSERT(signet_cbor_put_text(&w, "signature"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, sig_short, sizeof(sig_short)));
    len = 1 + w.len;
    TEST_ASSERT(!signet_ctap2_parse_get_assertion(buf, len, &a));

    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "authData"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, auth, 36));
    TEST_ASSERT(signet_cbor_put_text(&w, "signature"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, sig, sizeof(sig)));
    len = 1 + w.len;
    TEST_ASSERT(!signet_ctap2_parse_get_assertion(buf, len, &a));

    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "authData"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, auth, sizeof(auth)));
    len = 1 + w.len;
    TEST_ASSERT(!signet_ctap2_parse_get_assertion(buf, len, &a));

    uint8_t err_status[2] = {SIGNET_CTAP2_ERR_ACTION_TIMEOUT, 0xA0};
    TEST_ASSERT(!signet_ctap2_parse_get_assertion(err_status, sizeof(err_status), &a));

    /* Truncated map after valid first entry. */
    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "authData"));
    TEST_ASSERT(signet_cbor_put_bytes(&w, auth, sizeof(auth)));
    len = 1 + w.len;
    TEST_ASSERT(!signet_ctap2_parse_get_assertion(buf, len, &a));

    uint8_t too_short[1] = {SIGNET_CTAP2_OK};
    TEST_ASSERT(!signet_ctap2_parse_get_assertion(too_short, sizeof(too_short), &a));
    TEST_ASSERT(!signet_ctap2_parse_get_assertion(NULL, 0, &a));
}

static void test_build_cred_mgmt(void)
{
    uint8_t buf[128];
    const uint8_t rp_hash[32] = {0x99};
    memset(buf, 0, sizeof(buf));

    size_t n = signet_ctap2_build_cred_mgmt_get_metadata(buf, sizeof(buf));
    TEST_ASSERT(n > 0);
    check_cred_mgmt_subcommand(buf, n, SIGNET_CTAP2_CM_GET_METADATA, false, NULL);

    n = signet_ctap2_build_cred_mgmt_enumerate_begin(buf, sizeof(buf), rp_hash);
    TEST_ASSERT(n > 0);
    check_cred_mgmt_subcommand(buf, n, SIGNET_CTAP2_CM_ENUMERATE_RKS_BEGIN, true, rp_hash);

    n = signet_ctap2_build_cred_mgmt_enumerate_next(buf, sizeof(buf));
    TEST_ASSERT(n > 0);
    check_cred_mgmt_subcommand(buf, n, SIGNET_CTAP2_CM_ENUMERATE_RKS_NEXT, false, NULL);

    TEST_ASSERT(signet_ctap2_build_cred_mgmt_get_metadata(buf, 1) == 0);
    TEST_ASSERT(signet_ctap2_build_cred_mgmt_enumerate_begin(buf, sizeof(buf), NULL) == 0);
    TEST_ASSERT(signet_ctap2_build_cred_mgmt_enumerate_begin(buf, 2, rp_hash) == 0);
    TEST_ASSERT(signet_ctap2_build_cred_mgmt_enumerate_next(NULL, sizeof(buf)) == 0);
}

static void test_parse_cred_metadata(void)
{
    uint8_t buf[128];
    signet_cbor_writer_t w;
    begin_ok_response(buf, sizeof(buf), &w);
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "existingRKs"));
    TEST_ASSERT(signet_cbor_put_uint(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "maxRemainingRKs"));
    TEST_ASSERT(signet_cbor_put_uint(&w, 10));
    size_t len = finish_response(&w);

    signet_ctap2_cred_metadata_t md;
    memset(&md, 0xaa, sizeof(md));
    TEST_ASSERT(signet_ctap2_parse_cred_metadata(buf, len, &md));
    TEST_ASSERT(md.existing_rks == 1);
    TEST_ASSERT(md.max_remaining_rks == 10);

    /* Missing required field. */
    signet_cbor_writer_init(&w, buf + 1, sizeof(buf) - 1);
    buf[0] = SIGNET_CTAP2_OK;
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "existingRKs"));
    TEST_ASSERT(signet_cbor_put_uint(&w, 1));
    len = 1 + w.len;
    TEST_ASSERT(!signet_ctap2_parse_cred_metadata(buf, len, &md));

    uint8_t err_status[2] = {SIGNET_CTAP2_ERR_PIN_REQUIRED, 0xA0};
    TEST_ASSERT(!signet_ctap2_parse_cred_metadata(err_status, sizeof(err_status), &md));
    uint8_t too_short[1] = {SIGNET_CTAP2_OK};
    TEST_ASSERT(!signet_ctap2_parse_cred_metadata(too_short, sizeof(too_short), &md));
    TEST_ASSERT(!signet_ctap2_parse_cred_metadata(NULL, 0, &md));
}

static size_t build_enumerate_response(uint8_t *buf, size_t cap, uint8_t status,
                                       bool include_pubkey, int64_t kty,
                                       int64_t alg, int64_t crv, size_t xlen)
{
    buf[0] = status;
    if (status != SIGNET_CTAP2_OK) {
        return 1;
    }
    signet_cbor_writer_t w;
    signet_cbor_writer_init(&w, buf + 1, cap - 1);
    TEST_ASSERT(signet_cbor_put_map(&w, include_pubkey ? 4u : 3u));

    TEST_ASSERT(signet_cbor_put_text(&w, "credential"));
    TEST_ASSERT(signet_cbor_put_map(&w, 2));
    TEST_ASSERT(signet_cbor_put_text(&w, "type"));
    TEST_ASSERT(signet_cbor_put_text(&w, "public-key"));
    TEST_ASSERT(signet_cbor_put_text(&w, "id"));
    const uint8_t cid[] = {1, 2, 3};
    TEST_ASSERT(signet_cbor_put_bytes(&w, cid, sizeof(cid)));

    TEST_ASSERT(signet_cbor_put_text(&w, "rp"));
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "id"));
    TEST_ASSERT(signet_cbor_put_text(&w, "ssh:"));

    TEST_ASSERT(signet_cbor_put_text(&w, "user"));
    TEST_ASSERT(signet_cbor_put_map(&w, 1));
    TEST_ASSERT(signet_cbor_put_text(&w, "id"));
    const uint8_t uid[] = {9};
    TEST_ASSERT(signet_cbor_put_bytes(&w, uid, sizeof(uid)));

    if (include_pubkey) {
        TEST_ASSERT(signet_cbor_put_text(&w, "publicKey"));
        TEST_ASSERT(signet_cbor_put_map(&w, 4));
        put_signed(&w, 1);
        put_signed(&w, kty);
        put_signed(&w, 3);
        put_signed(&w, alg);
        put_signed(&w, -1);
        put_signed(&w, crv);
        put_signed(&w, -2);
        uint8_t x[64];
        memset(x, 0x42, sizeof(x));
        TEST_ASSERT(signet_cbor_put_bytes(&w, x, xlen));
    }
    return finish_response(&w);
}

static void test_parse_enumerate_response(void)
{
    uint8_t buf[256];
    signet_ctap2_resident_t res;
    size_t len = build_enumerate_response(buf, sizeof(buf), SIGNET_CTAP2_OK,
                                          true, 1, -8, 6, 32);
    memset(&res, 0xaa, sizeof(res));
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(buf, len, &res) == 1);
    TEST_ASSERT(res.credential_id_len == 3);
    const uint8_t cid[] = {1, 2, 3};
    TEST_ASSERT(memcmp(res.credential_id, cid, sizeof(cid)) == 0);
    TEST_ASSERT(strcmp(res.rp_id, "ssh:") == 0);
    TEST_ASSERT(res.user_id_len == 1 && res.user_id[0] == 9);
    for (size_t i = 0; i < 32; ++i) {
        TEST_ASSERT(res.pubkey[i] == 0x42);
    }

    /* NO_CREDENTIALS is a clean end-of-enumeration signal. */
    uint8_t no_creds[1] = {SIGNET_CTAP2_ERR_NO_CREDENTIALS};
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(no_creds, sizeof(no_creds), &res) == 0);

    /* PIN required and other errors. */
    uint8_t pin_req[1] = {SIGNET_CTAP2_ERR_PIN_REQUIRED};
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(pin_req, sizeof(pin_req), &res) == -1);
    uint8_t up_req[1] = {SIGNET_CTAP2_ERR_UP_REQUIRED};
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(up_req, sizeof(up_req), &res) == -1);

    /* Missing publicKey, wrong key type/alg/crv, bad x length. */
    len = build_enumerate_response(buf, sizeof(buf), SIGNET_CTAP2_OK,
                                   false, 1, -8, 6, 32);
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(buf, len, &res) == -1);
    len = build_enumerate_response(buf, sizeof(buf), SIGNET_CTAP2_OK,
                                   true, 2, -8, 6, 32);
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(buf, len, &res) == -1);
    len = build_enumerate_response(buf, sizeof(buf), SIGNET_CTAP2_OK,
                                   true, 1, -7, 6, 32);
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(buf, len, &res) == -1);
    len = build_enumerate_response(buf, sizeof(buf), SIGNET_CTAP2_OK,
                                   true, 1, -8, 5, 32);
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(buf, len, &res) == -1);
    len = build_enumerate_response(buf, sizeof(buf), SIGNET_CTAP2_OK,
                                   true, 1, -8, 6, 31);
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(buf, len, &res) == -1);

    /* Truncated, status-only OK, and empty messages. */
    len = build_enumerate_response(buf, sizeof(buf), SIGNET_CTAP2_OK,
                                   true, 1, -8, 6, 32);
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(buf, len - 1, &res) == -1);
    uint8_t ok_only[1] = {SIGNET_CTAP2_OK};
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(ok_only, sizeof(ok_only), &res) == -1);
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(NULL, 0, &res) == -1);
    uint8_t empty[1] = {0xff};
    TEST_ASSERT(signet_ctap2_parse_enumerate_response(empty, 0, &res) == -1);
}

static void test_response_status(void)
{
    uint8_t ok[1] = {SIGNET_CTAP2_OK};
    uint8_t pin[1] = {SIGNET_CTAP2_ERR_PIN_REQUIRED};
    TEST_ASSERT(signet_ctap2_response_status(ok, sizeof(ok)) == SIGNET_CTAP2_OK);
    TEST_ASSERT(signet_ctap2_response_status(pin, sizeof(pin)) == SIGNET_CTAP2_ERR_PIN_REQUIRED);
    TEST_ASSERT(signet_ctap2_response_status(NULL, 0) != SIGNET_CTAP2_OK);
    TEST_ASSERT(signet_ctap2_response_status(ok, 0) != SIGNET_CTAP2_OK);
}

int main(void)
{
    RUN_TEST(test_build_get_info);
    RUN_TEST(test_parse_get_info);
    RUN_TEST(test_build_get_assertion);
    RUN_TEST(test_parse_get_assertion);
    RUN_TEST(test_build_cred_mgmt);
    RUN_TEST(test_parse_cred_metadata);
    RUN_TEST(test_parse_enumerate_response);
    RUN_TEST(test_response_status);
    printf("test_ctap2: all tests passed\n");
    return 0;
}
