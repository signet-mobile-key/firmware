#include "signet_agent_session.h"

#include <string.h>

#define SIGNET_AGENT_HID_TIMEOUT_MS 1000u
#define SIGNET_AGENT_CTAP_MAX_PAYLOAD 1024u
/* 1 initial report (57 useful bytes) + 17 continuation reports (59 bytes each)
 * covers the bounded 1024-byte CTAP payload. */
#define SIGNET_AGENT_MAX_REPORTS 18u

_Static_assert(1u + ((SIGNET_AGENT_CTAP_MAX_PAYLOAD - 57u + 58u) / 59u) <=
                   SIGNET_AGENT_MAX_REPORTS,
               "CTAPHID report bound too small");
_Static_assert(SIGNET_AGENT_CTAP_MAX_PAYLOAD <= SIGNET_CTAPHID_MAX_PAYLOAD,
               "CTAP payload bound exceeds CTAPHID payload limit");

typedef enum {
    XFER_OK = 0,
    XFER_TRANSPORT,
    XFER_HID_ERROR,
    XFER_PROTOCOL
} xfer_result_t;

/* File-scope scratch keeps the HTTP server task stack small. The runtime
 * serializes agent operations with the portal busy guard. */
static signet_ctaphid_report_t s_tx_reports[SIGNET_AGENT_MAX_REPORTS];
static uint8_t s_ctap_request[SIGNET_AGENT_CTAP_MAX_PAYLOAD];
static uint8_t s_ctap_response[SIGNET_AGENT_CTAP_MAX_PAYLOAD];
static uint8_t s_identity_storage[SIGNET_AGENT_MAX_RESIDENTS][160];

static uint32_t read_u32_be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void emit_phase(signet_agent_session_t *s, signet_agent_phase_t phase)
{
    if (s->on_phase != NULL) {
        s->on_phase(s->phase_ctx, phase);
    }
}

static bool write_failure(uint8_t *resp, size_t resp_cap, size_t *resp_len)
{
    size_t n = signet_agent_build_failure(resp, resp_cap);
    *resp_len = n;
    return n != 0;
}

static void reset_channel_and_cache(signet_agent_session_t *s)
{
    s->cid = 0;
    s->cid_valid = false;
    s->residents_loaded = false;
    s->resident_count = 0;
}

static bool hid_send_report(signet_agent_session_t *s, const uint8_t report[64])
{
    return s->hid->send(s->hid_ctx, report, SIGNET_AGENT_HID_TIMEOUT_MS);
}

static bool hid_recv_report(signet_agent_session_t *s, uint8_t report[64],
                            uint32_t timeout_ms)
{
    return s->hid->recv(s->hid_ctx, report, timeout_ms);
}

static bool ensure_channel(signet_agent_session_t *s)
{
    if (s->cid_valid) {
        return true;
    }
    if (s->hid == NULL || s->hid->send == NULL || s->hid->recv == NULL) {
        emit_phase(s, SIGNET_AGENT_PHASE_WAIT_KEY);
        return false;
    }

    uint8_t nonce[8];
    uint32_t counter = s->nonce_counter++;
    nonce[0] = 0;
    nonce[1] = 0;
    nonce[2] = 0;
    nonce[3] = 0;
    nonce[4] = (uint8_t)(counter >> 24);
    nonce[5] = (uint8_t)(counter >> 16);
    nonce[6] = (uint8_t)(counter >> 8);
    nonce[7] = (uint8_t)counter;

    signet_ctaphid_report_t reports[1];
    size_t report_count = signet_ctaphid_build_reports(
        reports, 1, SIGNET_CTAPHID_BROADCAST_CID, SIGNET_CTAPHID_CMD_INIT,
        nonce, sizeof(nonce));
    if (report_count != 1 || !hid_send_report(s, reports[0].report)) {
        reset_channel_and_cache(s);
        emit_phase(s, SIGNET_AGENT_PHASE_WAIT_KEY);
        return false;
    }

    signet_ctaphid_rx_t rx;
    signet_ctaphid_rx_reset(&rx);
    uint8_t payload[32];
    size_t payload_len = 0;
    uint8_t report[64];
    for (;;) {
        if (!hid_recv_report(s, report, SIGNET_AGENT_HID_TIMEOUT_MS)) {
            reset_channel_and_cache(s);
            emit_phase(s, SIGNET_AGENT_PHASE_WAIT_KEY);
            return false;
        }
        if (read_u32_be(report) != SIGNET_CTAPHID_BROADCAST_CID) {
            reset_channel_and_cache(s);
            emit_phase(s, SIGNET_AGENT_PHASE_WAIT_KEY);
            return false;
        }
        int rc = signet_ctaphid_rx_feed(&rx, report, payload, sizeof(payload),
                                      &payload_len);
        if (rc < 0) {
            reset_channel_and_cache(s);
            emit_phase(s, SIGNET_AGENT_PHASE_WAIT_KEY);
            return false;
        }
        if (rc == 0) {
            continue;
        }
        if (rx.cmd == SIGNET_CTAPHID_CMD_KEEPALIVE) {
            continue;
        }
        if (rx.cmd == SIGNET_CTAPHID_CMD_INIT) {
            break;
        }
        reset_channel_and_cache(s);
        emit_phase(s, SIGNET_AGENT_PHASE_WAIT_KEY);
        return false;
    }

    uint32_t assigned_cid = 0;
    if (!signet_ctaphid_parse_init_response(payload, payload_len, nonce,
                                          &assigned_cid)) {
        reset_channel_and_cache(s);
        emit_phase(s, SIGNET_AGENT_PHASE_WAIT_KEY);
        return false;
    }
    s->cid = assigned_cid;
    s->cid_valid = true;
    return true;
}

static xfer_result_t ctaphid_exchange(signet_agent_session_t *s, uint8_t cmd,
                                      const uint8_t *msg, size_t msg_len,
                                      uint8_t *resp, size_t resp_cap,
                                      size_t *resp_len, uint32_t recv_timeout_ms,
                                      bool *saw_response)
{
    *resp_len = 0;
    if (s->hid == NULL || s->hid->send == NULL || s->hid->recv == NULL) {
        reset_channel_and_cache(s);
        return XFER_TRANSPORT;
    }

    size_t report_count = signet_ctaphid_build_reports(
        s_tx_reports, SIGNET_AGENT_MAX_REPORTS, s->cid, cmd, msg, msg_len);
    if (report_count == 0) {
        return XFER_PROTOCOL;
    }
    for (size_t i = 0; i < report_count; i++) {
        if (!hid_send_report(s, s_tx_reports[i].report)) {
            reset_channel_and_cache(s);
            return XFER_TRANSPORT;
        }
    }

    signet_ctaphid_rx_t rx;
    signet_ctaphid_rx_reset(&rx);
    for (;;) {
        uint8_t report[64];
        if (!hid_recv_report(s, report, recv_timeout_ms)) {
            reset_channel_and_cache(s);
            return XFER_TRANSPORT;
        }
        if (read_u32_be(report) != s->cid) {
            return XFER_PROTOCOL;
        }
        int rc = signet_ctaphid_rx_feed(&rx, report, resp, resp_cap, resp_len);
        if (rc < 0) {
            return XFER_PROTOCOL;
        }
        if (rc == 0) {
            continue;
        }
        if (rx.cmd == SIGNET_CTAPHID_CMD_KEEPALIVE) {
            continue;
        }
        if (rx.cmd == SIGNET_CTAPHID_CMD_ERROR) {
            return XFER_HID_ERROR;
        }
        if (rx.cmd == SIGNET_CTAPHID_CMD_CBOR) {
            if (saw_response != NULL) {
                *saw_response = true;
            }
            return XFER_OK;
        }
        return XFER_PROTOCOL;
    }
}

static void emit_exchange_failure(signet_agent_session_t *s, xfer_result_t result,
                                  bool saw_response)
{
    if (result == XFER_TRANSPORT) {
        emit_phase(s, saw_response ? SIGNET_AGENT_PHASE_ERROR
                                   : SIGNET_AGENT_PHASE_WAIT_KEY);
    } else {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
    }
}

static bool load_residents(signet_agent_session_t *s, bool *saw_response)
{
    uint8_t *request = s_ctap_request;
    uint8_t *response = s_ctap_response;
    size_t response_len = 0;

    size_t request_len = signet_ctap2_build_cred_mgmt_get_metadata(
        request, sizeof(s_ctap_request));
    if (request_len == 0) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return false;
    }
    xfer_result_t result = ctaphid_exchange(
        s, SIGNET_CTAPHID_CMD_CBOR, request, request_len, response,
        sizeof(s_ctap_response), &response_len, SIGNET_AGENT_HID_TIMEOUT_MS,
        saw_response);
    if (result != XFER_OK) {
        emit_exchange_failure(s, result, saw_response ? *saw_response : false);
        return false;
    }
    if (signet_ctap2_response_status(response, response_len) != SIGNET_CTAP2_OK) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return false;
    }
    signet_ctap2_cred_metadata_t metadata;
    if (!signet_ctap2_parse_cred_metadata(response, response_len, &metadata)) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return false;
    }
    if (metadata.existing_rks == 0) {
        s->resident_count = 0;
        s->residents_loaded = true;
        return true;
    }

    uint8_t rp_hash[32];
    static const uint8_t ssh_rp[] = {'s', 's', 'h', ':'};
    if (s->sha256 == NULL ||
        !s->sha256(ssh_rp, sizeof(ssh_rp), rp_hash)) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return false;
    }

    request_len = signet_ctap2_build_cred_mgmt_enumerate_begin(
        request, sizeof(s_ctap_request), rp_hash);
    if (request_len == 0) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return false;
    }
    response_len = 0;
    result = ctaphid_exchange(s, SIGNET_CTAPHID_CMD_CBOR, request, request_len,
                              response, sizeof(s_ctap_response), &response_len,
                              SIGNET_AGENT_HID_TIMEOUT_MS, saw_response);
    if (result != XFER_OK) {
        emit_exchange_failure(s, result, saw_response ? *saw_response : false);
        return false;
    }
    uint8_t status = signet_ctap2_response_status(response, response_len);
    if (status == SIGNET_CTAP2_ERR_NO_CREDENTIALS) {
        s->resident_count = 0;
        s->residents_loaded = true;
        return true;
    }
    if (status != SIGNET_CTAP2_OK) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return false;
    }

    size_t count = 0;
    uint32_t max_rounds = 512;
    if (metadata.existing_rks < 256) {
        max_rounds = metadata.existing_rks + 1;
    }
    for (uint32_t round = 0; round < max_rounds; round++) {
        request_len = signet_ctap2_build_cred_mgmt_enumerate_next(
            request, sizeof(s_ctap_request));
        if (request_len == 0) {
            emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
            return false;
        }
        response_len = 0;
        result = ctaphid_exchange(s, SIGNET_CTAPHID_CMD_CBOR, request,
                                  request_len, response,
                                  sizeof(s_ctap_response), &response_len,
                                  SIGNET_AGENT_HID_TIMEOUT_MS, saw_response);
        if (result != XFER_OK) {
            emit_exchange_failure(s, result,
                                  saw_response ? *saw_response : false);
            return false;
        }
        signet_ctap2_resident_t entry;
        int parsed = signet_ctap2_parse_enumerate_response(
            response, response_len, &entry);
        if (parsed < 0) {
            emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
            return false;
        }
        if (parsed == 0) {
            s->resident_count = count;
            s->residents_loaded = true;
            return true;
        }
        bool eligible = entry.rp_id[0] == '\0' ||
                        strcmp(entry.rp_id, "ssh:") == 0;
        if (!eligible) {
            continue;
        }
        if (count >= SIGNET_AGENT_MAX_RESIDENTS) {
            /* More than the bounded cache can track: cap and stop. */
            s->resident_count = count;
            s->residents_loaded = true;
            return true;
        }
        s->residents[count++] = entry;
    }
    emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
    return false;
}

static bool ensure_residents(signet_agent_session_t *s, bool *saw_response)
{
    if (!ensure_channel(s)) {
        return false;
    }
    if (s->residents_loaded) {
        return true;
    }
    return load_residents(s, saw_response);
}

static bool application_matches_resident(const signet_agent_sk_pubkey_t *key,
                                         const signet_ctap2_resident_t *resident)
{
    const uint8_t *application = key->application;
    size_t application_len = key->application_len;
    if (application == NULL || application_len == 0) {
        application = (const uint8_t *)"ssh:";
        application_len = 4;
    }
    const char *rp = resident->rp_id[0] != '\0' ? resident->rp_id : "ssh:";
    size_t rp_len = strlen(rp);
    return rp_len == application_len &&
           memcmp(rp, application, application_len) == 0;
}

static bool find_resident(const signet_agent_session_t *s,
                          const signet_agent_sk_pubkey_t *key, size_t *index)
{
    for (size_t i = 0; i < s->resident_count; i++) {
        const signet_ctap2_resident_t *resident = &s->residents[i];
        if (memcmp(resident->pubkey, key->pubkey, 32) == 0 &&
            application_matches_resident(key, resident)) {
            *index = i;
            return true;
        }
    }
    return false;
}

static bool handle_identities(signet_agent_session_t *s, uint8_t *resp,
                              size_t resp_cap, size_t *resp_len)
{
    bool saw_response = false;
    if (!ensure_residents(s, &saw_response)) {
        return write_failure(resp, resp_cap, resp_len);
    }

    const uint8_t *blobs[SIGNET_AGENT_MAX_RESIDENTS];
    size_t blob_lens[SIGNET_AGENT_MAX_RESIDENTS];
    const char *comments[SIGNET_AGENT_MAX_RESIDENTS];
    for (size_t i = 0; i < s->resident_count; i++) {
        const char *app = s->residents[i].rp_id[0] != '\0'
                              ? s->residents[i].rp_id
                              : "ssh:";
        size_t len = signet_agent_build_pubkey_blob(
            s_identity_storage[i], sizeof(s_identity_storage[i]),
            s->residents[i].pubkey, app);
        if (len == 0) {
            emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
            return write_failure(resp, resp_cap, resp_len);
        }
        blobs[i] = s_identity_storage[i];
        blob_lens[i] = len;
        comments[i] = "signet-yubikey";
    }
    size_t len = signet_agent_build_identities_answer(
        resp, resp_cap, blobs, blob_lens, comments, s->resident_count);
    if (len == 0) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }
    *resp_len = len;
    emit_phase(s, SIGNET_AGENT_PHASE_IDLE);
    return true;
}

static bool handle_sign(signet_agent_session_t *s, const signet_agent_req_t *req,
                        uint8_t *resp, size_t resp_cap, size_t *resp_len)
{
    signet_agent_sign_req_t sign_req;
    signet_agent_sk_pubkey_t key;
    if (!signet_agent_parse_sign_request(req, &sign_req) ||
        !signet_agent_parse_sk_pubkey_blob(sign_req.key_blob,
                                         sign_req.key_blob_len, &key)) {
        emit_phase(s, SIGNET_AGENT_PHASE_IDLE);
        return write_failure(resp, resp_cap, resp_len);
    }

    bool saw_response = false;
    if (!ensure_residents(s, &saw_response)) {
        return write_failure(resp, resp_cap, resp_len);
    }
    size_t resident_index = 0;
    if (!find_resident(s, &key, &resident_index)) {
        s->residents_loaded = false;
        s->resident_count = 0;
        if (!ensure_channel(s) || !load_residents(s, &saw_response)) {
            return write_failure(resp, resp_cap, resp_len);
        }
        if (!find_resident(s, &key, &resident_index)) {
            emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
            return write_failure(resp, resp_cap, resp_len);
        }
    }

    char rp_id[64];
    if (key.application_len >= sizeof(rp_id) ||
        (key.application_len > 0 &&
         memchr(key.application, '\0', key.application_len) != NULL)) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }
    if (key.application_len == 0) {
        memcpy(rp_id, "ssh:", 5);
    } else {
        memcpy(rp_id, key.application, key.application_len);
        rp_id[key.application_len] = '\0';
    }

    uint8_t client_data_hash[32];
    if (s->sha256 == NULL ||
        !s->sha256(sign_req.data, sign_req.data_len, client_data_hash)) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }

    uint8_t *request = s_ctap_request;
    uint8_t *response = s_ctap_response;
    size_t request_len = signet_ctap2_build_get_assertion(
        request, sizeof(s_ctap_request), rp_id, client_data_hash,
        s->residents[resident_index].credential_id,
        s->residents[resident_index].credential_id_len, true);
    if (request_len == 0) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }

    size_t response_len = 0;
    emit_phase(s, SIGNET_AGENT_PHASE_WAIT_TOUCH);
    xfer_result_t result = ctaphid_exchange(
        s, SIGNET_CTAPHID_CMD_CBOR, request, request_len, response,
        sizeof(s_ctap_response), &response_len, SIGNET_AGENT_TOUCH_TIMEOUT_MS,
        &saw_response);
    if (result != XFER_OK) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }
    if (signet_ctap2_response_status(response, response_len) != SIGNET_CTAP2_OK) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }
    signet_ctap2_assertion_t assertion;
    if (!signet_ctap2_parse_get_assertion(response, response_len, &assertion)) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }

    /* Reuse the CTAP response buffer for the bounded signature blob. */
    size_t sig_blob_len = signet_agent_build_sk_signature_blob(
        response, sizeof(s_ctap_response), assertion.signature, assertion.flags,
        assertion.sign_count);
    if (sig_blob_len == 0) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }
    size_t out_len = signet_agent_build_sign_response(resp, resp_cap, response,
                                                    sig_blob_len);
    if (out_len == 0) {
        emit_phase(s, SIGNET_AGENT_PHASE_ERROR);
        return write_failure(resp, resp_cap, resp_len);
    }
    *resp_len = out_len;
    emit_phase(s, SIGNET_AGENT_PHASE_SIGNED);
    return true;
}

void signet_agent_session_init(signet_agent_session_t *s,
                             const signet_hid_transport_ops_t *hid,
                             void *hid_ctx, signet_sha256_fn sha256,
                             signet_agent_phase_fn on_phase, void *phase_ctx)
{
    if (s == NULL) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->hid = hid;
    s->hid_ctx = hid_ctx;
    s->sha256 = sha256;
    s->on_phase = on_phase;
    s->phase_ctx = phase_ctx;
}

void signet_agent_session_usb_reset(signet_agent_session_t *s)
{
    if (s == NULL) {
        return;
    }
    reset_channel_and_cache(s);
    memset(s->residents, 0, sizeof(s->residents));
}

bool signet_agent_session_handle(signet_agent_session_t *s,
                               const uint8_t *req, size_t req_len,
                               uint8_t *resp, size_t resp_cap,
                               size_t *resp_len)
{
    if (s == NULL || resp == NULL || resp_len == NULL) {
        return false;
    }
    *resp_len = 0;
    if (resp_cap < 5) {
        return false;
    }

    signet_agent_req_t parsed;
    if (!signet_agent_parse_request(req, req_len, &parsed)) {
        emit_phase(s, SIGNET_AGENT_PHASE_IDLE);
        return write_failure(resp, resp_cap, resp_len);
    }
    if (parsed.type == SIGNET_AGENTC_REQUEST_IDENTITIES) {
        return handle_identities(s, resp, resp_cap, resp_len);
    }
    if (parsed.type == SIGNET_AGENTC_SIGN_REQUEST) {
        return handle_sign(s, &parsed, resp, resp_cap, resp_len);
    }
    emit_phase(s, SIGNET_AGENT_PHASE_IDLE);
    return write_failure(resp, resp_cap, resp_len);
}
