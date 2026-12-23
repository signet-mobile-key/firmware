#include "signet_ctap2.h"

#include "signet_cbor.h"

#include <limits.h>
#include <string.h>

static bool text_eq(const char *text, size_t len, const char *expected)
{
    size_t elen = strlen(expected);
    return len == elen && memcmp(text, expected, len) == 0;
}

static bool begin_cbor_response(const uint8_t *msg, size_t len,
                                signet_cbor_reader_t *r)
{
    if (msg == NULL || len < 2 || msg[0] != SIGNET_CTAP2_OK) {
        return false;
    }
    signet_cbor_reader_init(r, msg + 1, len - 1);
    return true;
}

static bool begin_request(uint8_t command, uint8_t *out, size_t cap,
                          signet_cbor_writer_t *w)
{
    if (out == NULL || cap < 2) {
        return false;
    }
    out[0] = command;
    signet_cbor_writer_init(w, out + 1, cap - 1);
    return true;
}

static size_t finish_request(const signet_cbor_writer_t *w)
{
    if (w->err) {
        return 0;
    }
    return 1 + w->len;
}

size_t signet_ctap2_build_get_info(uint8_t *out, size_t cap)
{
    if (out == NULL || cap < 2) {
        return 0;
    }
    out[0] = SIGNET_CTAP2_CMD_GET_INFO;
    out[1] = 0xA0;
    return 2;
}

size_t signet_ctap2_build_get_assertion(uint8_t *out, size_t cap, const char *rp_id,
    const uint8_t client_data_hash[32], const uint8_t *credential_id, size_t credential_id_len,
    bool require_touch)
{
    if (rp_id == NULL || client_data_hash == NULL || credential_id == NULL) {
        return 0;
    }
    signet_cbor_writer_t w;
    if (!begin_request(SIGNET_CTAP2_CMD_GET_ASSERTION, out, cap, &w)) {
        return 0;
    }
    if (!signet_cbor_put_map(&w, require_touch ? 4u : 3u)) {
        return 0;
    }
    if (!signet_cbor_put_text(&w, "rpId") ||
        !signet_cbor_put_text(&w, rp_id) ||
        !signet_cbor_put_text(&w, "clientDataHash") ||
        !signet_cbor_put_bytes(&w, client_data_hash, 32) ||
        !signet_cbor_put_text(&w, "allowList") ||
        !signet_cbor_put_array(&w, 1) ||
        !signet_cbor_put_map(&w, 2) ||
        !signet_cbor_put_text(&w, "type") ||
        !signet_cbor_put_text(&w, "public-key") ||
        !signet_cbor_put_text(&w, "id") ||
        !signet_cbor_put_bytes(&w, credential_id, credential_id_len)) {
        return 0;
    }
    if (require_touch) {
        if (!signet_cbor_put_text(&w, "options") ||
            !signet_cbor_put_map(&w, 1) ||
            !signet_cbor_put_text(&w, "up") ||
            !signet_cbor_put_bool(&w, true)) {
            return 0;
        }
    }
    return finish_request(&w);
}

static size_t build_cred_mgmt(uint8_t *out, size_t cap, uint64_t subcommand,
                              const uint8_t rp_id_hash[32])
{
    signet_cbor_writer_t w;
    if (!begin_request(SIGNET_CTAP2_CMD_CRED_MGMT, out, cap, &w)) {
        return 0;
    }
    if (!signet_cbor_put_map(&w, (rp_id_hash != NULL) ? 2u : 1u) ||
        !signet_cbor_put_text(&w, "subCommand") ||
        !signet_cbor_put_uint(&w, subcommand)) {
        return 0;
    }
    if (rp_id_hash != NULL) {
        if (!signet_cbor_put_text(&w, "subCommandParams") ||
            !signet_cbor_put_map(&w, 1) ||
            !signet_cbor_put_text(&w, "rpIdHash") ||
            !signet_cbor_put_bytes(&w, rp_id_hash, 32)) {
            return 0;
        }
    }
    return finish_request(&w);
}

size_t signet_ctap2_build_cred_mgmt_get_metadata(uint8_t *out, size_t cap)
{
    return build_cred_mgmt(out, cap, SIGNET_CTAP2_CM_GET_METADATA, NULL);
}

size_t signet_ctap2_build_cred_mgmt_enumerate_begin(uint8_t *out, size_t cap,
                                                  const uint8_t rp_id_hash[32])
{
    if (rp_id_hash == NULL) {
        return 0;
    }
    return build_cred_mgmt(out, cap, SIGNET_CTAP2_CM_ENUMERATE_RKS_BEGIN, rp_id_hash);
}

size_t signet_ctap2_build_cred_mgmt_enumerate_next(uint8_t *out, size_t cap)
{
    return build_cred_mgmt(out, cap, SIGNET_CTAP2_CM_ENUMERATE_RKS_NEXT, NULL);
}

uint8_t signet_ctap2_response_status(const uint8_t *msg, size_t len)
{
    if (msg == NULL || len == 0) {
        return SIGNET_CTAP2_STATUS_INVALID;
    }
    return msg[0];
}

bool signet_ctap2_parse_get_info(const uint8_t *msg, size_t len, signet_ctap2_info_t *out)
{
    if (out == NULL) {
        return false;
    }
    signet_cbor_reader_t r;
    if (!begin_cbor_response(msg, len, &r)) {
        return false;
    }
    size_t map_len = 0;
    if (!signet_cbor_read_map_len(&r, &map_len)) {
        return false;
    }
    bool fido2 = false;
    bool client_pin_set = false;

    for (size_t i = 0; i < map_len; ++i) {
        const char *key = NULL;
        size_t klen = 0;
        if (!signet_cbor_read_text(&r, &key, &klen)) {
            return false;
        }
        if (text_eq(key, klen, "versions")) {
            size_t vcount = 0;
            if (!signet_cbor_read_array_len(&r, &vcount)) {
                return false;
            }
            for (size_t j = 0; j < vcount; ++j) {
                const char *ver = NULL;
                size_t vlen = 0;
                if (!signet_cbor_read_text(&r, &ver, &vlen)) {
                    return false;
                }
                if (text_eq(ver, vlen, "FIDO_2_0") ||
                    text_eq(ver, vlen, "FIDO_2_1")) {
                    fido2 = true;
                }
            }
        } else if (text_eq(key, klen, "options")) {
            size_t ocount = 0;
            if (!signet_cbor_read_map_len(&r, &ocount)) {
                return false;
            }
            for (size_t j = 0; j < ocount; ++j) {
                const char *okey = NULL;
                size_t oklen = 0;
                if (!signet_cbor_read_text(&r, &okey, &oklen)) {
                    return false;
                }
                if (text_eq(okey, oklen, "clientPin")) {
                    bool val = false;
                    if (!signet_cbor_read_bool(&r, &val)) {
                        return false;
                    }
                    client_pin_set = val;
                } else if (!signet_cbor_skip(&r)) {
                    return false;
                }
            }
        } else if (!signet_cbor_skip(&r)) {
            return false;
        }
    }
    if (r.pos != r.len) {
        return false;
    }
    out->fido2 = fido2;
    out->client_pin_set = client_pin_set;
    return true;
}

bool signet_ctap2_parse_get_assertion(const uint8_t *msg, size_t len,
                                    signet_ctap2_assertion_t *out)
{
    if (out == NULL) {
        return false;
    }
    signet_cbor_reader_t r;
    if (!begin_cbor_response(msg, len, &r)) {
        return false;
    }
    size_t map_len = 0;
    if (!signet_cbor_read_map_len(&r, &map_len)) {
        return false;
    }
    signet_ctap2_assertion_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    bool got_auth = false;
    bool got_sig = false;

    for (size_t i = 0; i < map_len; ++i) {
        const char *key = NULL;
        size_t klen = 0;
        if (!signet_cbor_read_text(&r, &key, &klen)) {
            return false;
        }
        if (text_eq(key, klen, "authData")) {
            const uint8_t *auth = NULL;
            size_t alen = 0;
            if (!signet_cbor_read_bytes(&r, &auth, &alen) || alen < 37) {
                return false;
            }
            tmp.flags = auth[32];
            tmp.sign_count = ((uint32_t)auth[33] << 24) |
                             ((uint32_t)auth[34] << 16) |
                             ((uint32_t)auth[35] << 8) |
                             (uint32_t)auth[36];
            got_auth = true;
        } else if (text_eq(key, klen, "signature")) {
            const uint8_t *sig = NULL;
            size_t slen = 0;
            if (!signet_cbor_read_bytes(&r, &sig, &slen) || slen != 64) {
                return false;
            }
            memcpy(tmp.signature, sig, 64);
            got_sig = true;
        } else if (!signet_cbor_skip(&r)) {
            return false;
        }
    }
    if (r.pos != r.len || !got_auth || !got_sig) {
        return false;
    }
    *out = tmp;
    return true;
}

bool signet_ctap2_parse_cred_metadata(const uint8_t *msg, size_t len,
                                    signet_ctap2_cred_metadata_t *out)
{
    if (out == NULL) {
        return false;
    }
    signet_cbor_reader_t r;
    if (!begin_cbor_response(msg, len, &r)) {
        return false;
    }
    size_t map_len = 0;
    if (!signet_cbor_read_map_len(&r, &map_len)) {
        return false;
    }
    uint32_t existing = 0;
    uint32_t max_remaining = 0;
    bool got_existing = false;
    bool got_max = false;

    for (size_t i = 0; i < map_len; ++i) {
        const char *key = NULL;
        size_t klen = 0;
        if (!signet_cbor_read_text(&r, &key, &klen)) {
            return false;
        }
        if (text_eq(key, klen, "existingRKs") ||
            text_eq(key, klen, "maxRemainingRKs")) {
            uint64_t val = 0;
            if (!signet_cbor_read_uint(&r, &val) || val > UINT32_MAX) {
                return false;
            }
            if (text_eq(key, klen, "existingRKs")) {
                existing = (uint32_t)val;
                got_existing = true;
            } else {
                max_remaining = (uint32_t)val;
                got_max = true;
            }
        } else if (!signet_cbor_skip(&r)) {
            return false;
        }
    }
    if (r.pos != r.len || !got_existing || !got_max) {
        return false;
    }
    out->existing_rks = existing;
    out->max_remaining_rks = max_remaining;
    return true;
}

static bool parse_cose_pubkey(signet_cbor_reader_t *r, uint8_t pubkey[32])
{
    size_t map_len = 0;
    if (!signet_cbor_read_map_len(r, &map_len)) {
        return false;
    }
    bool got_kty = false;
    bool got_alg = false;
    bool got_crv = false;
    bool got_x = false;

    for (size_t i = 0; i < map_len; ++i) {
        signet_cbor_type_t ktype;
        if (!signet_cbor_peek_type(r, &ktype)) {
            return false;
        }
        if (ktype != SIGNET_CBOR_UINT && ktype != SIGNET_CBOR_NEGINT) {
            return false;
        }
        int64_t label = 0;
        if (!signet_cbor_read_int(r, &label)) {
            return false;
        }
        if (label == 1) {
            int64_t val = 0;
            if (!signet_cbor_read_int(r, &val) || val != 1) {
                return false;
            }
            got_kty = true;
        } else if (label == 3) {
            int64_t val = 0;
            if (!signet_cbor_read_int(r, &val) || val != -8) {
                return false;
            }
            got_alg = true;
        } else if (label == -1) {
            int64_t val = 0;
            if (!signet_cbor_read_int(r, &val) || val != 6) {
                return false;
            }
            got_crv = true;
        } else if (label == -2) {
            const uint8_t *x = NULL;
            size_t xlen = 0;
            if (!signet_cbor_read_bytes(r, &x, &xlen) || xlen != 32) {
                return false;
            }
            memcpy(pubkey, x, 32);
            got_x = true;
        } else if (!signet_cbor_skip(r)) {
            return false;
        }
    }
    return got_kty && got_alg && got_crv && got_x;
}

int signet_ctap2_parse_enumerate_response(const uint8_t *msg, size_t len,
                                        signet_ctap2_resident_t *out)
{
    if (msg == NULL || len < 1) {
        return -1;
    }
    if (msg[0] == SIGNET_CTAP2_ERR_NO_CREDENTIALS) {
        return 0;
    }
    if (msg[0] != SIGNET_CTAP2_OK || out == NULL) {
        return -1;
    }
    signet_cbor_reader_t r;
    signet_cbor_reader_init(&r, msg + 1, len - 1);
    size_t map_len = 0;
    if (!signet_cbor_read_map_len(&r, &map_len)) {
        return -1;
    }
    signet_ctap2_resident_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    bool got_cred = false;
    bool got_rp = false;
    bool got_pub = false;

    for (size_t i = 0; i < map_len; ++i) {
        const char *key = NULL;
        size_t klen = 0;
        if (!signet_cbor_read_text(&r, &key, &klen)) {
            return -1;
        }
        if (text_eq(key, klen, "credential")) {
            size_t ccount = 0;
            if (!signet_cbor_read_map_len(&r, &ccount)) {
                return -1;
            }
            bool got_id = false;
            for (size_t j = 0; j < ccount; ++j) {
                const char *ckey = NULL;
                size_t cklen = 0;
                if (!signet_cbor_read_text(&r, &ckey, &cklen)) {
                    return -1;
                }
                if (text_eq(ckey, cklen, "id")) {
                    const uint8_t *id = NULL;
                    size_t idlen = 0;
                    if (!signet_cbor_read_bytes(&r, &id, &idlen) ||
                        idlen > SIGNET_CTAP2_MAX_CRED_ID) {
                        return -1;
                    }
                    memcpy(tmp.credential_id, id, idlen);
                    tmp.credential_id_len = idlen;
                    got_id = true;
                } else if (!signet_cbor_skip(&r)) {
                    return -1;
                }
            }
            if (!got_id) {
                return -1;
            }
            got_cred = true;
        } else if (text_eq(key, klen, "rp")) {
            size_t rcount = 0;
            if (!signet_cbor_read_map_len(&r, &rcount)) {
                return -1;
            }
            bool got_id = false;
            for (size_t j = 0; j < rcount; ++j) {
                const char *rkey = NULL;
                size_t rklen = 0;
                if (!signet_cbor_read_text(&r, &rkey, &rklen)) {
                    return -1;
                }
                if (text_eq(rkey, rklen, "id")) {
                    const char *rp = NULL;
                    size_t rplen = 0;
                    if (!signet_cbor_read_text(&r, &rp, &rplen) ||
                        rplen >= sizeof(tmp.rp_id)) {
                        return -1;
                    }
                    memcpy(tmp.rp_id, rp, rplen);
                    tmp.rp_id[rplen] = '\0';
                    got_id = true;
                } else if (!signet_cbor_skip(&r)) {
                    return -1;
                }
            }
            if (!got_id) {
                return -1;
            }
            got_rp = true;
        } else if (text_eq(key, klen, "user")) {
            size_t ucount = 0;
            if (!signet_cbor_read_map_len(&r, &ucount)) {
                return -1;
            }
            bool got_id = false;
            for (size_t j = 0; j < ucount; ++j) {
                const char *ukey = NULL;
                size_t uklen = 0;
                if (!signet_cbor_read_text(&r, &ukey, &uklen)) {
                    return -1;
                }
                if (text_eq(ukey, uklen, "id")) {
                    const uint8_t *uid = NULL;
                    size_t uidlen = 0;
                    if (!signet_cbor_read_bytes(&r, &uid, &uidlen) ||
                        uidlen > sizeof(tmp.user_id)) {
                        return -1;
                    }
                    memcpy(tmp.user_id, uid, uidlen);
                    tmp.user_id_len = uidlen;
                    got_id = true;
                } else if (!signet_cbor_skip(&r)) {
                    return -1;
                }
            }
            if (!got_id) {
                return -1;
            }
        } else if (text_eq(key, klen, "publicKey")) {
            if (!parse_cose_pubkey(&r, tmp.pubkey)) {
                return -1;
            }
            got_pub = true;
        } else if (!signet_cbor_skip(&r)) {
            return -1;
        }
    }
    if (r.pos != r.len || !got_cred || !got_rp || !got_pub) {
        return -1;
    }
    *out = tmp;
    return 1;
}
