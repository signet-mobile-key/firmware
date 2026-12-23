#include "signet_agent_proto.h"

#include <string.h>

static uint32_t read_u32_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void write_u32_be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool read_string(const uint8_t *buf, size_t len, size_t *pos,
                        const uint8_t **out, size_t *out_len)
{
    if (*pos > len || len - *pos < 4)
        return false;
    uint32_t n = read_u32_be(buf + *pos);
    if ((size_t)n > len - *pos - 4)
        return false;
    *out = buf + *pos + 4;
    *out_len = (size_t)n;
    *pos += 4 + (size_t)n;
    return true;
}

static size_t write_string(uint8_t *out, size_t pos, const uint8_t *data, size_t len)
{
    write_u32_be(out + pos, (uint32_t)len);
    pos += 4;
    if (len > 0)
        memcpy(out + pos, data, len);
    return pos + len;
}

bool signet_agent_parse_request(const uint8_t *buf, size_t len, signet_agent_req_t *out)
{
    if (!buf || !out)
        return false;
    if (len < 5 || len > SIGNET_AGENT_MAX_MESSAGE)
        return false;

    uint32_t payload_len = read_u32_be(buf);
    if (payload_len < 1)
        return false;
    if ((size_t)payload_len != len - 4)
        return false;

    out->type = buf[4];
    out->payload = buf + 5;
    out->payload_len = (size_t)payload_len - 1;
    return true;
}

bool signet_agent_parse_sign_request(const signet_agent_req_t *req, signet_agent_sign_req_t *out)
{
    if (!req || !out)
        return false;
    if (req->type != SIGNET_AGENTC_SIGN_REQUEST)
        return false;
    if (!req->payload || req->payload_len > SIGNET_AGENT_MAX_MESSAGE)
        return false;

    size_t pos = 0;
    const uint8_t *key_blob = NULL;
    size_t key_blob_len = 0;
    const uint8_t *data = NULL;
    size_t data_len = 0;

    if (!read_string(req->payload, req->payload_len, &pos, &key_blob, &key_blob_len))
        return false;
    if (!read_string(req->payload, req->payload_len, &pos, &data, &data_len))
        return false;
    if (req->payload_len - pos < 4)
        return false;

    uint32_t flags = read_u32_be(req->payload + pos);
    pos += 4;
    if (pos != req->payload_len)
        return false;

    out->key_blob = key_blob;
    out->key_blob_len = key_blob_len;
    out->data = data;
    out->data_len = data_len;
    out->flags = flags;
    return true;
}

bool signet_agent_parse_sk_pubkey_blob(const uint8_t *blob, size_t len,
                                     signet_agent_sk_pubkey_t *out)
{
    if (!blob || !out)
        return false;
    if (len > SIGNET_AGENT_MAX_MESSAGE)
        return false;

    const size_t alg_len = sizeof(SIGNET_AGENT_SK_ALG) - 1;
    size_t pos = 0;
    const uint8_t *alg = NULL;
    size_t got_alg_len = 0;
    const uint8_t *pubkey = NULL;
    size_t pubkey_len = 0;
    const uint8_t *application = NULL;
    size_t application_len = 0;

    if (!read_string(blob, len, &pos, &alg, &got_alg_len))
        return false;
    if (got_alg_len != alg_len || memcmp(alg, SIGNET_AGENT_SK_ALG, alg_len) != 0)
        return false;
    if (!read_string(blob, len, &pos, &pubkey, &pubkey_len))
        return false;
    if (pubkey_len != 32)
        return false;
    if (!read_string(blob, len, &pos, &application, &application_len))
        return false;
    if (pos != len)
        return false;

    memcpy(out->pubkey, pubkey, 32);
    out->application = application;
    out->application_len = application_len;
    return true;
}

size_t signet_agent_build_failure(uint8_t *out, size_t cap)
{
    if (!out || cap < 5)
        return 0;
    static const uint8_t fail[5] = {0x00, 0x00, 0x00, 0x01, SIGNET_AGENT_FAILURE};
    memcpy(out, fail, sizeof(fail));
    return sizeof(fail);
}

size_t signet_agent_build_pubkey_blob(uint8_t *out, size_t cap,
                                    const uint8_t pubkey[32],
                                    const char *application)
{
    if (!out || !pubkey || !application)
        return 0;
    const size_t alg_len = sizeof(SIGNET_AGENT_SK_ALG) - 1;
    const size_t app_len = strlen(application);
    if (app_len > UINT32_MAX)
        return 0;
    const size_t total = 4 + alg_len + 4 + 32 + 4 + app_len;
    if (total > SIGNET_AGENT_MAX_MESSAGE || total > cap)
        return 0;

    size_t pos = 0;
    pos = write_string(out, pos, (const uint8_t *)SIGNET_AGENT_SK_ALG, alg_len);
    pos = write_string(out, pos, pubkey, 32);
    pos = write_string(out, pos, (const uint8_t *)application, app_len);
    return pos;
}

size_t signet_agent_build_identities_answer(uint8_t *out, size_t cap,
                                          const uint8_t *const *key_blobs,
                                          const size_t *key_blob_lens,
                                          const char *const *comments, size_t count)
{
    if (!out || !key_blobs || !key_blob_lens || !comments)
        return 0;
    if (count > SIGNET_AGENT_MAX_IDENTITIES)
        return 0;

    size_t total = 4 + 1 + 4;
    for (size_t i = 0; i < count; i++) {
        if (!key_blobs[i] || !comments[i])
            return 0;
        if (key_blob_lens[i] > SIGNET_AGENT_MAX_MESSAGE)
            return 0;
        size_t comment_len = strlen(comments[i]);
        if (comment_len > SIGNET_AGENT_MAX_MESSAGE)
            return 0;
        size_t add = 4 + key_blob_lens[i] + 4 + comment_len;
        if (add > SIGNET_AGENT_MAX_MESSAGE || total > SIGNET_AGENT_MAX_MESSAGE - add)
            return 0;
        total += add;
    }
    if (total > cap)
        return 0;

    size_t pos = 0;
    write_u32_be(out, (uint32_t)(total - 4));
    pos = 4;
    out[pos++] = SIGNET_AGENT_IDENTITIES_ANSWER;
    write_u32_be(out + pos, (uint32_t)count);
    pos += 4;
    for (size_t i = 0; i < count; i++) {
        pos = write_string(out, pos, key_blobs[i], key_blob_lens[i]);
        size_t comment_len = strlen(comments[i]);
        pos = write_string(out, pos, (const uint8_t *)comments[i], comment_len);
    }
    return pos;
}

size_t signet_agent_build_sk_signature_blob(uint8_t *out, size_t cap,
                                          const uint8_t sig64[64], uint8_t flags,
                                          uint32_t counter)
{
    if (!out || !sig64)
        return 0;
    const size_t alg_len = sizeof(SIGNET_AGENT_SK_ALG) - 1;
    const size_t total = 4 + alg_len + 4 + 64 + 1 + 4;
    if (total > SIGNET_AGENT_MAX_MESSAGE || total > cap)
        return 0;

    size_t pos = 0;
    pos = write_string(out, pos, (const uint8_t *)SIGNET_AGENT_SK_ALG, alg_len);
    pos = write_string(out, pos, sig64, 64);
    out[pos++] = flags;
    write_u32_be(out + pos, counter);
    pos += 4;
    return pos;
}

size_t signet_agent_build_sign_response(uint8_t *out, size_t cap,
                                      const uint8_t *sig_blob, size_t sig_blob_len)
{
    if (!out || !sig_blob)
        return 0;
    if (sig_blob_len > UINT32_MAX)
        return 0;
    if (sig_blob_len > SIGNET_AGENT_MAX_MESSAGE - 9)
        return 0;
    const size_t total = 9 + sig_blob_len;
    if (total > cap)
        return 0;

    write_u32_be(out, (uint32_t)(total - 4));
    out[4] = SIGNET_AGENT_SIGN_RESPONSE;
    write_u32_be(out + 5, (uint32_t)sig_blob_len);
    if (sig_blob_len > 0)
        memcpy(out + 9, sig_blob, sig_blob_len);
    return total;
}
