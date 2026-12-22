#include "net_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include "mira_cert.h"
#include "mira_config.h"
#include "mira_net.h"
#include "mira_net_logic.h"
#include "mira_web.h"

#define MIRA_BODY_MAX 8192
static httpd_handle_t s_server;
static httpd_handle_t s_https_server;
static mira_config_t s_base;
static const char *TAG = "mira_portal";

static size_t append_escaped(char *dst, size_t cap, size_t pos, const char *s);
static esp_err_t send_json(httpd_req_t *req, const char *status, const char *body);
static bool load_cfg(mira_config_t *cfg);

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
        return mira_net_is_tailnet_v4((const uint8_t *)&s4->sin_addr.s_addr);
    }
    if (ss.ss_family == AF_INET6) {
        const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)&ss;
        const uint8_t *a = (const uint8_t *)&s6->sin6_addr;
        /* IPv4-mapped tailnet address (::ffff:100.64.0.0/10). */
        bool mapped = true;
        for (int i = 0; i < 10; i++) if (a[i] != 0) mapped = false;
        if (mapped && a[10] == 0xff && a[11] == 0xff) return mira_net_is_tailnet_v4(a + 12);
        return mira_net_is_tailnet_v6(a);
    }
    return false;
}

static bool guard_request(httpd_req_t *req)
{
    if (!is_normal_request(req)) return true;
    mira_config_t cfg;
    if (load_cfg(&cfg) && cfg.web_tailnet_only) {
        if (!tailnet_peer_allowed(httpd_req_to_sockfd(req))) {
            (void)send_json(req, "403 Forbidden",
                            "{\"error\":\"web interface is restricted to the tailnet\"}");
            return false;
        }
    }
    return true;
}

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *body)
{
    if (status) httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t send_error(httpd_req_t *req, const char *msg)
{
    char body[160];
    snprintf(body, sizeof body, "{\"error\":\"%s\"}", msg);
    return send_json(req, "400 Bad Request", body);
}

static esp_err_t asset_handler(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    size_t len = 0;
    const char *mime = NULL;
    const uint8_t *data = mira_web_asset(req->uri, &len, &mime);
    if (!data) data = mira_web_asset("/", &len, &mime);
    if (!data) return ESP_FAIL;
    httpd_resp_set_type(req, mime);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char *)data, len);
}

static const char *wifi_phase_name(mira_wifi_phase_t phase)
{
    switch (phase) {
    case MIRA_WIFI_IDLE: return "idle";
    case MIRA_WIFI_CONNECTING: return "connecting";
    case MIRA_WIFI_CONNECTED: return "connected";
    case MIRA_WIFI_ERROR: return "error";
    }
    return "idle";
}

static const char *vpn_phase_name(mira_vpn_phase_t phase)
{
    switch (phase) {
    case MIRA_VPN_DISABLED: return "disabled";
    case MIRA_VPN_CONNECTING: return "connecting";
    case MIRA_VPN_CONNECTED: return "connected";
    case MIRA_VPN_ERROR: return "error";
    case MIRA_VPN_NEEDS_LOGIN: return "needs_login";
    }
    return "disabled";
}

static esp_err_t status_get(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    mira_net_status_t st;
    mira_net_get_station_status(&st);
    char login_url[MIRA_VPN_LOGIN_URL_MAX];
    bool has_login_url = mira_vpn_get_login_url(login_url, sizeof login_url);
    bool probe = mira_net_station_active();
    char fqdn[MIRA_VPN_FQDN_MAX] = "";
    (void)mira_vpn_get_fqdn(fqdn, sizeof fqdn);
    char cert_domain[MIRA_VPN_FQDN_MAX] = "";
    (void)mira_cert_get_domain(cert_domain, sizeof cert_domain);
    char cert_error[192] = "";
    (void)mira_cert_get_error(cert_error, sizeof cert_error);
    mira_cert_phase_t cert_phase = mira_cert_get_phase();
    bool cert_ready = mira_cert_is_ready(cert_domain[0] ? cert_domain : fqdn);
    bool setup = !is_normal_request(req);
    bool https = mira_https_portal_active();

    char out[1536];
    int n = snprintf(out, sizeof out,
                     "{\"version\":\"0.1.0\",\"setup\":%s,\"wifi\":\"%s\","
                     "\"vpn\":\"%s\",\"login_probe\":%s,\"login_url\":\"",
                     setup ? "true" : "false", wifi_phase_name(st.wifi),
                     vpn_phase_name(st.vpn), probe ? "true" : "false");
    if (n < 0 || (size_t)n >= sizeof out) return send_error(req, "status encoding failed");
    size_t pos = append_escaped(out, sizeof out, (size_t)n,
                                has_login_url ? login_url : "");
    pos += (size_t)snprintf(out + pos, sizeof out - pos, "\",\"fqdn\":\"");
    pos = append_escaped(out, sizeof out, pos, fqdn);
    pos += (size_t)snprintf(out + pos, sizeof out - pos,
                            "\",\"cert_status\":\"%s\",\"cert_ready\":%s,\"cert_domain\":\"",
                            mira_cert_phase_name(cert_phase), cert_ready ? "true" : "false");
    pos = append_escaped(out, sizeof out, pos, cert_domain);
    pos += (size_t)snprintf(out + pos, sizeof out - pos, "\",\"cert_error\":\"");
    pos = append_escaped(out, sizeof out, pos, cert_error);
    char https_url[MIRA_VPN_FQDN_MAX + 16] = "";
    if (fqdn[0] && https) snprintf(https_url, sizeof https_url, "https://%s/", fqdn);
    pos += (size_t)snprintf(out + pos, sizeof out - pos, "\",\"https\":%s,\"https_url\":\"",
                            https ? "true" : "false");
    pos = append_escaped(out, sizeof out, pos, https_url);
    snprintf(out + pos, sizeof out - pos, "\"}");
    return send_json(req, NULL, out);
}

static bool load_cfg(mira_config_t *cfg)
{
    if (mira_config_nvs_load(cfg) == ESP_OK) return true;
    *cfg = s_base;
    return true;
}

static esp_err_t config_get(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    mira_config_t cfg;
    if (!load_cfg(&cfg)) return send_error(req, "no configuration");
    char *out = malloc(1024);
    if (!out) return send_error(req, "out of memory");
    size_t n = mira_config_public_json(&cfg, out, 1024);
    esp_err_t err = (n > 0) ? send_json(req, NULL, out) : send_error(req, "encoding failed");
    free(out);
    return err;
}

static bool read_body(httpd_req_t *req, char **out)
{
    if (req->content_len == 0 || req->content_len > MIRA_BODY_MAX) return false;
    char *buf = malloc(req->content_len + 1);
    if (!buf) return false;
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r <= 0) {
            free(buf);
            return false;
        }
        got += (size_t)r;
    }
    buf[got] = 0;
    *out = buf;
    return true;
}

static esp_err_t config_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    bool normal = is_normal_request(req);
    char *body = NULL;
    if (!read_body(req, &body)) return send_error(req, "invalid body");
    mira_config_t cfg;
    load_cfg(&cfg);
    char err[64] = {0};
    mira_cfg_err_t r = mira_config_apply_json(&cfg, body, strlen(body), err, sizeof err);
    free(body);
    if (r != MIRA_CFG_OK) return send_error(req, err[0] ? err : "invalid configuration");
    r = mira_config_validate(&cfg, err, sizeof err);
    if (r != MIRA_CFG_OK) return send_error(req, err[0] ? err : "invalid configuration");
    if (mira_config_nvs_save(&cfg) != ESP_OK) return send_error(req, "could not save");
    s_base = cfg;
    bool login_mode = cfg.vpn_enabled && cfg.vpn_auth_key[0] == '\0';
    if (normal) {
        /* Normal-mode changes restart the node. Browser-login changes need
         * the local setup portal for the AuthURL, so request setup next boot. */
        if (login_mode) mira_net_mark_setup_boot_flag();
        esp_err_t e = send_json(req, NULL, login_mode
                                ? "{\"ok\":true,\"reboot\":true,\"setup_login\":true}"
                                : "{\"ok\":true,\"reboot\":true}");
        mira_net_schedule_reboot(800);
        return e;
    }
    if (login_mode) {
        /* Browser login mode: keep the setup AP/portal open, run the station
         * probe alongside it and show the AuthURL on this page. */
        mira_net_stop_station();
        esp_err_t serr = mira_net_start_station(&cfg, 0);
        if (serr == ESP_OK) {
            return send_json(req, NULL,
                             "{\"ok\":true,\"reboot\":false,\"login\":true}");
        }
        ESP_LOGW(TAG, "login probe start failed: %s; rebooting instead",
                 esp_err_to_name(serr));
    }
    esp_err_t e = send_json(req, NULL, "{\"ok\":true,\"reboot\":true}");
    mira_net_schedule_reboot(800);
    return e;
}

static size_t append_escaped(char *dst, size_t cap, size_t pos, const char *s)
{
    for (; *s && pos + 8 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            dst[pos++] = '\\';
            dst[pos++] = (char)c;
        } else if (c < 0x20) {
            pos += (size_t)snprintf(dst + pos, cap - pos, "\\u%04x", c);
        } else {
            dst[pos++] = (char)c;
        }
    }
    dst[pos] = 0;
    return pos;
}

static esp_err_t scan_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    wifi_scan_config_t sc;
    memset(&sc, 0, sizeof sc);
    esp_err_t err = esp_wifi_scan_start(&sc, true);
    char *out = malloc(2048);
    if (!out) return send_error(req, "out of memory");
    if (err != ESP_OK) {
        free(out);
        return send_json(req, NULL, "{\"networks\":[]}");
    }
    uint16_t num = 0;
    esp_wifi_scan_get_ap_num(&num);
    if (num > 16) num = 16;
    wifi_ap_record_t *rec = num ? calloc(num, sizeof *rec) : NULL;
    if (rec) esp_wifi_scan_get_ap_records(&num, rec);
    for (uint16_t i = 0; i < num; i++) {
        for (uint16_t j = i + 1; j < num; j++) {
            if (rec[j].rssi > rec[i].rssi) {
                wifi_ap_record_t t = rec[i];
                rec[i] = rec[j];
                rec[j] = t;
            }
        }
    }
    size_t pos = (size_t)snprintf(out, 2048, "{\"networks\":[");
    for (uint16_t i = 0; rec && i < num && pos + 100 < 2048; i++) {
        if (i) out[pos++] = ',';
        pos += (size_t)snprintf(out + pos, 2048 - pos, "{\"ssid\":\"");
        pos = append_escaped(out, 2048, pos, (const char *)rec[i].ssid);
        pos += (size_t)snprintf(out + pos, 2048 - pos,
                                "\",\"rssi\":%d,\"auth\":%d}", rec[i].rssi, (int)rec[i].authmode);
    }
    snprintf(out + pos, 2048 - pos, "]}");
    free(rec);
    esp_err_t e = send_json(req, NULL, out);
    free(out);
    return e;
}

static esp_err_t reboot_post(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    esp_err_t e = send_json(req, NULL, "{\"ok\":true,\"reboot\":true}");
    mira_net_schedule_reboot(500);
    return e;
}

static esp_err_t redirect_handler(httpd_req_t *req)
{
    if (!guard_request(req)) return ESP_OK;
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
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
    } defs[] = {
        {"/", HTTP_GET, asset_handler},
        {"/index.html", HTTP_GET, asset_handler},
        {"/portal.css", HTTP_GET, asset_handler},
        {"/portal.js", HTTP_GET, asset_handler},
        {"/api/status", HTTP_GET, status_get},
        {"/api/config", HTTP_GET, config_get},
        {"/api/config", HTTP_POST, config_post},
        {"/api/scan", HTTP_POST, scan_post},
        {"/api/reboot", HTTP_POST, reboot_post},
        {"/*", HTTP_GET, catchall_handler},
    };
    void *ctx = normal ? (void *)(uintptr_t)1 : NULL;
    for (size_t i = 0; i < sizeof defs / sizeof defs[0]; i++) {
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

esp_err_t mira_http_portal_start(const mira_config_t *existing)
{
    if (s_server) return ESP_OK;
    mira_https_portal_stop();
    if (existing) s_base = *existing;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 12;
    cfg.stack_size = 6144;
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

void mira_http_portal_stop(void)
{
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
}

esp_err_t mira_https_portal_start(void)
{
    if (s_https_server) return ESP_OK;
    char *cert = malloc(MIRA_CERT_PEM_MAX);
    char *key = malloc(MIRA_CERT_KEY_MAX);
    if (!cert || !key) {
        free(cert);
        free(key);
        return ESP_ERR_NO_MEM;
    }
    size_t cert_len = 0, key_len = 0;
    if (!mira_cert_copy_pem(cert, MIRA_CERT_PEM_MAX, &cert_len,
                            key, MIRA_CERT_KEY_MAX, &key_len)) {
        free(cert);
        free(key);
        return ESP_ERR_NOT_FOUND;
    }
    httpd_ssl_config_t cfg = HTTPD_SSL_CONFIG_DEFAULT();
    cfg.servercert = (const uint8_t *)cert;
    cfg.servercert_len = cert_len;
    cfg.prvtkey_pem = (const uint8_t *)key;
    cfg.prvtkey_len = key_len;
    cfg.httpd.max_uri_handlers = 12;
    cfg.httpd.stack_size = 10240;
    cfg.httpd.max_open_sockets = 3;
    cfg.httpd.lru_purge_enable = true;
    cfg.httpd.uri_match_fn = httpd_uri_match_wildcard;
    esp_err_t err = httpd_ssl_start(&s_https_server, &cfg);
    /* httpd_ssl_start() copies both PEM buffers internally. */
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

void mira_https_portal_stop(void)
{
    if (s_https_server) {
        httpd_ssl_stop(s_https_server);
        s_https_server = NULL;
    }
}

bool mira_https_portal_active(void)
{
    return s_https_server != NULL;
}
