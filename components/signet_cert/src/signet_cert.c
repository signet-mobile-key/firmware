/*
 * signet_cert: ACME v2 DNS-01 certificate manager for Signet One.
 *
 * The node requests a certificate for the MagicDNS name advertised in
 * MapResponse.DNSConfig.CertDomains. The _acme-challenge TXT record is
 * published by the control server through MicroLink's /machine/set-dns
 * (Headscale dns.challenge.provider or Tailscale ts.net).
 */
#include "signet_cert.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "sdkconfig.h"

#include "mbedtls/base64.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecp.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/x509_csr.h"

#include "cJSON.h"
#include "signet_cert_logic.h"
#include "signet_cert_store.h"
#include "signet_vpn.h"

static const char *TAG = "signet_cert";

static long civil_to_epoch(int year, int mon, int day, int hour, int min, int sec);

/* Preserved certificate NVS namespace/keys are defined in signet_cert_store.c
 * and remain unchanged for existing devices. */
#define CERT_MAX 8192
#define KEY_MAX 1024
#define DOMAIN_MAX 128
#define URL_MAX 512
#define NONCE_MAX 256
#define RESP_MAX 16384
#define RENEW_MARGIN_S (30L * 24L * 60L * 60L)
#define TIME_VALID_AFTER 1700000000L
#define JWS_PROT_MAX 1200
#define JWS_PAYLOAD_MAX 2048
#define JWS_MSG_MAX 3500

#ifndef CONFIG_SIGNET_CERT_ACME_DIRECTORY
#define CONFIG_SIGNET_CERT_ACME_DIRECTORY "https://acme-v02.api.letsencrypt.org/directory"
#endif

typedef enum {
    ACME_OK = 0,
    ACME_ERR = -1,
} acme_status_t;

typedef struct {
    int status;
    char *body;
    size_t len;
    char nonce[NONCE_MAX];
    char location[URL_MAX];
} http_res_t;

typedef struct {
    char nonce[NONCE_MAX];
    char location[URL_MAX];
    bool invalid;
} header_ctx_t;

typedef struct {
    char directory[URL_MAX];
    char new_nonce_url[URL_MAX];
    char new_account_url[URL_MAX];
    char new_order_url[URL_MAX];
    char acct_url[URL_MAX];
    char nonce[NONCE_MAX];
    bool has_nonce;
    mbedtls_pk_context acct_key;
    mbedtls_pk_context cert_key;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
} acme_ctx_t;

static SemaphoreHandle_t s_mutex;
static SemaphoreHandle_t s_worker_done;
static SemaphoreHandle_t s_task_done;
static TaskHandle_t s_task;
static bool s_task_started;
static volatile bool s_enabled;
static volatile bool s_quiescing;
static signet_cert_phase_t s_phase = SIGNET_CERT_DISABLED;
static char s_error[192];
static char s_cert[CERT_MAX];
static size_t s_cert_len;
static char s_key[KEY_MAX];
static size_t s_key_len;
static char s_domain[DOMAIN_MAX];
static long s_not_after;
static uint32_t s_generation;

static void lock_init(void)
{
    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    if (!s_worker_done) s_worker_done = xSemaphoreCreateBinary();
    if (!s_task_done) s_task_done = xSemaphoreCreateBinary();
}

static bool cert_stopping(void)
{
    return !s_enabled || s_quiescing;
}

static void cert_set_phase(signet_cert_phase_t phase, const char *err)
{
    char clean[192];
    signet_cert_sanitize_text(clean, sizeof clean, err ? err : "");
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool changed = (s_phase != phase);
    s_phase = phase;
    snprintf(s_error, sizeof s_error, "%s", clean);
    if (s_mutex) xSemaphoreGive(s_mutex);
    if (changed) ESP_LOGI(TAG, "certificate state: %s%s%s",
                          signet_cert_phase_name(phase), clean[0] ? " (" : "",
                          clean[0] ? clean : "");
}

const char *signet_cert_phase_name(signet_cert_phase_t phase)
{
    switch (phase) {
    case SIGNET_CERT_DISABLED: return "disabled";
    case SIGNET_CERT_WAITING_VPN: return "waiting for VPN";
    case SIGNET_CERT_WAITING_DOMAIN: return "waiting for CertDomains";
    case SIGNET_CERT_SYNCING_TIME: return "syncing time";
    case SIGNET_CERT_REQUESTING: return "requesting";
    case SIGNET_CERT_READY: return "ready";
    case SIGNET_CERT_ERROR: return "error";
    }
    return "unknown";
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    if (evt->event_id != HTTP_EVENT_ON_HEADER || !evt->user_data) return ESP_OK;
    header_ctx_t *hc = (header_ctx_t *)evt->user_data;
    if (!evt->header_key || !evt->header_value) return ESP_OK;
    if (strcasecmp(evt->header_key, "replay-nonce") == 0) {
        if (strlen(evt->header_value) >= sizeof hc->nonce) {
            hc->invalid = true;
            hc->nonce[0] = '\0';
        } else {
            snprintf(hc->nonce, sizeof hc->nonce, "%s", evt->header_value);
        }
    } else if (strcasecmp(evt->header_key, "location") == 0) {
        if (strlen(evt->header_value) >= sizeof hc->location) {
            hc->invalid = true;
            hc->location[0] = '\0';
        } else {
            snprintf(hc->location, sizeof hc->location, "%s", evt->header_value);
        }
    }
    return ESP_OK;
}

/* Perform a single HTTPS request and collect the response body and headers.
 * Returns 0 on transport success (HTTP status is in out->status), -1 on a
 * transport/client error. */
static int http_do(const char *method, const char *url, const char *body,
                   const char *content_type, const char *accept, http_res_t *out)
{
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (cert_stopping()) return -1;
    /* Every ACME request, including directory/order/challenge URLs supplied
     * by the server, must be HTTPS; never follow plaintext or non-HTTP URLs. */
    if (!signet_cert_url_https_ok(url, URL_MAX - 1)) return -1;

    header_ctx_t hc;
    memset(&hc, 0, sizeof hc);
    esp_http_client_config_t cfg = {
        .url = url,
        .method = (method && strcmp(method, "POST") == 0) ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms = 20000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = http_event_handler,
        .user_data = &hc,
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
        .disable_auto_redirect = true,
        .user_agent = "Signet-One/0.2.0",
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return -1;

    if (content_type) esp_http_client_set_header(client, "Content-Type", content_type);
    if (accept) esp_http_client_set_header(client, "Accept", accept);

    size_t blen = body ? strlen(body) : 0;
    if (esp_http_client_open(client, (int)blen) != ESP_OK) {
        esp_http_client_cleanup(client);
        return -1;
    }
    if (blen > 0) {
        size_t off = 0;
        while (off < blen) {
            int n = esp_http_client_write(client, body + off, (int)(blen - off));
            if (n <= 0) {
                esp_http_client_close(client);
                esp_http_client_cleanup(client);
                return -1;
            }
            off += (size_t)n;
        }
    }
    (void)esp_http_client_fetch_headers(client);
    out->status = esp_http_client_get_status_code(client);

    char chunk[512];
    char *buf = NULL;
    size_t len = 0;
    for (;;) {
        int n = esp_http_client_read(client, chunk, sizeof chunk);
        if (n <= 0) break;
        if (len + (size_t)n + 1 > RESP_MAX) {
            free(buf);
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return -1;
        }
        char *nb = realloc(buf, len + (size_t)n + 1);
        if (!nb) {
            free(buf);
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return -1;
        }
        buf = nb;
        memcpy(buf + len, chunk, (size_t)n);
        len += (size_t)n;
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (hc.invalid) {
        free(buf);
        return -1;
    }
    if (buf) buf[len] = '\0';
    out->body = buf;
    out->len = len;
    snprintf(out->nonce, sizeof out->nonce, "%s", hc.nonce);
    snprintf(out->location, sizeof out->location, "%s", hc.location);
    return 0;
}

static void http_res_free(http_res_t *r)
{
    free(r->body);
    memset(r, 0, sizeof *r);
}

static void set_err(char *err, size_t cap, const char *fmt, ...)
{
    if (!err || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

static void acme_http_error(char *err, size_t cap, const char *what, const http_res_t *r)
{
    char detail[120] = "";
    if (r->body && r->body[0]) {
        cJSON *root = cJSON_Parse(r->body);
        if (root) {
            cJSON *d = cJSON_GetObjectItem(root, "detail");
            cJSON *t = cJSON_GetObjectItem(root, "type");
            const char *s = (cJSON_IsString(d) && d->valuestring) ? d->valuestring :
                            ((cJSON_IsString(t) && t->valuestring) ? t->valuestring : NULL);
            if (s) {
                char clean[100];
                signet_cert_sanitize_text(clean, sizeof clean, s);
                snprintf(detail, sizeof detail, ": %s", clean);
            }
            cJSON_Delete(root);
        }
    }
    set_err(err, cap, "%s failed (HTTP %d)%s", what, r->status, detail);
}

static bool copy_https_url(char *dst, size_t cap, const char *src)
{
    if (!dst || cap < 2 || !signet_cert_url_https_ok(src, cap - 1)) return false;
    size_t n = strlen(src);
    memcpy(dst, src, n + 1);
    return true;
}

static int b64url_encode(const uint8_t *in, size_t len, char *out, size_t cap)
{
    if (!out || cap < 4 * ((len + 2) / 3) + 2) return -1;
    size_t olen = 0;
    if (mbedtls_base64_encode((unsigned char *)out, cap, &olen, in, len) != 0) return -1;
    for (size_t i = 0; i < olen; i++) {
        if (out[i] == '+') out[i] = '-';
        else if (out[i] == '/') out[i] = '_';
        else if (out[i] == '=') { out[i] = '\0'; return (int)i; }
    }
    out[olen] = '\0';
    return (int)olen;
}

static int b64url_encode_str(const char *s, char *out, size_t cap)
{
    return b64url_encode((const uint8_t *)s, strlen(s), out, cap);
}

static int sha256_b64url(const char *s, char *out, size_t cap)
{
    uint8_t digest[32];
    mbedtls_sha256((const unsigned char *)s, strlen(s), digest, 0);
    return b64url_encode(digest, sizeof digest, out, cap);
}

static int key_coords_b64(const mbedtls_pk_context *pk, char *xb64, size_t xcap,
                          char *yb64, size_t ycap)
{
    if (mbedtls_pk_get_type(pk) != MBEDTLS_PK_ECKEY &&
        mbedtls_pk_get_type(pk) != MBEDTLS_PK_ECDSA) return -1;
    mbedtls_ecp_keypair *ec = mbedtls_pk_ec(*pk);
    if (!ec) return -1;
    mbedtls_ecp_group grp;
    mbedtls_ecp_point Q;
    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&Q);
    uint8_t point[65];
    size_t point_len = 0;
    int ret = mbedtls_ecp_export(ec, &grp, NULL, &Q);
    if (ret == 0) {
        ret = mbedtls_ecp_point_write_binary(&grp, &Q, MBEDTLS_ECP_PF_UNCOMPRESSED,
                                             &point_len, point, sizeof point);
    }
    mbedtls_ecp_point_free(&Q);
    mbedtls_ecp_group_free(&grp);
    if (ret != 0 || point_len != 65 || point[0] != 0x04) return -1;
    const uint8_t *x = point + 1;
    const uint8_t *y = point + 33;
    if (b64url_encode(x, 32, xb64, xcap) < 0) return -1;
    if (b64url_encode(y, 32, yb64, ycap) < 0) return -1;
    return 0;
}

static bool cert_key_matches(const char *cert_pem, size_t cert_len,
                             const char *key_pem, size_t key_len)
{
    mbedtls_x509_crt crt;
    mbedtls_pk_context pk;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_x509_crt_init(&crt);
    mbedtls_pk_init(&pk);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    bool match = false;
    /* Preserved DRBG personalization literal; keep RNG behavior stable. */
    static const char pers[] = "mira_cert_pair";
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                              (const unsigned char *)pers, sizeof pers - 1) == 0 &&
        mbedtls_x509_crt_parse(&crt, (const unsigned char *)cert_pem, cert_len) == 0 &&
        mbedtls_pk_parse_key(&pk, (const unsigned char *)key_pem, key_len,
                             NULL, 0, mbedtls_ctr_drbg_random, &drbg) == 0) {
        char cx[64], cy[64], kx[64], ky[64];
        if (key_coords_b64(&crt.pk, cx, sizeof cx, cy, sizeof cy) == 0 &&
            key_coords_b64(&pk, kx, sizeof kx, ky, sizeof ky) == 0) {
            match = strcmp(cx, kx) == 0 && strcmp(cy, ky) == 0;
        }
    }
    mbedtls_pk_free(&pk);
    mbedtls_x509_crt_free(&crt);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return match;
}

static bool cert_crt_matches_key(const mbedtls_x509_crt *crt, const mbedtls_pk_context *pk)
{
    char cx[64], cy[64], kx[64], ky[64];
    if (key_coords_b64(&crt->pk, cx, sizeof cx, cy, sizeof cy) != 0) return false;
    if (key_coords_b64(pk, kx, sizeof kx, ky, sizeof ky) != 0) return false;
    return strcmp(cx, kx) == 0 && strcmp(cy, ky) == 0;
}

/* Require the leaf SAN to name the requested domain and enforce validity
 * against authenticated time when time is already known. */
static bool cert_crt_checks(const mbedtls_x509_crt *crt, const char *domain, long now,
                            const char **why)
{
    if (!crt || !domain || !signet_cert_domain_ok(domain)) {
        if (why) *why = "invalid domain";
        return false;
    }
    bool san_match = false;
    const mbedtls_x509_sequence *cur = &crt->subject_alt_names;
    while (cur) {
        mbedtls_x509_subject_alternative_name san;
        memset(&san, 0, sizeof san);
        if (mbedtls_x509_parse_subject_alt_name(&cur->buf, &san) == 0) {
            if (san.type == MBEDTLS_X509_SAN_DNS_NAME && san.san.unstructured_name.p) {
                size_t dl = strlen(domain);
                if (san.san.unstructured_name.len == dl) {
                    bool eq = true;
                    for (size_t i = 0; i < dl; i++) {
                        if (tolower((unsigned char)san.san.unstructured_name.p[i]) !=
                            tolower((unsigned char)domain[i])) {
                            eq = false;
                            break;
                        }
                    }
                    if (eq) san_match = true;
                }
            }
            mbedtls_x509_free_subject_alt_name(&san);
        }
        cur = cur->next;
    }
    if (!san_match) {
        if (why) *why = "certificate SAN does not match domain";
        return false;
    }
    long nb = civil_to_epoch(crt->valid_from.year, crt->valid_from.mon,
                             crt->valid_from.day, crt->valid_from.hour,
                             crt->valid_from.min, crt->valid_from.sec);
    long na = civil_to_epoch(crt->valid_to.year, crt->valid_to.mon,
                             crt->valid_to.day, crt->valid_to.hour,
                             crt->valid_to.min, crt->valid_to.sec);
    if (na <= TIME_VALID_AFTER) {
        if (why) *why = "invalid certificate validity";
        return false;
    }
    if (now >= TIME_VALID_AFTER) {
        if (nb > now + 300) {
            if (why) *why = "certificate not yet valid";
            return false;
        }
        if (na <= now + 60) {
            if (why) *why = "certificate expired";
            return false;
        }
    }
    return true;
}

static int acct_thumbprint(const acme_ctx_t *a, char out[64])
{
    char x[64], y[64];
    if (key_coords_b64(&a->acct_key, x, sizeof x, y, sizeof y) != 0) return -1;
    char jwk[256];
    snprintf(jwk, sizeof jwk,
             "{\"crv\":\"P-256\",\"kty\":\"EC\",\"x\":\"%s\",\"y\":\"%s\"}", x, y);
    return sha256_b64url(jwk, out, 64) < 0 ? -1 : 0;
}

/* Convert a DER ECDSA signature to the fixed 64-byte JWS R||S form. */
static int ecdsa_der_to_raw64(const uint8_t *der, size_t der_len, uint8_t out[64])
{
    if (!der || der_len < 8 || der[0] != 0x30) return -1;
    size_t pos = 1;
    size_t seq_len;
    if (der[pos] & 0x80) {
        size_t n = der[pos++] & 0x7f;
        if (n == 0 || n > 2 || pos + n > der_len) return -1;
        seq_len = 0;
        for (size_t i = 0; i < n; i++) seq_len = (seq_len << 8) | der[pos++];
    } else {
        seq_len = der[pos++];
    }
    if (pos + seq_len > der_len) return -1;

    memset(out, 0, 64);
    for (int part = 0; part < 2; part++) {
        if (pos >= der_len || der[pos++] != 0x02) return -1;
        if (pos >= der_len) return -1;
        size_t ilen = der[pos++];
        if (ilen & 0x80) {
            size_t n = ilen & 0x7f;
            if (n == 0 || n > 2 || pos + n > der_len) return -1;
            ilen = 0;
            for (size_t i = 0; i < n; i++) ilen = (ilen << 8) | der[pos++];
        }
        if (pos + ilen > der_len || ilen == 0) return -1;
        const uint8_t *ip = der + pos;
        pos += ilen;
        while (ilen > 0 && *ip == 0) { ip++; ilen--; }
        if (ilen > 32) return -1;
        memcpy(out + part * 32 + (32 - ilen), ip, ilen);
    }
    return 0;
}

static void acme_ctx_init(acme_ctx_t *a)
{
    memset(a, 0, sizeof *a);
    mbedtls_pk_init(&a->acct_key);
    mbedtls_pk_init(&a->cert_key);
    mbedtls_entropy_init(&a->entropy);
    mbedtls_ctr_drbg_init(&a->drbg);
    /* Preserved DRBG personalization literal; keep RNG behavior stable. */
    const char *pers = "mira_cert_acme";
    if (mbedtls_ctr_drbg_seed(&a->drbg, mbedtls_entropy_func, &a->entropy,
                              (const unsigned char *)pers, strlen(pers)) != 0) {
        ESP_LOGE(TAG, "RNG seed failed");
    }
}

static void acme_ctx_free(acme_ctx_t *a)
{
    mbedtls_pk_free(&a->acct_key);
    mbedtls_pk_free(&a->cert_key);
    mbedtls_ctr_drbg_free(&a->drbg);
    mbedtls_entropy_free(&a->entropy);
    signet_cert_secure_zero(a, sizeof *a);
}

static int load_or_create_key(acme_ctx_t *a, const char *nvs_key, mbedtls_pk_context *pk,
                              char *pem_out, size_t pem_cap, bool *created)
{
    if (created) *created = false;
    size_t len = 0;
    char pem[KEY_MAX];
    memset(pem, 0, sizeof pem);
    if (signet_cert_store_load_blob(nvs_key, pem, sizeof pem, &len)) {
        if (mbedtls_pk_parse_key(pk, (const unsigned char *)pem, len, NULL, 0,
                                 mbedtls_ctr_drbg_random, &a->drbg) == 0) {
            if (pem_out) {
                size_t sl = strnlen(pem, sizeof pem);
                if (sl >= sizeof pem || sl + 1 > pem_cap) {
                    signet_cert_secure_zero(pem, sizeof pem);
                    return -1;
                }
                memcpy(pem_out, pem, sl + 1);
            }
            signet_cert_secure_zero(pem, sizeof pem);
            return 0;
        }
        ESP_LOGW(TAG, "stored %s is unreadable; generating a new key", nvs_key);
    }
    signet_cert_secure_zero(pem, sizeof pem);
    mbedtls_pk_free(pk);
    mbedtls_pk_init(pk);
    if (mbedtls_pk_setup(pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) != 0) return -1;
    if (mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(*pk),
                            mbedtls_ctr_drbg_random, &a->drbg) != 0) return -1;
    if (created) *created = true;
    memset(pem, 0, sizeof pem);
    if (mbedtls_pk_write_key_pem(pk, (unsigned char *)pem, sizeof pem) != 0) {
        signet_cert_secure_zero(pem, sizeof pem);
        return -1;
    }
    size_t sl = strnlen(pem, sizeof pem);
    if (sl == 0 || sl >= sizeof pem) {
        signet_cert_secure_zero(pem, sizeof pem);
        return -1;
    }
    size_t plen = sl + 1;
    if (pem_out) {
        if (plen > pem_cap) {
            signet_cert_secure_zero(pem, sizeof pem);
            return -1;
        }
        memcpy(pem_out, pem, plen);
    }
    if (!signet_cert_store_save_blob(nvs_key, pem, plen)) {
        ESP_LOGW(TAG, "could not persist %s", nvs_key);
    }
    signet_cert_secure_zero(pem, sizeof pem);
    return 0;
}

static int acme_set_nonce(acme_ctx_t *a, const char *nonce)
{
    if (!nonce || !nonce[0]) return -1;
    snprintf(a->nonce, sizeof a->nonce, "%s", nonce);
    a->has_nonce = true;
    return 0;
}

static int acme_fetch_nonce(acme_ctx_t *a, char *err, size_t errcap)
{
    http_res_t r;
    if (http_do("GET", a->new_nonce_url, NULL, NULL, NULL, &r) != 0) {
        set_err(err, errcap, "ACME newNonce connection failed");
        return -1;
    }
    int rc = -1;
    if ((r.status == 200 || r.status == 204) && r.nonce[0]) {
        acme_set_nonce(a, r.nonce);
        rc = 0;
    } else {
        acme_http_error(err, errcap, "ACME newNonce", &r);
    }
    http_res_free(&r);
    return rc;
}

static int acme_ensure_nonce(acme_ctx_t *a, char *err, size_t errcap)
{
    return a->has_nonce ? 0 : acme_fetch_nonce(a, err, errcap);
}

static int acme_jws_post(acme_ctx_t *a, const char *url, const char *payload,
                         bool use_jwk, bool accept_pem, http_res_t *resp,
                         char *err, size_t errcap)
{
    /* Keep the multi-kilobyte signing buffers off the certificate task's
     * limited stack. They are not needed concurrently. */
    char *prot_b64 = NULL;
    char *payload_b64 = NULL;
    char *msg = NULL;
    int result = -1;

    for (int attempt = 0; attempt < 2; attempt++) {
        if (acme_ensure_nonce(a, err, errcap) != 0) break;
        if (!prot_b64) {
            prot_b64 = malloc(JWS_PROT_MAX);
            payload_b64 = malloc(JWS_PAYLOAD_MAX);
            msg = malloc(JWS_MSG_MAX);
            if (!prot_b64 || !payload_b64 || !msg) {
                set_err(err, errcap, "ACME signing out of memory");
                break;
            }
        }

        cJSON *hdr = cJSON_CreateObject();
        if (!hdr) {
            set_err(err, errcap, "ACME header allocation failed");
            break;
        }
        cJSON_AddStringToObject(hdr, "alg", "ES256");
        if (a->nonce[0]) cJSON_AddStringToObject(hdr, "nonce", a->nonce);
        cJSON_AddStringToObject(hdr, "url", url);
        if (use_jwk) {
            char x[64], y[64];
            if (key_coords_b64(&a->acct_key, x, sizeof x, y, sizeof y) != 0) {
                cJSON_Delete(hdr);
                set_err(err, errcap, "ACME key coordinates failed");
                break;
            }
            cJSON *jwk = cJSON_CreateObject();
            cJSON_AddStringToObject(jwk, "crv", "P-256");
            cJSON_AddStringToObject(jwk, "kty", "EC");
            cJSON_AddStringToObject(jwk, "x", x);
            cJSON_AddStringToObject(jwk, "y", y);
            cJSON_AddItemToObject(hdr, "jwk", jwk);
        } else {
            if (!signet_cert_url_https_ok(a->acct_url, URL_MAX - 1)) {
                cJSON_Delete(hdr);
                set_err(err, errcap, "ACME account URL missing or not HTTPS");
                break;
            }
            cJSON_AddStringToObject(hdr, "kid", a->acct_url);
        }
        char *prot = cJSON_PrintUnformatted(hdr);
        cJSON_Delete(hdr);
        if (!prot) {
            set_err(err, errcap, "ACME header encoding failed");
            break;
        }

        /* Consume the nonce we are about to use. */
        a->has_nonce = false;
        a->nonce[0] = '\0';

        if (b64url_encode_str(prot, prot_b64, JWS_PROT_MAX) < 0) {
            free(prot);
            set_err(err, errcap, "ACME protected header too long");
            break;
        }
        free(prot);
        if (payload) {
            if (b64url_encode_str(payload, payload_b64, JWS_PAYLOAD_MAX) < 0) {
                set_err(err, errcap, "ACME payload too long");
                break;
            }
        } else {
            payload_b64[0] = '\0';
        }
        int ml = snprintf(msg, JWS_MSG_MAX, "%s.%s", prot_b64, payload_b64);
        if (ml <= 0 || (size_t)ml >= JWS_MSG_MAX) {
            set_err(err, errcap, "ACME signing input too long");
            break;
        }
        char hash[32], sig_der[128], sig_b64[128];
        mbedtls_sha256((const unsigned char *)msg, (size_t)ml, (unsigned char *)hash, 0);
        size_t sig_len = 0;
        if (mbedtls_pk_sign(&a->acct_key, MBEDTLS_MD_SHA256,
                            (const unsigned char *)hash, sizeof hash,
                            (unsigned char *)sig_der, sizeof sig_der, &sig_len,
                            mbedtls_ctr_drbg_random, &a->drbg) != 0) {
            set_err(err, errcap, "ACME JWS signing failed");
            break;
        }
        uint8_t raw_sig[64];
        if (ecdsa_der_to_raw64((const uint8_t *)sig_der, sig_len, raw_sig) != 0 ||
            b64url_encode(raw_sig, sizeof raw_sig, sig_b64, sizeof sig_b64) < 0) {
            set_err(err, errcap, "ACME signature encoding failed");
            break;
        }
        cJSON *jws = cJSON_CreateObject();
        if (!jws) {
            set_err(err, errcap, "ACME JWS allocation failed");
            break;
        }
        cJSON_AddStringToObject(jws, "protected", prot_b64);
        cJSON_AddStringToObject(jws, "payload", payload_b64);
        cJSON_AddStringToObject(jws, "signature", sig_b64);
        char *body = cJSON_PrintUnformatted(jws);
        cJSON_Delete(jws);
        if (!body) {
            set_err(err, errcap, "ACME JWS encoding failed");
            break;
        }
        free(prot_b64);
        prot_b64 = NULL;
        free(payload_b64);
        payload_b64 = NULL;
        free(msg);
        msg = NULL;

        int rc = http_do("POST", url, body, "application/jose+json",
                         accept_pem ? "application/pem-certificate-chain" : "application/json",
                         resp);
        free(body);
        if (rc != 0) {
            set_err(err, errcap, "ACME request connection failed");
            break;
        }
        if (resp->nonce[0]) acme_set_nonce(a, resp->nonce);
        if (resp->status == 400 && attempt == 0 && resp->body &&
            strstr(resp->body, "badNonce") != NULL) {
            http_res_free(resp);
            continue;
        }
        result = 0;
        break;
    }
    free(prot_b64);
    free(payload_b64);
    free(msg);
    if (result != 0 && (!err || err[0] == '\0')) {
        set_err(err, errcap, "ACME nonce retry failed");
    }
    return result;
}

static int acme_load_directory(acme_ctx_t *a, char *err, size_t errcap)
{
    if (!copy_https_url(a->directory, sizeof a->directory, CONFIG_SIGNET_CERT_ACME_DIRECTORY)) {
        set_err(err, errcap, "ACME directory URL must be HTTPS");
        return -1;
    }
    http_res_t r;
    if (http_do("GET", a->directory, NULL, NULL, "application/json", &r) != 0) {
        set_err(err, errcap, "ACME directory connection failed");
        return -1;
    }
    if (r.status != 200 || !r.body) {
        acme_http_error(err, errcap, "ACME directory", &r);
        http_res_free(&r);
        return -1;
    }
    cJSON *root = cJSON_Parse(r.body);
    http_res_free(&r);
    if (!root) {
        set_err(err, errcap, "ACME directory response invalid");
        return -1;
    }
    cJSON *nn = cJSON_GetObjectItem(root, "newNonce");
    cJSON *na = cJSON_GetObjectItem(root, "newAccount");
    cJSON *no = cJSON_GetObjectItem(root, "newOrder");
    int rc = -1;
    if (cJSON_IsString(nn) && nn->valuestring &&
        cJSON_IsString(na) && na->valuestring &&
        cJSON_IsString(no) && no->valuestring &&
        copy_https_url(a->new_nonce_url, sizeof a->new_nonce_url, nn->valuestring) &&
        copy_https_url(a->new_account_url, sizeof a->new_account_url, na->valuestring) &&
        copy_https_url(a->new_order_url, sizeof a->new_order_url, no->valuestring)) {
        rc = 0;
    } else {
        set_err(err, errcap, "ACME directory endpoints are missing or invalid");
    }
    cJSON_Delete(root);
    return rc;
}

static int acme_prepare_account(acme_ctx_t *a, char *err, size_t errcap)
{
    bool key_created = false;
    if (load_or_create_key(a, "acct_key", &a->acct_key, NULL, 0,
                           &key_created) != 0) {
        set_err(err, errcap, "ACME account key generation failed");
        return -1;
    }
    if (key_created) {
        /* A fresh account key cannot use an account URL bound to the old key. */
        signet_cert_store_erase("acct_url");
        signet_cert_store_erase("acct_dir");
    }
    char stored_url[URL_MAX], stored_dir[URL_MAX];
    if (!key_created && signet_cert_store_load_str("acct_url", stored_url, sizeof stored_url) &&
        signet_cert_store_load_str("acct_dir", stored_dir, sizeof stored_dir) &&
        strcmp(stored_dir, a->directory) == 0 &&
        copy_https_url(a->acct_url, sizeof a->acct_url, stored_url)) {
        return 0;
    }

    if (cert_stopping()) {
        set_err(err, errcap, "certificate manager stopped");
        return -1;
    }
    http_res_t r;
    if (acme_jws_post(a, a->new_account_url, "{\"termsOfServiceAgreed\":true}", true,
                      false, &r, err, errcap) != 0) return -1;
    int rc = -1;
    if ((r.status == 200 || r.status == 201) && r.location[0]) {
        if (copy_https_url(a->acct_url, sizeof a->acct_url, r.location)) {
            if (!cert_stopping()) {
                signet_cert_store_save_str("acct_url", a->acct_url);
                signet_cert_store_save_str("acct_dir", a->directory);
            }
            rc = 0;
        } else {
            set_err(err, errcap, "ACME newAccount returned an invalid account URL");
        }
    } else {
        acme_http_error(err, errcap, "ACME newAccount", &r);
    }
    http_res_free(&r);
    return rc;
}

static int json_get_string(const char *body, const char *key, char *out, size_t cap)
{
    if (!body || !out || cap == 0) return -1;
    cJSON *root = cJSON_Parse(body);
    if (!root) return -1;
    cJSON *v = cJSON_GetObjectItem(root, key);
    int rc = -1;
    if (cJSON_IsString(v) && v->valuestring) {
        size_t n = strlen(v->valuestring);
        if (n < cap) {
            memcpy(out, v->valuestring, n + 1);
            rc = 0;
        }
    }
    cJSON_Delete(root);
    return rc;
}

static int acme_new_order(acme_ctx_t *a, const char *domain, char *order_url, size_t order_cap,
                          char *authz_url, size_t authz_cap,
                          char *finalize_url, size_t finalize_cap,
                          char *err, size_t errcap)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return -1;
    cJSON *ids = cJSON_AddArrayToObject(root, "identifiers");
    cJSON *id = cJSON_CreateObject();
    cJSON_AddStringToObject(id, "type", "dns");
    cJSON_AddStringToObject(id, "value", domain);
    cJSON_AddItemToArray(ids, id);
    char *payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!payload) return -1;

    http_res_t r;
    int rc = acme_jws_post(a, a->new_order_url, payload, false, false, &r, err, errcap);
    free(payload);
    if (rc != 0) return -1;
    if ((r.status != 201 && r.status != 200) || !r.body || !r.location[0]) {
        acme_http_error(err, errcap, "ACME newOrder", &r);
        http_res_free(&r);
        return -1;
    }
    if (!copy_https_url(order_url, order_cap, r.location)) {
        set_err(err, errcap, "ACME newOrder returned an invalid order URL");
        http_res_free(&r);
        return -1;
    }
    cJSON *resp = cJSON_Parse(r.body);
    http_res_free(&r);
    if (!resp) {
        set_err(err, errcap, "ACME newOrder response invalid");
        return -1;
    }
    cJSON *fin = cJSON_GetObjectItem(resp, "finalize");
    cJSON *authz = cJSON_GetObjectItem(resp, "authorizations");
    cJSON *first_authz = (authz && cJSON_IsArray(authz)) ? cJSON_GetArrayItem(authz, 0) : NULL;
    if (cJSON_IsString(fin) && fin->valuestring &&
        first_authz && cJSON_IsString(first_authz) && first_authz->valuestring &&
        copy_https_url(finalize_url, finalize_cap, fin->valuestring) &&
        copy_https_url(authz_url, authz_cap, first_authz->valuestring)) {
        rc = 0;
    } else {
        set_err(err, errcap, "ACME order missing or invalid authorization/finalize");
        rc = -1;
    }
    cJSON_Delete(resp);
    return rc;
}

static int authz_status(const char *body, char *status, size_t cap)
{
    return json_get_string(body, "status", status, cap);
}

static int find_dns01_challenge(const char *body, char *challenge_url, size_t url_cap,
                                char *token, size_t token_cap)
{
    if (!body) return -1;
    cJSON *root = cJSON_Parse(body);
    if (!root) return -1;
    cJSON *challenges = cJSON_GetObjectItem(root, "challenges");
    int rc = -1;
    if (challenges && cJSON_IsArray(challenges)) {
        cJSON *ch;
        cJSON_ArrayForEach(ch, challenges) {
            cJSON *type = cJSON_GetObjectItem(ch, "type");
            if (cJSON_IsString(type) && type->valuestring &&
                strcmp(type->valuestring, "dns-01") == 0) {
                cJSON *url = cJSON_GetObjectItem(ch, "url");
                cJSON *tok = cJSON_GetObjectItem(ch, "token");
                if (cJSON_IsString(url) && url->valuestring &&
                    cJSON_IsString(tok) && tok->valuestring &&
                    copy_https_url(challenge_url, url_cap, url->valuestring)) {
                    size_t tl = strlen(tok->valuestring);
                    if (tl == 0 || tl >= token_cap) continue;
                    bool tok_ok = true;
                    for (size_t ti = 0; ti < tl; ti++) {
                        unsigned char c = (unsigned char)tok->valuestring[ti];
                        if (!(isalnum(c) || c == '-' || c == '_')) {
                            tok_ok = false;
                            break;
                        }
                    }
                    if (!tok_ok) continue;
                    memcpy(token, tok->valuestring, tl + 1);
                    rc = 0;
                    break;
                }
            }
        }
    }
    cJSON_Delete(root);
    return rc;
}

static int acme_fetch_authz(acme_ctx_t *a, const char *authz_url, http_res_t *r,
                            char *err, size_t errcap)
{
    if (acme_jws_post(a, authz_url, NULL, false, false, r, err, errcap) != 0) return -1;
    if (r->status != 200 || !r->body) {
        acme_http_error(err, errcap, "ACME authorization", r);
        return -1;
    }
    return 0;
}

static int acme_authorize(acme_ctx_t *a, const char *domain, const char *authz_url,
                          char *err, size_t errcap)
{
    http_res_t r;
    if (acme_fetch_authz(a, authz_url, &r, err, errcap) != 0) return -1;
    char status[24] = "";
    authz_status(r.body, status, sizeof status);
    if (strcmp(status, "valid") == 0) {
        http_res_free(&r);
        return 0;
    }
    if (strcmp(status, "pending") != 0 && strcmp(status, "processing") != 0) {
        char clean[24];
        signet_cert_sanitize_text(clean, sizeof clean, status);
        set_err(err, errcap, "ACME authorization is %s", clean[0] ? clean : "unknown");
        http_res_free(&r);
        return -1;
    }
    char challenge_url[URL_MAX], token[512];
    if (find_dns01_challenge(r.body, challenge_url, sizeof challenge_url,
                             token, sizeof token) != 0) {
        set_err(err, errcap, "ACME server offered no dns-01 challenge");
        http_res_free(&r);
        return -1;
    }
    http_res_free(&r);

    char thumb[64];
    if (acct_thumbprint(a, thumb) != 0) {
        set_err(err, errcap, "ACME thumbprint failed");
        return -1;
    }
    char key_auth[640];
    int ka = snprintf(key_auth, sizeof key_auth, "%s.%s", token, thumb);
    if (ka <= 0 || (size_t)ka >= sizeof key_auth) {
        set_err(err, errcap, "ACME challenge token too long");
        return -1;
    }
    char dns_value[64];
    if (sha256_b64url(key_auth, dns_value, sizeof dns_value) < 0) {
        set_err(err, errcap, "ACME DNS value failed");
        return -1;
    }
    char dns_name[256];
    int dn = snprintf(dns_name, sizeof dns_name, "_acme-challenge.%s", domain);
    if (dn <= 0 || (size_t)dn >= sizeof dns_name) {
        set_err(err, errcap, "ACME domain too long");
        return -1;
    }
    if (cert_stopping()) {
        set_err(err, errcap, "certificate manager stopped");
        return -1;
    }
    ESP_LOGI(TAG, "publishing ACME DNS-01 record via control plane");
    esp_err_t derr = signet_vpn_set_dns(dns_name, "TXT", dns_value, 150000);
    if (derr != ESP_OK) {
        set_err(err, errcap, "set-dns failed: %s", esp_err_to_name(derr));
        return -1;
    }
    if (cert_stopping()) {
        set_err(err, errcap, "certificate manager stopped");
        return -1;
    }

    if (acme_jws_post(a, challenge_url, "{}", false, false, &r, err, errcap) != 0) return -1;
    if (r.status != 200 && r.status != 202) {
        acme_http_error(err, errcap, "ACME challenge notify", &r);
        http_res_free(&r);
        return -1;
    }
    http_res_free(&r);

    for (int attempt = 0; attempt < 30; attempt++) {
        if (cert_stopping()) {
            set_err(err, errcap, "certificate manager stopped");
            return -1;
        }
        vTaskDelay(pdMS_TO_TICKS(4000));
        if (acme_fetch_authz(a, authz_url, &r, err, errcap) != 0) return -1;
        status[0] = '\0';
        authz_status(r.body, status, sizeof status);
        if (strcmp(status, "valid") == 0) {
            http_res_free(&r);
            return 0;
        }
        if (strcmp(status, "invalid") != 0 && strcmp(status, "pending") != 0 &&
            strcmp(status, "processing") != 0) {
            break;
        }
        http_res_free(&r);
    }
    set_err(err, errcap, "ACME DNS-01 validation failed or timed out");
    return -1;
}

static int build_csr_b64(acme_ctx_t *a, const char *domain, char *out, size_t out_cap)
{
    if (!signet_cert_domain_ok(domain)) return -1;
    unsigned char der[1024];
    mbedtls_x509write_csr csr;
    mbedtls_x509write_csr_init(&csr);
    mbedtls_x509_san_list san;
    memset(&san, 0, sizeof san);
    san.node.type = MBEDTLS_X509_SAN_DNS_NAME;
    san.node.san.unstructured_name.p = (unsigned char *)domain;
    san.node.san.unstructured_name.len = strlen(domain);

    char subject[160];
    int sn = snprintf(subject, sizeof subject, "CN=%s", domain);
    if (sn < 0 || (size_t)sn >= sizeof subject) {
        mbedtls_x509write_csr_free(&csr);
        return -1;
    }
    int ret = mbedtls_x509write_csr_set_subject_name(&csr, subject);
    if (ret == 0) ret = mbedtls_x509write_csr_set_subject_alternative_name(&csr, &san);
    if (ret == 0) {
        mbedtls_x509write_csr_set_md_alg(&csr, MBEDTLS_MD_SHA256);
        mbedtls_x509write_csr_set_key(&csr, &a->cert_key);
    }
    int der_len = 0;
    if (ret == 0) {
        der_len = mbedtls_x509write_csr_der(&csr, der, sizeof der,
                                            mbedtls_ctr_drbg_random, &a->drbg);
    }
    mbedtls_x509write_csr_free(&csr);
    if (der_len <= 0) return -1;
    const unsigned char *der_start = der + sizeof der - (size_t)der_len;
    return b64url_encode(der_start, (size_t)der_len, out, out_cap);
}

static int acme_finalize_and_download(acme_ctx_t *a, const char *domain,
                                      const char *order_url, const char *finalize_url,
                                      char **cert_pem_out, size_t *cert_len,
                                      char *err, size_t errcap)
{
    char csr_b64[1024];
    if (build_csr_b64(a, domain, csr_b64, sizeof csr_b64) < 0) {
        set_err(err, errcap, "CSR generation failed");
        return -1;
    }
    char *payload = malloc(strlen(csr_b64) + 32);
    if (!payload) return -1;
    sprintf(payload, "{\"csr\":\"%s\"}", csr_b64);

    http_res_t r;
    int rc = acme_jws_post(a, finalize_url, payload, false, false, &r, err, errcap);
    free(payload);
    if (rc != 0) return -1;
    if (r.status != 200) {
        acme_http_error(err, errcap, "ACME finalize", &r);
        http_res_free(&r);
        return -1;
    }
    http_res_free(&r);

    char cert_url[URL_MAX] = "";
    for (int attempt = 0; attempt < 15; attempt++) {
        if (cert_stopping()) {
            set_err(err, errcap, "certificate manager stopped");
            return -1;
        }
        if (attempt > 0) vTaskDelay(pdMS_TO_TICKS(2000));
        if (acme_jws_post(a, order_url, NULL, false, false, &r, err, errcap) != 0) return -1;
        if (r.status != 200 || !r.body) {
            acme_http_error(err, errcap, "ACME order status", &r);
            http_res_free(&r);
            return -1;
        }
        char status[24] = "";
        json_get_string(r.body, "status", status, sizeof status);
        if (strcmp(status, "valid") == 0) {
            json_get_string(r.body, "certificate", cert_url, sizeof cert_url);
            http_res_free(&r);
            break;
        }
        http_res_free(&r);
        if (strcmp(status, "invalid") == 0) {
            set_err(err, errcap, "ACME order became invalid");
            return -1;
        }
    }
    if (!cert_url[0]) {
        set_err(err, errcap, "ACME certificate URL missing/timeout");
        return -1;
    }
    if (!signet_cert_url_https_ok(cert_url, sizeof cert_url - 1)) {
        set_err(err, errcap, "ACME certificate URL is not HTTPS");
        return -1;
    }
    if (acme_jws_post(a, cert_url, NULL, false, true, &r, err, errcap) != 0) return -1;
    if (r.status != 200 || !r.body || strstr(r.body, "BEGIN CERTIFICATE") == NULL) {
        acme_http_error(err, errcap, "ACME certificate download", &r);
        http_res_free(&r);
        return -1;
    }
    size_t n = strlen(r.body) + 1;
    if (n > CERT_MAX) {
        set_err(err, errcap, "certificate chain too large");
        http_res_free(&r);
        return -1;
    }
    char *cert_pem = r.body;
    r.body = NULL;
    http_res_free(&r);
    *cert_pem_out = cert_pem;
    *cert_len = n;

    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    int pr = mbedtls_x509_crt_parse(&crt, (const unsigned char *)cert_pem, n);
    bool accepted = false;
    const char *why = NULL;
    if (pr != 0) {
        why = "not valid PEM";
    } else if (!cert_crt_matches_key(&crt, &a->cert_key)) {
        why = "does not match private key";
    } else if (!cert_crt_checks(&crt, domain, (long)time(NULL), &why)) {
        accepted = false;
    } else {
        accepted = true;
    }
    mbedtls_x509_crt_free(&crt);
    if (!accepted) {
        free(cert_pem);
        *cert_pem_out = NULL;
        *cert_len = 0;
        set_err(err, errcap, "downloaded certificate rejected (%s)",
                why ? why : "invalid");
        return -1;
    }
    return 0;
}

static long civil_to_epoch(int year, int mon, int day, int hour, int min, int sec)
{
    year -= mon <= 2;
    int era = (year >= 0 ? year : year - 399) / 400;
    unsigned yoe = (unsigned)(year - era * 400);
    unsigned doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + (unsigned)day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = (long)era * 146097 + (long)doe - 719468;
    return days * 86400L + hour * 3600L + min * 60L + sec;
}

static long cert_not_after(const char *pem, size_t len)
{
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    int ret = mbedtls_x509_crt_parse(&crt, (const unsigned char *)pem, len);
    long result = 0;
    if (ret == 0) {
        const mbedtls_x509_time *t = &crt.valid_to;
        result = civil_to_epoch(t->year, t->mon, t->day, t->hour, t->min, t->sec);
    }
    mbedtls_x509_crt_free(&crt);
    return result;
}

static int acme_obtain(const char *domain, char **cert_pem_out, size_t *cert_len,
                       char *key_pem, size_t key_cap, char *err, size_t errcap)
{
    if (cert_pem_out) *cert_pem_out = NULL;
    if (cert_len) *cert_len = 0;
    if (cert_stopping()) {
        set_err(err, errcap, "certificate manager stopped");
        return -1;
    }
    acme_ctx_t a;
    acme_ctx_init(&a);
    int rc = -1;
    char order_url[URL_MAX] = "";
    char authz_url[URL_MAX] = "";
    char finalize_url[URL_MAX] = "";
    if (load_or_create_key(&a, "cert_key", &a.cert_key, key_pem, key_cap, NULL) != 0) {
        set_err(err, errcap, "certificate key generation failed");
        goto out;
    }
    if (acme_load_directory(&a, err, errcap) != 0) goto out;
    if (acme_prepare_account(&a, err, errcap) != 0) goto out;
    if (acme_new_order(&a, domain, order_url, sizeof order_url,
                       authz_url, sizeof authz_url, finalize_url, sizeof finalize_url,
                       err, errcap) != 0) goto out;
    if (acme_authorize(&a, domain, authz_url, err, errcap) != 0) goto out;
    if (acme_finalize_and_download(&a, domain, order_url, finalize_url,
                                   cert_pem_out, cert_len, err, errcap) != 0) goto out;
    rc = 0;

out:
    acme_ctx_free(&a);
    return rc;
}

static bool save_certificate(const char *domain, const char *cert, size_t cert_len,
                             const char *key)
{
    if (signet_cert_store_factory_reset_shutdown()) return false;
    size_t key_len = strlen(key) + 1;
    if (!signet_cert_store_save_blob("cert", cert, cert_len)) return false;
    if (!signet_cert_store_save_blob("key", key, key_len)) return false;
    if (!signet_cert_store_save_str("domain", domain)) return false;
    return true;
}

static void set_cached_cert(const char *domain, const char *cert, size_t cert_len,
                            const char *key, long not_after)
{
    (void)cert_len;
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    size_t dl = strnlen(domain, DOMAIN_MAX);
    if (dl >= DOMAIN_MAX) dl = DOMAIN_MAX - 1;
    memcpy(s_domain, domain, dl);
    s_domain[dl] = '\0';
    size_t cl = strnlen(cert, CERT_MAX);
    if (cl >= CERT_MAX) cl = CERT_MAX - 1;
    memcpy(s_cert, cert, cl);
    s_cert[cl] = '\0';
    s_cert_len = cl + 1;
    signet_cert_secure_zero(s_key, sizeof s_key);
    size_t kl = strnlen(key, KEY_MAX);
    if (kl >= KEY_MAX) kl = KEY_MAX - 1;
    memcpy(s_key, key, kl);
    s_key[kl] = '\0';
    s_key_len = kl + 1;
    s_not_after = not_after;
    s_generation++;
    if (s_mutex) xSemaphoreGive(s_mutex);
}

static bool load_cached_certificate(void)
{
    char *cert = malloc(CERT_MAX);
    char *key = malloc(KEY_MAX);
    char domain[DOMAIN_MAX];
    if (!cert || !key) {
        if (key) signet_cert_secure_zero(key, KEY_MAX);
        free(cert);
        free(key);
        return false;
    }
    size_t clen = 0, klen = 0;
    bool loaded = signet_cert_store_load_identity(cert, CERT_MAX, &clen,
                                                  key, KEY_MAX, &klen,
                                                  domain, sizeof domain) &&
                  signet_cert_domain_ok(domain) &&
                  cert_key_matches(cert, clen, key, klen);
    if (loaded) {
        mbedtls_x509_crt crt;
        mbedtls_x509_crt_init(&crt);
        int pr = mbedtls_x509_crt_parse(&crt, (const unsigned char *)cert, clen);
        const char *why = NULL;
        bool ok = (pr == 0) &&
                  cert_crt_checks(&crt, domain, (long)time(NULL), &why);
        mbedtls_x509_crt_free(&crt);
        long na = ok ? cert_not_after(cert, clen) : 0;
        if (ok && na > 0) {
            set_cached_cert(domain, cert, clen, key, na);
            ESP_LOGI(TAG, "loaded cached certificate for %s", domain);
        } else {
            ESP_LOGW(TAG, "cached certificate rejected%s%s",
                     why ? ": " : "", why ? why : "");
            loaded = false;
        }
    } else {
        loaded = false;
    }
    signet_cert_secure_zero(key, KEY_MAX);
    free(cert);
    free(key);
    return loaded;
}

static void cert_wait(TickType_t ticks)
{
    /* Sleep in one-second slices so disable/VPN loss is noticed promptly. */
    TickType_t slice = pdMS_TO_TICKS(1000);
    if (slice == 0) slice = 1;
    while (ticks > 0 && !cert_stopping()) {
        TickType_t step = ticks > slice ? slice : ticks;
        vTaskDelay(step);
        ticks -= step;
    }
}

typedef struct {
    const char *domain;
    char **cert_pem_out;
    size_t *cert_len;
    char *key_pem;
    size_t key_cap;
    char *err;
    size_t errcap;
    int rc;
} cert_worker_job_t;

static void cert_worker_task(void *arg)
{
    cert_worker_job_t *job = arg;
    job->rc = acme_obtain(job->domain, job->cert_pem_out, job->cert_len,
                          job->key_pem, job->key_cap, job->err, job->errcap);
    xSemaphoreGive(s_worker_done);
    vTaskDelete(NULL);
}

static int cert_run_acme(const char *domain, char **cert_pem_out,
                         size_t *cert_len, char *key_pem, size_t key_cap,
                         char *err, size_t errcap)
{
    if (cert_stopping()) {
        set_err(err, errcap, "certificate manager stopped");
        return -1;
    }
    lock_init();
    if (!s_worker_done) {
        set_err(err, errcap, "ACME worker sync init failed");
        return -1;
    }
    (void)xSemaphoreTake(s_worker_done, 0);
    cert_worker_job_t job = {
        .domain = domain,
        .cert_pem_out = cert_pem_out,
        .cert_len = cert_len,
        .key_pem = key_pem,
        .key_cap = key_cap,
        .err = err,
        .errcap = errcap,
        .rc = -1,
    };
    if (xTaskCreate(cert_worker_task, "signet_acme", 14336, &job, 4, NULL) != pdPASS) {
        set_err(err, errcap, "ACME worker task creation failed");
        return -1;
    }
    (void)xSemaphoreTake(s_worker_done, portMAX_DELAY);
    /* Allow the worker's self-deletion to release its large stack before the
     * caller publishes the new certificate for HTTPS startup. */
    vTaskDelay(pdMS_TO_TICKS(50));
    return job.rc;
}

static void cert_task(void *arg)
{
    (void)arg;
    bool cache_loaded = false;
    bool sntp_started = false;
    uint32_t backoff_ms = 60000;

    for (;;) {
        if (s_quiescing) break;
        if (!s_enabled) {
            cert_set_phase(SIGNET_CERT_DISABLED, NULL);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (!cache_loaded) {
            (void)load_cached_certificate();
            cache_loaded = true;
        }
        if (signet_vpn_get_state() != SIGNET_VPN_CONNECTED) {
            cert_set_phase(SIGNET_CERT_WAITING_VPN, NULL);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        char domain[DOMAIN_MAX];
        if (!signet_vpn_get_cert_domain(domain, sizeof domain) || !domain[0] ||
            !signet_cert_domain_ok(domain)) {
            cert_set_phase(SIGNET_CERT_WAITING_DOMAIN,
                           "control server did not advertise a valid CertDomain");
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }

        if (!sntp_started) {
            esp_sntp_config_t ntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            if (esp_netif_sntp_init(&ntp) == ESP_OK) {
                sntp_started = true;
            } else {
                ESP_LOGW(TAG, "SNTP init failed; certificate time check waits");
            }
        }
        long now = (long)time(NULL);
        if (now < TIME_VALID_AFTER) {
            cert_set_phase(SIGNET_CERT_SYNCING_TIME, NULL);
            if (sntp_started) (void)esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000));
            if ((long)time(NULL) < TIME_VALID_AFTER) {
                cert_wait(pdMS_TO_TICKS(5000));
                continue;
            }
            now = (long)time(NULL);
        }

        char cached_domain[DOMAIN_MAX];
        long cached_not_after = 0;
        bool have_cached = false;
        lock_init();
        if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
        if (s_cert_len > 0 && s_key_len > 0 && s_domain[0]) {
            snprintf(cached_domain, sizeof cached_domain, "%s", s_domain);
            cached_not_after = s_not_after;
            have_cached = true;
        }
        if (s_mutex) xSemaphoreGive(s_mutex);

        bool domain_matches = have_cached && strcmp(cached_domain, domain) == 0;
        bool enough_validity = domain_matches && cached_not_after > now + RENEW_MARGIN_S;
        bool still_valid = domain_matches && cached_not_after > now + 60;

        if (enough_validity && signet_cert_get_phase() != SIGNET_CERT_READY) {
            cert_set_phase(SIGNET_CERT_READY, NULL);
        }
        if (enough_validity) {
            cert_wait(pdMS_TO_TICKS(30000));
            continue;
        }

        /* Renewal/request needed. Keep serving the old certificate until it
         * actually expires if it is still valid for this domain. */
        if (signet_cert_get_phase() != SIGNET_CERT_REQUESTING) {
            cert_set_phase(SIGNET_CERT_REQUESTING, NULL);
        }
        ESP_LOGI(TAG, "requesting ACME certificate for %s", domain);
        char *new_cert = NULL;
        char *new_key = malloc(KEY_MAX);
        if (!new_key) {
            cert_set_phase(SIGNET_CERT_ERROR, "out of memory");
            cert_wait(pdMS_TO_TICKS(backoff_ms));
            continue;
        }
        char err[160] = "";
        size_t new_cert_len = 0;
        if (cert_run_acme(domain, &new_cert, &new_cert_len,
                          new_key, KEY_MAX, err, sizeof err) == 0) {
            if (cert_stopping()) {
                free(new_cert);
                signet_cert_secure_zero(new_key, KEY_MAX);
                free(new_key);
                continue;
            }
            long na = cert_not_after(new_cert, new_cert_len);
            if (!save_certificate(domain, new_cert, new_cert_len, new_key)) {
                ESP_LOGW(TAG, "certificate obtained but NVS save failed");
            }
            set_cached_cert(domain, new_cert, new_cert_len, new_key, na);
            cert_set_phase(SIGNET_CERT_READY, NULL);
            backoff_ms = 60000;
            ESP_LOGI(TAG, "certificate ready for %s", domain);
            free(new_cert);
            signet_cert_secure_zero(new_key, KEY_MAX);
            free(new_key);
            cert_wait(pdMS_TO_TICKS(30000));
        } else {
            if (still_valid) {
                /* Existing certificate is still valid; expose the error but
                 * let HTTPS continue with the cached cert. */
                cert_set_phase(SIGNET_CERT_ERROR, err[0] ? err : "renewal failed");
            } else {
                cert_set_phase(SIGNET_CERT_ERROR, err[0] ? err : "request failed");
            }
            ESP_LOGW(TAG, "certificate request failed: %s", err[0] ? err : "unknown");
            free(new_cert);
            new_cert = NULL;
            signet_cert_secure_zero(new_key, KEY_MAX);
            free(new_key);
            cert_wait(pdMS_TO_TICKS(backoff_ms));
            if (backoff_ms < 600000) backoff_ms *= 2;
            if (backoff_ms > 600000) backoff_ms = 600000;
        }
    }

    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_enabled = false;
    s_task = NULL;
    s_task_started = false;
    if (s_mutex) xSemaphoreGive(s_mutex);
    if (s_task_done) xSemaphoreGive(s_task_done);
    vTaskDelete(NULL);
}

void signet_cert_start(bool enabled)
{
    lock_init();
    if (s_quiescing) {
        s_enabled = false;
        return;
    }
    s_enabled = enabled;
    if (!enabled) {
        if (signet_cert_get_phase() != SIGNET_CERT_DISABLED)
            cert_set_phase(SIGNET_CERT_DISABLED, NULL);
        return;
    }
    if (signet_cert_get_phase() == SIGNET_CERT_DISABLED)
        cert_set_phase(SIGNET_CERT_WAITING_VPN, NULL);
    if (!s_task_started) {
        if (xTaskCreate(cert_task, "signet_cert", 6144, NULL, 4, &s_task) == pdPASS) {
            s_task_started = true;
        } else {
            cert_set_phase(SIGNET_CERT_ERROR, "certificate task creation failed");
        }
    }
}

void signet_cert_set_enabled(bool enabled)
{
    if (s_quiescing && enabled) return;
    s_enabled = enabled;
    if (!enabled && signet_cert_get_phase() != SIGNET_CERT_DISABLED)
        cert_set_phase(SIGNET_CERT_DISABLED, NULL);
}

void signet_cert_stop(void)
{
    signet_cert_set_enabled(false);
}

void signet_cert_quiesce_for_reset(void)
{
    /* Block certificate-store mutations before waiting so an in-flight worker
     * can never write certificate/private-key/ACME state after this point. */
    signet_cert_store_set_factory_reset_shutdown(true);
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_quiescing = true;
    s_enabled = false;
    if (s_mutex) xSemaphoreGive(s_mutex);
    if (signet_cert_get_phase() != SIGNET_CERT_DISABLED)
        cert_set_phase(SIGNET_CERT_DISABLED, NULL);

    /* Wait until cert_task exits; cert_task only exits after any ACME worker
     * has finished and self-deleted. OS/vTaskDelay loops allow repeated calls
     * and avoid a consumed-semaphore hang. */
    for (;;) {
        if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
        bool alive = s_task_started;
        if (s_mutex) xSemaphoreGive(s_mutex);
        if (!alive) break;
        if (s_task_done) (void)xSemaphoreTake(s_task_done, pdMS_TO_TICKS(100));
        else vTaskDelay(pdMS_TO_TICKS(100));
    }
}

signet_cert_phase_t signet_cert_get_phase(void)
{
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    signet_cert_phase_t p = s_phase;
    if (s_mutex) xSemaphoreGive(s_mutex);
    return p;
}

bool signet_cert_get_error(char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool has = s_error[0] != '\0';
    if (has) snprintf(out, cap, "%s", s_error);
    else out[0] = '\0';
    if (s_mutex) xSemaphoreGive(s_mutex);
    return has;
}

bool signet_cert_get_domain(char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool has = s_domain[0] != '\0';
    if (has) snprintf(out, cap, "%s", s_domain);
    else out[0] = '\0';
    if (s_mutex) xSemaphoreGive(s_mutex);
    return has;
}

bool signet_cert_is_ready(const char *expected_domain)
{
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool ok = s_cert_len > 0 && s_key_len > 0 && s_domain[0];
    if (ok && expected_domain && expected_domain[0] &&
        strcmp(expected_domain, s_domain) != 0) {
        ok = false;
    }
    long now = (long)time(NULL);
    if (ok && s_not_after > 0) {
        if (now < TIME_VALID_AFTER) {
            ok = (s_phase == SIGNET_CERT_READY);
        } else if (s_not_after <= now + 60) {
            ok = false;
        }
    }
    bool enabled = s_enabled;
    if (s_mutex) xSemaphoreGive(s_mutex);
    return ok && enabled;
}

uint32_t signet_cert_generation(void)
{
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    uint32_t g = s_generation;
    if (s_mutex) xSemaphoreGive(s_mutex);
    return g;
}

bool signet_cert_copy_pem(char *cert, size_t cert_cap, size_t *cert_len,
                        char *key, size_t key_cap, size_t *key_len)
{
    if (!cert || !key || !cert_len || !key_len || cert_cap == 0 || key_cap == 0) {
        return false;
    }
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool ok = s_cert_len > 0 && s_key_len > 0 &&
              s_cert_len <= cert_cap && s_key_len <= key_cap;
    if (ok) {
        memcpy(cert, s_cert, s_cert_len);
        memcpy(key, s_key, s_key_len);
        *cert_len = s_cert_len;
        *key_len = s_key_len;
    } else {
        *cert_len = 0;
        *key_len = 0;
    }
    if (s_mutex) xSemaphoreGive(s_mutex);
    return ok;
}

bool signet_cert_copy_pem_alloc(char **cert, size_t *cert_len,
                              char **key, size_t *key_len)
{
    if (!cert || !cert_len || !key || !key_len) return false;
    *cert = NULL;
    *key = NULL;
    *cert_len = 0;
    *key_len = 0;
    lock_init();
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
    bool ok = s_cert_len > 0 && s_key_len > 0;
    if (ok) {
        char *c = malloc(s_cert_len);
        char *k = malloc(s_key_len);
        if (c && k) {
            memcpy(c, s_cert, s_cert_len);
            memcpy(k, s_key, s_key_len);
            *cert = c;
            *key = k;
            *cert_len = s_cert_len;
            *key_len = s_key_len;
        } else {
            if (k) signet_cert_secure_zero(k, s_key_len);
            free(c);
            free(k);
            ok = false;
        }
    }
    if (s_mutex) xSemaphoreGive(s_mutex);
    return ok;
}
