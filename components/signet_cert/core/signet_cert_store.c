#include "signet_cert_store.h"

#include <string.h>
#include "nvs.h"

/* Storage keys are preserved literals shared with earlier firmware; keep them
 * unchanged so OTA reuses existing certificates and ACME account metadata. */
static const char *const KEY_CERT = "cert";
static const char *const KEY_KEY = "key";
static const char *const KEY_DOMAIN = "domain";
static volatile bool s_factory_reset_shutdown;

const char *signet_cert_store_namespace(void)
{
    return SIGNET_CERT_NVS_NAMESPACE;
}

void signet_cert_store_set_factory_reset_shutdown(bool shutdown)
{
    s_factory_reset_shutdown = shutdown;
}

bool signet_cert_store_factory_reset_shutdown(void)
{
    return s_factory_reset_shutdown;
}

bool signet_cert_store_load_blob(const char *key, char *buf, size_t cap,
                                 size_t *out_len)
{
    if (!key || !buf || cap == 0) return false;
    nvs_handle_t h;
    if (nvs_open(SIGNET_CERT_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = cap;
    esp_err_t err = nvs_get_blob(h, key, buf, &len);
    nvs_close(h);
    if (err != ESP_OK || len == 0 || len > cap) return false;
    if (buf[len - 1] != '\0') {
        if (len >= cap) return false;
        buf[len] = '\0';
        len++;
    }
    if (out_len) *out_len = len;
    return true;
}

bool signet_cert_store_load_str(const char *key, char *buf, size_t cap)
{
    if (!key || !buf || cap == 0) return false;
    nvs_handle_t h;
    if (nvs_open(SIGNET_CERT_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = cap;
    esp_err_t err = nvs_get_str(h, key, buf, &len);
    nvs_close(h);
    return err == ESP_OK && buf[0] != '\0';
}

bool signet_cert_store_save_blob(const char *key, const char *data, size_t len)
{
    if (s_factory_reset_shutdown) return false;
    if (!key || !data) return false;
    nvs_handle_t h;
    if (nvs_open(SIGNET_CERT_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(h, key, data, len);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

bool signet_cert_store_save_str(const char *key, const char *value)
{
    if (s_factory_reset_shutdown) return false;
    if (!key || !value) return false;
    nvs_handle_t h;
    if (nvs_open(SIGNET_CERT_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_str(h, key, value);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

void signet_cert_store_erase(const char *key)
{
    if (s_factory_reset_shutdown) return;
    if (!key) return;
    nvs_handle_t h;
    if (nvs_open(SIGNET_CERT_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_erase_key(h, key) == ESP_OK) (void)nvs_commit(h);
    nvs_close(h);
}

bool signet_cert_store_load_identity(char *cert, size_t cert_cap, size_t *cert_len,
                                     char *key, size_t key_cap, size_t *key_len,
                                     char *domain, size_t domain_cap)
{
    if (!cert || !key || !domain || cert_cap == 0 || key_cap == 0 || domain_cap == 0) {
        return false;
    }
    size_t clen = 0;
    size_t klen = 0;
    if (!signet_cert_store_load_blob(KEY_CERT, cert, cert_cap, &clen) ||
        !signet_cert_store_load_blob(KEY_KEY, key, key_cap, &klen) ||
        !signet_cert_store_load_str(KEY_DOMAIN, domain, domain_cap)) {
        return false;
    }
    if (cert_len) *cert_len = clen;
    if (key_len) *key_len = klen;
    return true;
}
