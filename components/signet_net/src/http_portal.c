#include "net_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include "signet_agent.h"
#include "signet_cert.h"
#include "signet_config.h"
#include "signet_console.h"
#include "signet_net.h"
#include "signet_net_logic.h"
#include "signet_ota_logic.h"
#include "signet_portal_busy.h"
#include "signet_portal_logic.h"
#include "signet_ui_system.h"
#include "signet_web.h"

#define SIGNET_BODY_MAX 8192
#define SIGNET_OTA_BUF_SIZE 4096u
#define SIGNET_OTA_PROGRESS_PCT_STEP 5u
#define SIGNET_OTA_PROGRESS_BYTES_STEP (64u * 1024u)
#define SIGNET_OTA_UI_ERROR_MS 1500u
static httpd_handle_t s_server;
static httpd_handle_t s_https_server;
static signet_config_t s_base;
static const char *TAG = "signet_portal";
static esp_timer_handle_t s_ota_ui_timer;
static volatile signet_state_id_t s_ota_prior_state = SIGNET_STATE_ONLINE;
static uint32_t s_last_activity_ms;
/* Serial console response staging. The httpd handler stack is 10 KB on HTTPS,
 * and only one portal server is active at a time. */
static char s_console_body[SIGNET_CONSOLE_RING_SIZE];

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *body);
static bool load_cfg(signet_config_t *cfg);
static bool is_normal_request(httpd_req_t *req);

static void set_security_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'self'; img-src 'self' data:; "
                       "style-src 'self'; script-src 'self'; base-uri 'none'; "
                       "frame-ancestors 'none'; form-action 'self'");
    httpd_resp_set_hdr(req, "Permissions-Policy", "camera=(), microphone=(), geolocation=()");
}

static bool get_header(httpd_req_t *req, const char *name, char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    size_t len = httpd_req_get_hdr_value_len(req, name);
    if (len == 0 || len >= cap) return false;
    if (httpd_req_get_hdr_value_str(req, name, out, cap) != ESP_OK) return false;
    out[cap - 1] = '\0';
    return true;
}

/* Reject cross-site form/fetch requests: state-changing endpoints require a
 * custom header (which cross-origin forms cannot set) and, when the browser
 * sends Origin, an exact same-host match. Binary endpoints use this directly;
 * JSON endpoints additionally require a JSON content type. */
static bool require_post_headers(httpd_req_t *req)
{
    char signet_token[8] = {0};
    bool has_signet = get_header(req, "X-Signet-Request", signet_token,
                                 sizeof signet_token) ||
                      httpd_req_get_hdr_value_len(req, "X-Signet-Request") > 0;
    if (!signet_portal_request_headers_ok(has_signet, signet_token)) {
        return false;
    }
    size_t olen = httpd_req_get_hdr_value_len(req, "Origin");
    if (olen > 0) {
        char origin[160];
        char host[128];
        if (olen >= sizeof origin) return false;
        if (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof origin) != ESP_OK)
            return false;
        origin[sizeof origin - 1] = '\0';
        size_t hlen = httpd_req_get_hdr_value_len(req, "Host");
        if (hlen == 0 || hlen >= sizeof host) return false;
        if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof host) != ESP_OK)
            return false;
        host[sizeof host - 1] = '\0';
        if (!signet_portal_origin_matches(origin, host, is_normal_request(req)))
            return false;
    }
    return true;
}

static bool require_post_protection(httpd_req_t *req)
{
    if (!require_post_headers(req)) return false;
    char ct[64];
    if (!get_header(req, "Content-Type", ct, sizeof ct) ||
        !signet_portal_content_type_json(ct)) {
        return false;
    }
    return true;
}

static esp_err_t send_forbidden(httpd_req_t *req)
{
    return send_json(req, "403 Forbidden", "{\"error\":\"forbidden request\"}");
}

static bool is_normal_request(httpd_req_t *req)
{
    return req->user_ctx != NULL;
}

static bool tailnet_peer_allowed(int fd)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    memset(&ss, 0, sizeof ss);
    if (fd < 0 || getpeername(fd, (struct sockaddr *)&ss, &sl) != 0) return false;
    if (ss.ss_family == AF_INET) {
        const struct sockaddr_in *s4 = (const struct sockaddr_in *)&ss;
        return signet_net_is_tailnet_v4((const uint8_t *)&s4->sin_addr.s_addr);
    }
    if (ss.ss_family == AF_INET6) {
        const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)&ss;
        const uint8_t *a = (const uint8_t *)&s6->sin6_addr;
        /* IPv4-mapped tailnet address (::ffff:100.64.0.0/10). */
        bool mapped = true;
        for (int i = 0; i < 10; i++) if (a[i] != 0) mapped = false;
        if (mapped && a[10] == 0xff && a[11] == 0xff) return signet_net_is_tailnet_v4(a + 12);
        return signet_net_is_tailnet_v6(a);
    }
    return false;
}

/* The setup portal is intended only for clients on the setup AP. In login
 * probe mode the station interface is up at the same time, so the unauthenticated
 * setup portal must not be reachable on the LAN/station address. Check the
 * local (destination) address, which is 192.168.4.1 only for AP clients. */
static bool setup_ap_local(int fd)
{
    struct sockaddr_storage ss;
    socklen_t sl = sizeof ss;
    memset(&ss, 0, sizeof ss);
    if (fd < 0 || getsockname(fd, (struct sockaddr *)&ss, &sl) != 0) return false;
    bool local_ok = false;
    if (ss.ss_family == AF_INET) {
        const struct sockaddr_in *s4 = (const struct sockaddr_in *)&ss;
        local_ok = ntohl(s4->sin_addr.s_addr) == 0xC0A80401u; /* 192.168.4.1 */
    } else if (ss.ss_family == AF_INET6) {
        const uint8_t *a = (const uint8_t *)&((const struct sockaddr_in6 *)&ss)->sin6_addr;
        bool mapped = true;
        for (int i = 0; i < 10; i++) if (a[i] != 0) mapped = false;
        if (mapped && a[10] == 0xff && a[11] == 0xff) {
            uint32_t ip = ((uint32_t)a[12] << 24) | ((uint32_t)a[13] << 16) |
                          ((uint32_t)a[14] << 8) | (uint32_t)a[15];
            local_ok = ip == 0xC0A80401u;
        }
    }
    if (!local_ok) return false;

    /* Also require the peer to be on the setup SoftAP subnet (192.168.4.0/24)
     * so an APSTA station-side host cannot reach the portal via the AP address. */
    struct sockaddr_storage peer;
    socklen_t pl = sizeof peer;
    memset(&peer, 0, sizeof peer);
    if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0) return false;
    const uint8_t *p = NULL;
    if (peer.ss_family == AF_INET) {
        p = (const uint8_t *)&((const struct sockaddr_in *)&peer)->sin_addr;
    } else if (peer.ss_family == AF_INET6) {
        const uint8_t *a = (const uint8_t *)&((const struct sockaddr_in6 *)&peer)->sin6_addr;
        bool mapped = true;
        for (int i = 0; i < 10; i++) if (a[i] != 0) mapped = false;
        if (mapped && a[10] == 0xff && a[11] == 0xff) p = a + 12;
    }
    return p && p[0] == 192 && p[1] == 168 && p[2] == 4;
}

static void portal_record_activity(void)
{
    __atomic_store_n(&s_last_activity_ms,
                     (uint32_t)(esp_timer_get_time() / 1000),
                     __ATOMIC_RELAXED);
}

uint32_t signet_net_portal_last_activity_ms(void)
{
    return __atomic_load_n(&s_last_activity_ms, __ATOMIC_RELAXED);
}

bool signet_net_portal_busy(void)
{
    return signet_portal_busy_active() != SIGNET_PORTAL_OP_NONE;
}

static bool guard_request(httpd_req_t *req)
{
    int fd = httpd_req_to_sockfd(req);
    if (!is_normal_request(req)) {
        if (!setup_ap_local(fd)) {
            (void)send_json(req, "403 Forbidden",
                            "{\"error\":\"setup portal is only available on the setup access point\"}");
            return false;
        }
        portal_record_activity();
        return true;
    }
    signet_config_t *cfg = malloc(sizeof *cfg);
    if (!cfg) {
        (void)send_json(req, "503 Service Unavailable",
                        "{\"error\":\"out of memory\"}");
        return false;
    }
    bool restricted = load_cfg(cfg) && cfg->web_tailnet_only;
    signet_portal_secure_zero(cfg, sizeof *cfg);
    free(cfg);
    if (restricted && !tailnet_peer_allowed(fd)) {
        (void)send_json(req, "403 Forbidden",
                        "{\"error\":\"web interface is restricted to the tailnet\"}");
        return false;
    }
    portal_record_activity();
    return true;
}

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *body)
{
    if (status) httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    set_security_headers(req);
    return httpd_resp_sendstr(req, body);
}

static esp_err_t send_json_error(httpd_req_t *req, const char *status, const char *msg)
{
    char body[256];
    signet_jbuf_t jb;
    signet_jbuf_init(&jb, body, sizeof body);
    if (!signet_jbuf_append(&jb, "{\"error\":") ||
        !signet_jbuf_append_json_string(&jb, msg ? msg : "error") ||
        !signet_jbuf_append(&jb, "}") || !signet_jbuf_ok(&jb)) {
        return send_json(req, status, "{\"error\":\"bad request\"}");
    }
    return send_json(req, status, body);
}

static esp_err_t send_error(httpd_req_t *req, const char *msg)
{
    return send_json_error(req, "400 Bad Request", msg);
}

static esp_err_t asset_handler(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    size_t len = 0;
    const char *mime = NULL;
    const uint8_t *data = signet_web_asset(req->uri, &len, &mime);
    if (!data) data = signet_web_asset("/", &len, &mime);
    if (!data) return ESP_FAIL;
    httpd_resp_set_type(req, mime);
    set_security_headers(req);
    return httpd_resp_send(req, (const char *)data, len);
}

static esp_err_t api_asset_handler(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    size_t len = 0;
    const char *mime = NULL;
    const uint8_t *data = signet_web_asset(req->uri, &len, &mime);
    if (!data) {
        return send_json_error(req, "404 Not Found", "not found");
    }
    httpd_resp_set_type(req, mime);
    set_security_headers(req);
    return httpd_resp_send(req, (const char *)data, len);
}

static const char *wifi_phase_name(signet_wifi_phase_t phase)
{
    switch (phase) {
    case SIGNET_WIFI_IDLE: return "idle";
    case SIGNET_WIFI_CONNECTING: return "connecting";
    case SIGNET_WIFI_CONNECTED: return "connected";
    case SIGNET_WIFI_ERROR: return "error";
    }
    return "idle";
}

static const char *vpn_phase_name(signet_vpn_phase_t phase)
{
    switch (phase) {
    case SIGNET_VPN_DISABLED: return "disabled";
    case SIGNET_VPN_CONNECTING: return "connecting";
    case SIGNET_VPN_CONNECTED: return "connected";
    case SIGNET_VPN_ERROR: return "error";
    case SIGNET_VPN_NEEDS_LOGIN: return "needs_login";
    }
    return "disabled";
}

static esp_err_t status_get(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    signet_net_status_t st;
    signet_net_get_station_status(&st);
    char login_url[SIGNET_VPN_LOGIN_URL_MAX];
    bool has_login_url = signet_vpn_get_login_url(login_url, sizeof login_url);
    bool setup = !is_normal_request(req);
    bool probe = setup && signet_net_station_active() && s_base.vpn_enabled &&
                 s_base.vpn_auth_key[0] == '\0';
    char fqdn[SIGNET_VPN_FQDN_MAX] = "";
    (void)signet_vpn_get_fqdn(fqdn, sizeof fqdn);
    char cert_domain[SIGNET_VPN_FQDN_MAX] = "";
    (void)signet_cert_get_domain(cert_domain, sizeof cert_domain);
    char cert_error[192] = "";
    (void)signet_cert_get_error(cert_error, sizeof cert_error);
    signet_cert_phase_t cert_phase = signet_cert_get_phase();
    bool cert_ready = signet_cert_is_ready(cert_domain[0] ? cert_domain : fqdn);
    bool https = signet_https_portal_active();
    const esp_partition_t *running = esp_ota_get_running_partition();
    uint8_t wifi_mac_bytes[6] = {0};
    bool has_wifi_mac = esp_wifi_get_mac(WIFI_IF_STA, wifi_mac_bytes) == ESP_OK;
    if (!has_wifi_mac) {
        has_wifi_mac = esp_read_mac(wifi_mac_bytes, ESP_MAC_WIFI_STA) == ESP_OK;
    }
    char wifi_mac[18] = "";
    if (has_wifi_mac) {
        signet_net_format_mac(wifi_mac_bytes, wifi_mac);
    }

    char out[1536];
    char https_url[SIGNET_VPN_FQDN_MAX + 16] = "";
    if (fqdn[0] && https) {
        int hu = snprintf(https_url, sizeof https_url, "https://%s/", fqdn);
        if (hu < 0 || (size_t)hu >= sizeof https_url) https_url[0] = '\0';
    }
    signet_jbuf_t jb;
    signet_jbuf_init(&jb, out, sizeof out);
    signet_jbuf_append_fmt(&jb,
                         "{\"version\":\"0.3.2\",\"setup\":%s,\"wifi\":\"%s\","
                         "\"wifi_mac\":\"%s\",\"vpn\":\"%s\","
                         "\"login_probe\":%s,\"login_url\":",
                         setup ? "true" : "false", wifi_phase_name(st.wifi),
                         wifi_mac, vpn_phase_name(st.vpn),
                         probe ? "true" : "false");
    signet_jbuf_append_json_string(&jb, has_login_url ? login_url : "");
    signet_jbuf_append(&jb, ",\"fqdn\":");
    signet_jbuf_append_json_string(&jb, fqdn);
    signet_jbuf_append(&jb, ",\"cert_status\":");
    signet_jbuf_append_json_string(&jb, signet_cert_phase_name(cert_phase));
    signet_jbuf_append_fmt(&jb, ",\"cert_ready\":%s,\"cert_domain\":",
                         cert_ready ? "true" : "false");
    signet_jbuf_append_json_string(&jb, cert_domain);
    signet_jbuf_append(&jb, ",\"cert_error\":");
    signet_jbuf_append_json_string(&jb, cert_error);
    signet_jbuf_append_fmt(&jb, ",\"https\":%s,\"https_url\":",
                         https ? "true" : "false");
    signet_jbuf_append_json_string(&jb, https_url);
    signet_jbuf_append(&jb, ",\"active_partition\":");
    signet_jbuf_append_json_string(&jb, running ? running->label : "");
    signet_jbuf_append(&jb, "}");
    if (!signet_jbuf_ok(&jb)) {
        signet_portal_secure_zero(login_url, sizeof login_url);
        return send_error(req, "status encoding failed");
    }
    esp_err_t res = send_json(req, NULL, out);
    signet_portal_secure_zero(login_url, sizeof login_url);
    signet_portal_secure_zero(out, sizeof out);
    return res;
}

static bool load_cfg(signet_config_t *cfg)
{
    if (signet_config_nvs_load(cfg) == ESP_OK) return true;
    *cfg = s_base;
    return true;
}

void signet_http_portal_set_base_config(const signet_config_t *cfg)
{
    if (cfg) s_base = *cfg;
}

static esp_err_t config_get(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    signet_config_t *cfg = malloc(sizeof *cfg);
    if (!cfg) return send_error(req, "out of memory");
    if (!load_cfg(cfg)) {
        signet_portal_secure_zero(cfg, sizeof *cfg);
        free(cfg);
        return send_error(req, "no configuration");
    }
    const size_t cap = SIGNET_BODY_MAX;
    char *out = malloc(cap);
    if (!out) {
        signet_portal_secure_zero(cfg, sizeof *cfg);
        free(cfg);
        return send_error(req, "out of memory");
    }
    size_t n = signet_config_public_json(cfg, out, cap);
    esp_err_t err = (n > 0 && n < cap) ? send_json(req, NULL, out)
                                       : send_error(req, "encoding failed");
    free(out);
    signet_portal_secure_zero(cfg, sizeof *cfg);
    free(cfg);
    return err;
}

static bool read_body(httpd_req_t *req, char **out)
{
    if (req->content_len == 0 || req->content_len > SIGNET_BODY_MAX) return false;
    char *buf = malloc(req->content_len + 1);
    if (!buf) return false;
    size_t got = 0;
    unsigned retries = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && retries++ < 3) continue;
        if (r <= 0) {
            signet_portal_secure_zero(buf, req->content_len + 1);
            free(buf);
            return false;
        }
        got += (size_t)r;
        retries = 0;
    }
    buf[got] = 0;
    *out = buf;
    return true;
}

static esp_err_t config_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    if (!require_post_protection(req)) return send_forbidden(req);
    bool normal = is_normal_request(req);
    char *body = NULL;
    if (!read_body(req, &body)) return send_error(req, "invalid body");
    signet_config_t *cfg = malloc(sizeof *cfg);
    if (!cfg) {
        free(body);
        return send_error(req, "out of memory");
    }
    if (!load_cfg(cfg)) {
        free(body);
        signet_portal_secure_zero(cfg, sizeof *cfg);
        free(cfg);
        return send_error(req, "no configuration");
    }
    char err[64] = {0};
    signet_cfg_err_t r = signet_config_apply_json(cfg, body, strlen(body), err, sizeof err);
    signet_portal_secure_zero(body, req->content_len + 1);
    free(body);
    if (r != SIGNET_CFG_OK) {
        signet_portal_secure_zero(cfg, sizeof *cfg);
        free(cfg);
        return send_error(req, err[0] ? err : "invalid configuration");
    }
    r = signet_config_validate(cfg, err, sizeof err);
    if (r != SIGNET_CFG_OK) {
        signet_portal_secure_zero(cfg, sizeof *cfg);
        free(cfg);
        return send_error(req, err[0] ? err : "invalid configuration");
    }
    if (!normal && !signet_net_begin_config_update()) {
        signet_portal_secure_zero(cfg, sizeof *cfg);
        free(cfg);
        return send_json_error(req, "503 Service Unavailable",
                               "setup access point is closing");
    }
    if (signet_config_nvs_save(cfg) != ESP_OK) {
        if (!normal) signet_net_end_config_update();
        signet_portal_secure_zero(cfg, sizeof *cfg);
        free(cfg);
        return send_error(req, "could not save");
    }
    bool login_mode = cfg->vpn_enabled && cfg->vpn_auth_key[0] == '\0';
    if (normal) {
        /* Normal-mode changes restart the node. Browser-login changes need
         * the local setup portal for the AuthURL, so request setup next boot. */
        s_base = *cfg;
        if (login_mode) signet_net_mark_setup_boot_flag();
        esp_err_t e = send_json(req, NULL, login_mode
                                ? "{\"ok\":true,\"reboot\":true,\"setup_login\":true}"
                                : "{\"ok\":true,\"reboot\":true}");
        signet_net_schedule_reboot(800);
        signet_portal_secure_zero(cfg, sizeof *cfg);
        free(cfg);
        return e;
    }
    /* Setup mode applies live: queue the deferred station/AP apply before
     * sending the response (the 250 ms not-before delay lets the response
     * flush), and keep the update guard held until the apply is queued. */
    signet_net_request_config_apply();
    esp_err_t e = send_json(req, NULL, login_mode
                            ? "{\"ok\":true,\"reboot\":false,\"login\":true}"
                            : "{\"ok\":true,\"reboot\":false}");
    signet_net_end_config_update();
    signet_portal_secure_zero(cfg, sizeof *cfg);
    free(cfg);
    return e;
}

static esp_err_t scan_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    if (!require_post_protection(req)) return send_forbidden(req);
    wifi_scan_config_t sc;
    memset(&sc, 0, sizeof sc);
    esp_err_t err = esp_wifi_scan_start(&sc, true);
    if (err != ESP_OK) {
        return send_json(req, NULL, "{\"networks\":[]}");
    }
    uint16_t num = 0;
    esp_wifi_scan_get_ap_num(&num);
    if (num > 16) num = 16;
    wifi_ap_record_t *rec = num ? calloc(num, sizeof *rec) : NULL;
    if (num && !rec) return send_error(req, "out of memory");
    if (rec && esp_wifi_scan_get_ap_records(&num, rec) != ESP_OK) num = 0;
    if (rec) {
        for (uint16_t i = 0; i < num; i++) {
            for (uint16_t j = i + 1; j < num; j++) {
                if (rec[j].rssi > rec[i].rssi) {
                    wifi_ap_record_t t = rec[i];
                    rec[i] = rec[j];
                    rec[j] = t;
                }
            }
        }
    }
    char *out = malloc(4096);
    if (!out) {
        free(rec);
        return send_error(req, "out of memory");
    }
    signet_jbuf_t jb;
    signet_jbuf_init(&jb, out, 4096);
    signet_jbuf_append(&jb, "{\"networks\":[");
    bool first = true;
    for (uint16_t i = 0; rec && i < num; i++) {
        char ssid[33];
        size_t slen = strnlen((const char *)rec[i].ssid, sizeof rec[i].ssid);
        if (slen == 0) continue;
        memcpy(ssid, rec[i].ssid, slen);
        ssid[slen] = '\0';
        const char *security = signet_wifi_security_name(
            signet_wifi_security_from_auth((int)rec[i].authmode));

        size_t save = jb.len;
        bool ok = signet_jbuf_append(&jb, first ? "{\"ssid\":" : ",{\"ssid\":");
        if (ok) ok = signet_jbuf_append_json_string(&jb, ssid);
        if (ok) ok = signet_jbuf_append(&jb, ",\"security\":");
        if (ok) ok = signet_jbuf_append_json_string(&jb, security);
        if (ok) ok = signet_jbuf_append_fmt(&jb, ",\"rssi\":%d,\"auth\":%d}",
                                          rec[i].rssi, (int)rec[i].authmode);
        if (!ok || !signet_jbuf_ok(&jb)) {
            jb.len = save;
            jb.failed = false;
            if (jb.cap) jb.buf[jb.len] = '\0';
            break;
        }
        first = false;
    }
    signet_jbuf_append(&jb, "]}");
    free(rec);
    if (!signet_jbuf_ok(&jb)) {
        free(out);
        return send_error(req, "scan encoding failed");
    }
    esp_err_t e = send_json(req, NULL, out);
    free(out);
    return e;
}

/* GET /api/console[?after=<cursor>]: read-only mirror of the ESP_LOG ring.
 * Returns plain log text plus the next cursor and dropped-byte headers. */
static esp_err_t console_get(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;

    bool has_after = false;
    uint32_t after = 0;
    size_t qlen = httpd_req_get_url_query_len(req);
    if (qlen > 0) {
        char query[32];
        if (qlen >= sizeof query ||
            httpd_req_get_url_query_str(req, query, sizeof query) != ESP_OK ||
            !signet_portal_console_query(query, &has_after, &after)) {
            return send_error(req, "invalid cursor");
        }
    }

    signet_console_read_t snap;
    signet_console_read(has_after, after, s_console_body, sizeof s_console_body, &snap);

    char cursor_hdr[16];
    char dropped_hdr[16];
    if (!signet_portal_format_u32(snap.next_cursor, cursor_hdr, sizeof cursor_hdr) ||
        !signet_portal_format_u32(snap.dropped, dropped_hdr, sizeof dropped_hdr)) {
        return send_error(req, "console encoding failed");
    }

    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    set_security_headers(req);
    httpd_resp_set_hdr(req, "X-Signet-Console-Cursor", cursor_hdr);
    httpd_resp_set_hdr(req, "X-Signet-Console-Dropped", dropped_hdr);
    if (snap.len == 0) return httpd_resp_send(req, NULL, 0);
    return httpd_resp_send(req, s_console_body, (ssize_t)snap.len);
}

static bool parse_decimal_size(const char *s, size_t *out)
{
    if (!s || s[0] == '\0' || !out) return false;
    size_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        size_t d = (size_t)(*p - '0');
        if (v > (SIZE_MAX - d) / 10u) return false;
        v = v * 10u + d;
    }
    *out = v;
    return true;
}

static void ota_ui_capture_prior(void)
{
    signet_state_id_t state = signet_ui_get_state();
    if (state >= SIGNET_STATE_BOOT && state <= SIGNET_STATE_LAST_BUILTIN &&
        state != SIGNET_STATE_OTA_UPDATING && state != SIGNET_STATE_OTA_SUCCESS &&
        state != SIGNET_STATE_OTA_ERROR) {
        s_ota_prior_state = state;
    } else {
        s_ota_prior_state = SIGNET_STATE_ONLINE;
    }
}

static void ota_ui_restore_cb(void *arg)
{
    (void)arg;
    if (signet_ui_get_state() == SIGNET_STATE_OTA_ERROR)
        signet_ui_set_system_state(s_ota_prior_state);
}

static void ota_ui_cancel_restore(void)
{
    if (s_ota_ui_timer) esp_timer_stop(s_ota_ui_timer);
}

static void ota_ui_schedule_restore(uint32_t delay_ms)
{
    if (!s_ota_ui_timer) {
        const esp_timer_create_args_t args = {
            .callback = ota_ui_restore_cb,
            .name = "signet_ota_ui",
        };
        if (esp_timer_create(&args, &s_ota_ui_timer) != ESP_OK) {
            s_ota_ui_timer = NULL;
            ESP_LOGW(TAG, "OTA UI restore timer unavailable");
            return;
        }
    }
    esp_timer_stop(s_ota_ui_timer);
    if (esp_timer_start_once(s_ota_ui_timer, (uint64_t)delay_ms * 1000ULL) != ESP_OK)
        ESP_LOGW(TAG, "could not schedule OTA UI restore");
}

static void ota_ui_progress(size_t written, size_t total)
{
    const signet_ui_state_desc_t *base = signet_ui_builtin_state(SIGNET_STATE_OTA_UPDATING);
    if (!base) return;
    signet_ui_state_desc_t desc;
    if (signet_ota_progress_desc(base, written, total, &desc))
        signet_ui_set_system_custom_state(&desc);
}

static esp_err_t ota_fail(httpd_req_t *req, const char *status, const char *msg)
{
    signet_portal_busy_end(SIGNET_PORTAL_OP_OTA);
    signet_ui_set_system_state(SIGNET_STATE_OTA_ERROR);
    ota_ui_schedule_restore(SIGNET_OTA_UI_ERROR_MS);
    ESP_LOGW(TAG, "OTA failure: %s", msg ? msg : "error");
    return send_json_error(req, status, msg);
}

bool signet_portal_ota_active(void)
{
    return signet_portal_busy_active() == SIGNET_PORTAL_OP_OTA;
}

/* POST /api/ota: stream a firmware image from the tailnet HTTPS portal into
 * the inactive OTA slot. The body must be application/octet-stream with an
 * explicit decimal Content-Length. */
static esp_err_t ota_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    if (!require_post_headers(req)) return send_forbidden(req);
    if (!is_normal_request(req)) return send_forbidden(req);
    if (!signet_portal_busy_begin(SIGNET_PORTAL_OP_OTA)) {
        return send_json_error(req, "409 Conflict", "busy");
    }
    ota_ui_cancel_restore();
    ota_ui_capture_prior();

    char cl[24];
    size_t len = 0;
    if (!get_header(req, "Content-Length", cl, sizeof cl) ||
        !parse_decimal_size(cl, &len)) {
        return ota_fail(req, "400 Bad Request", "invalid Content-Length");
    }
    if (len != req->content_len) {
        return ota_fail(req, "400 Bad Request", "Content-Length mismatch");
    }

    char ct[64];
    if (!get_header(req, "Content-Type", ct, sizeof ct) ||
        !signet_ota_is_octet_stream(ct)) {
        return ota_fail(req, "400 Bad Request", "expected application/octet-stream");
    }

    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        return ota_fail(req, "500 Internal Server Error", "no OTA update partition");
    }
    if (!signet_ota_length_valid(len, part->size)) {
        const char *status = (len == 0) ? "400 Bad Request" : "413 Payload Too Large";
        return ota_fail(req, status, "invalid content length");
    }

    esp_ota_handle_t ota = 0;
    esp_err_t err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA begin failed: %s", esp_err_to_name(err));
        return ota_fail(req, "500 Internal Server Error", "OTA begin failed");
    }
    ESP_LOGW(TAG, "OTA upload started: %u bytes to %s",
             (unsigned)len, part->label);

    uint8_t *buf = malloc(SIGNET_OTA_BUF_SIZE);
    if (!buf) {
        esp_ota_abort(ota);
        return ota_fail(req, "500 Internal Server Error", "out of memory");
    }

    size_t received = 0;
    int timeouts = 0;
    uint32_t last_pct = 0;
    size_t last_ui_bytes = 0;
    bool write_failed = false;
    ota_ui_progress(0, len);
    while (received < len) {
        size_t want = len - received;
        if (want > SIGNET_OTA_BUF_SIZE) want = SIGNET_OTA_BUF_SIZE;
        int n = httpd_req_recv(req, (char *)buf, want);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= 6) continue;
        if (n <= 0) {
            err = ESP_FAIL;
            break;
        }
        timeouts = 0;
        err = esp_ota_write(ota, buf, (size_t)n);
        if (err != ESP_OK) {
            write_failed = true;
            break;
        }
        received += (size_t)n;
        uint32_t pct = (uint32_t)(((uint64_t)received * 100u) / (uint64_t)len);
        if (received == len || pct >= last_pct + SIGNET_OTA_PROGRESS_PCT_STEP ||
            received - last_ui_bytes >= SIGNET_OTA_PROGRESS_BYTES_STEP) {
            ota_ui_progress(received, len);
            last_pct = pct;
            last_ui_bytes = received;
        }
    }
    free(buf);
    if (err != ESP_OK || received != len) {
        esp_ota_abort(ota);
        ESP_LOGE(TAG, "OTA upload failed after %u/%u bytes: %s",
                 (unsigned)received, (unsigned)len,
                 write_failed ? esp_err_to_name(err) : "incomplete upload");
        return write_failed
            ? ota_fail(req, "500 Internal Server Error", "flash write failed")
            : ota_fail(req, "400 Bad Request", "upload failed or truncated");
    }

    err = esp_ota_end(ota);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA image rejected: %s", esp_err_to_name(err));
        return ota_fail(req, "400 Bad Request", "image rejected");
    }
    err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA set boot partition failed: %s", esp_err_to_name(err));
        return ota_fail(req, "500 Internal Server Error",
                        "could not select boot partition");
    }

    char out[128];
    signet_jbuf_t jb;
    signet_jbuf_init(&jb, out, sizeof out);
    signet_jbuf_append(&jb, "{\"ok\":true,\"partition\":");
    signet_jbuf_append_json_string(&jb, part->label);
    signet_jbuf_append_fmt(&jb, ",\"bytes\":%u,\"restarting\":true}",
                         (unsigned)received);
    if (!signet_jbuf_ok(&jb))
        return ota_fail(req, "500 Internal Server Error", "response encoding failed");

    ESP_LOGW(TAG, "OTA image written to %s; restarting", part->label);
    const signet_ui_state_desc_t *success =
        signet_ui_builtin_state(SIGNET_STATE_OTA_SUCCESS);
    uint32_t reboot_ms = signet_ota_success_reboot_ms(success);
    signet_ui_set_system_state(SIGNET_STATE_OTA_SUCCESS);
    /* Keep OTA_SUCCESS visible through its full animation until reboot; the
     * error restore timer must not replace it before the restart. */
    esp_err_t res = send_json(req, NULL, out);
    signet_portal_busy_end(SIGNET_PORTAL_OP_OTA);
    signet_net_schedule_reboot(reboot_ms);
    return res;
}

/* POST /api/agent/request: relay one bounded SSH-agent request frame to the
 * USB HID agent runtime. Only registered on the normal tailnet HTTPS portal. */
static esp_err_t agent_request_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    if (!is_normal_request(req)) return send_forbidden(req);
    if (!require_post_headers(req)) {
        return send_json(req, "400 Bad Request", "{\"error\":\"bad request\"}");
    }

    char ct[64];
    if (!get_header(req, "Content-Type", ct, sizeof ct) ||
        !signet_ota_is_octet_stream(ct)) {
        return send_json(req, "400 Bad Request", "{\"error\":\"bad request\"}");
    }

    char cl[24];
    size_t len = 0;
    if (!get_header(req, "Content-Length", cl, sizeof cl) ||
        !parse_decimal_size(cl, &len) ||
        len < 5 || len > SIGNET_AGENT_MAX_MESSAGE ||
        len != req->content_len) {
        return send_json(req, "400 Bad Request", "{\"error\":\"bad request\"}");
    }

    if (!signet_portal_busy_begin(SIGNET_PORTAL_OP_AGENT)) {
        return send_json(req, "409 Conflict", "{\"error\":\"busy\"}");
    }

    static uint8_t s_agent_req[SIGNET_AGENT_MAX_MESSAGE];
    static uint8_t s_agent_resp[SIGNET_AGENT_MAX_MESSAGE];

    size_t got = 0;
    int timeouts = 0;
    bool timed_out = false;
    while (got < len) {
        int n = httpd_req_recv(req, (char *)s_agent_req + got, len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= 6) continue;
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            timed_out = true;
            break;
        }
        if (n <= 0) break;
        timeouts = 0;
        got += (size_t)n;
    }
    if (got != len) {
        signet_portal_busy_end(SIGNET_PORTAL_OP_AGENT);
        return timed_out
            ? send_json(req, "408 Request Timeout", "{\"error\":\"timeout\"}")
            : send_json(req, "400 Bad Request", "{\"error\":\"bad request\"}");
    }

    size_t resp_len = 0;
    bool ok = signet_agent_handle_http_request(s_agent_req, len, s_agent_resp,
                                             sizeof s_agent_resp, &resp_len);
    if (!ok || resp_len == 0 || resp_len > sizeof s_agent_resp) {
        signet_portal_busy_end(SIGNET_PORTAL_OP_AGENT);
        return send_json(req, "500 Internal Server Error",
                         "{\"error\":\"agent failure\"}");
    }

    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    esp_err_t res = httpd_resp_send(req, (const char *)s_agent_resp,
                                    (ssize_t)resp_len);
    signet_portal_busy_end(SIGNET_PORTAL_OP_AGENT);
    return res;
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    if (!require_post_protection(req)) return send_forbidden(req);
    esp_err_t e = send_json(req, NULL, "{\"ok\":true,\"reboot\":true}");
    signet_net_schedule_reboot(500);
    return e;
}

/* POST /api/factory-reset: schedule a full NVS wipe and reboot. Registered
 * only on the normal HTTPS portal, and restricted to a tailnet peer even when
 * web_tailnet_only is disabled. The handler never erases NVS itself. */
static esp_err_t factory_reset_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    if (!require_post_protection(req)) return send_forbidden(req);
    if (!is_normal_request(req)) return send_forbidden(req);
    if (!tailnet_peer_allowed(httpd_req_to_sockfd(req))) {
        return send_json_error(req, "403 Forbidden",
                               "factory reset is only available to tailnet peers");
    }
    if (signet_portal_busy_active() != SIGNET_PORTAL_OP_NONE) {
        return send_json_error(req, "409 Conflict", "busy");
    }
    char *body = NULL;
    if (!read_body(req, &body)) return send_error(req, "invalid body");
    const char expected[] = "{\"confirm\":\"factory-reset\"}";
    bool confirmed = req->content_len == sizeof expected - 1 &&
                     memcmp(body, expected, sizeof expected - 1) == 0;
    signet_portal_secure_zero(body, req->content_len + 1);
    free(body);
    if (!confirmed) return send_error(req, "invalid confirmation");
    esp_err_t e = send_json(req, NULL,
                            "{\"ok\":true,\"factory_reset\":true,\"reboot\":true}");
    signet_net_schedule_factory_reset(500);
    return e;
}

static esp_err_t redirect_handler(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    set_security_headers(req);
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t catchall_handler(httpd_req_t *req)
{
    if (is_normal_request(req)) return asset_handler(req);
    return redirect_handler(req);
}

static esp_err_t register_portal_routes(httpd_handle_t server, bool normal)
{
    static const struct {
        const char *uri;
        httpd_method_t method;
        esp_err_t (*handler)(httpd_req_t *);
        bool normal_only;
    } defs[] = {
        {"/", HTTP_GET, asset_handler, false},
        {"/index.html", HTTP_GET, asset_handler, false},
        {"/portal.css", HTTP_GET, asset_handler, false},
        {"/portal.js", HTTP_GET, asset_handler, false},
        {"/api/status", HTTP_GET, status_get, false},
        {"/api/console", HTTP_GET, console_get, false},
        {"/api/config", HTTP_GET, config_get, false},
        {"/api/config", HTTP_POST, config_post, false},
        {"/api/scan", HTTP_POST, scan_post, false},
        {"/api/reboot", HTTP_POST, reboot_post, false},
        {"/api/factory-reset", HTTP_POST, factory_reset_post, true},
        {"/api/ota", HTTP_POST, ota_post, true},
        {"/api/agent/request", HTTP_POST, agent_request_post, true},
        {"/api", HTTP_GET, api_asset_handler, false},
        {"/api/", HTTP_GET, api_asset_handler, false},
        {"/api/docs.css", HTTP_GET, api_asset_handler, false},
        {"/api/docs.js", HTTP_GET, api_asset_handler, false},
        {"/api/openapi.json", HTTP_GET, api_asset_handler, false},
        {"/api/*", HTTP_GET, api_asset_handler, false},
        {"/*", HTTP_GET, catchall_handler, false},
    };
    void *ctx = normal ? (void *)(uintptr_t)1 : NULL;
    for (size_t i = 0; i < sizeof defs / sizeof defs[0]; i++) {
        if (defs[i].normal_only && !normal) continue;
        httpd_uri_t route = {
            .uri = defs[i].uri,
            .method = defs[i].method,
            .handler = defs[i].handler,
            .user_ctx = ctx,
        };
        esp_err_t err = httpd_register_uri_handler(server, &route);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

esp_err_t signet_http_portal_start(const signet_config_t *existing)
{
    if (s_server) return ESP_OK;
    signet_https_portal_stop();
    if (existing) s_base = *existing;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 24;
    cfg.max_open_sockets = 3;
    cfg.lru_purge_enable = true;
    cfg.stack_size = 12288;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) return err;
    err = register_portal_routes(s_server, false);
    if (err != ESP_OK) {
        httpd_stop(s_server);
        s_server = NULL;
    }
    return err;
}

void signet_http_portal_stop(void)
{
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
}

esp_err_t signet_https_portal_start(void)
{
    if (s_https_server) return ESP_OK;
    char *cert = NULL;
    char *key = NULL;
    size_t cert_len = 0, key_len = 0;
    if (!signet_cert_copy_pem_alloc(&cert, &cert_len, &key, &key_len)) {
        free(cert);
        free(key);
        return ESP_ERR_NOT_FOUND;
    }
    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.servercert = (const uint8_t *)cert;
    cfg.servercert_len = cert_len;
    cfg.prvtkey_pem = (const uint8_t *)key;
    cfg.prvtkey_len = key_len;
    cfg.httpd.max_uri_handlers = 24;
    cfg.httpd.stack_size = 16384;
    cfg.httpd.max_open_sockets = 3;
    cfg.httpd.lru_purge_enable = true;
    cfg.httpd.uri_match_fn = httpd_uri_match_wildcard;
    esp_err_t err = httpd_ssl_start(&s_https_server, &cfg);
    /* httpd_ssl_start() copies both PEM buffers internally. Wipe our private
     * key copy before returning it to the heap. */
    signet_portal_secure_zero(key, key_len);
    free(cert);
    free(key);
    if (err != ESP_OK) {
        s_https_server = NULL;
        return err;
    }
    err = register_portal_routes(s_https_server, true);
    if (err != ESP_OK) {
        httpd_ssl_stop(s_https_server);
        s_https_server = NULL;
    }
    return err;
}

void signet_https_portal_stop(void)
{
    if (s_https_server) {
        httpd_ssl_stop(s_https_server);
        s_https_server = NULL;
    }
}

bool signet_https_portal_active(void)
{
    return s_https_server != NULL;
}
