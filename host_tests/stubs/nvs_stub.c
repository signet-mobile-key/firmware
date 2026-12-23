#include "nvs.h"
#include "nvs_mock.h"

#include <string.h>

#define MOCK_MAX_NAMESPACES 8
#define MOCK_MAX_ENTRIES 64
#define MOCK_KEY_MAX 24
#define MOCK_NS_MAX 24
#define MOCK_BLOB_MAX 4096

typedef struct {
    bool used;
    char name[MOCK_NS_MAX];
} mock_ns_t;

typedef struct {
    bool used;
    int ns;
    char key[MOCK_KEY_MAX];
    bool is_str;
    uint8_t data[MOCK_BLOB_MAX];
    size_t len;
} mock_entry_t;

static mock_ns_t s_ns[MOCK_MAX_NAMESPACES];
static mock_entry_t s_entries[MOCK_MAX_ENTRIES];
static int s_erase_calls;

void nvs_mock_reset(void)
{
    memset(s_ns, 0, sizeof s_ns);
    memset(s_entries, 0, sizeof s_entries);
    s_erase_calls = 0;
}

int nvs_mock_erase_calls(void)
{
    return s_erase_calls;
}

static int find_ns(const char *name)
{
    if (!name) return -1;
    for (int i = 0; i < MOCK_MAX_NAMESPACES; i++) {
        if (s_ns[i].used && strcmp(s_ns[i].name, name) == 0) return i;
    }
    return -1;
}

static int get_or_create_ns(const char *name)
{
    int idx = find_ns(name);
    if (idx >= 0) return idx;
    if (!name || strlen(name) >= MOCK_NS_MAX) return -1;
    for (int i = 0; i < MOCK_MAX_NAMESPACES; i++) {
        if (!s_ns[i].used) {
            s_ns[i].used = true;
            strcpy(s_ns[i].name, name);
            return i;
        }
    }
    return -1;
}

static mock_entry_t *find_entry(int ns, const char *key)
{
    if (ns < 0 || !key) return NULL;
    for (int i = 0; i < MOCK_MAX_ENTRIES; i++) {
        if (s_entries[i].used && s_entries[i].ns == ns &&
            strcmp(s_entries[i].key, key) == 0) {
            return &s_entries[i];
        }
    }
    return NULL;
}

static mock_entry_t *put_entry(int ns, const char *key, bool is_str)
{
    if (ns < 0 || !key || strlen(key) >= MOCK_KEY_MAX) return NULL;
    mock_entry_t *e = find_entry(ns, key);
    if (!e) {
        for (int i = 0; i < MOCK_MAX_ENTRIES; i++) {
            if (!s_entries[i].used) {
                e = &s_entries[i];
                break;
            }
        }
    }
    if (!e) return NULL;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->ns = ns;
    e->is_str = is_str;
    strcpy(e->key, key);
    return e;
}

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode,
                   nvs_handle_t *out_handle)
{
    if (!namespace_name || !out_handle) return ESP_ERR_INVALID_ARG;
    int idx;
    if (open_mode == NVS_READONLY) {
        idx = find_ns(namespace_name);
        if (idx < 0) return ESP_ERR_NVS_NOT_FOUND;
    } else {
        idx = get_or_create_ns(namespace_name);
        if (idx < 0) return ESP_ERR_NO_MEM;
    }
    *out_handle = (nvs_handle_t)(idx + 1);
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    (void)handle;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle;
    return ESP_OK;
}

static mock_entry_t *entry_for_handle(nvs_handle_t handle, const char *key)
{
    if (handle == 0) return NULL;
    return find_entry((int)handle - 1, key);
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out_value,
                       size_t *length)
{
    if (!length) return ESP_ERR_INVALID_ARG;
    mock_entry_t *e = entry_for_handle(handle, key);
    if (!e || e->is_str) return ESP_ERR_NVS_NOT_FOUND;
    if (*length < e->len) {
        *length = e->len;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    if (out_value && e->len) memcpy(out_value, e->data, e->len);
    *length = e->len;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value,
                       size_t length)
{
    if (!value || handle == 0) return ESP_ERR_INVALID_ARG;
    if (length > MOCK_BLOB_MAX) return ESP_ERR_NO_MEM;
    mock_entry_t *e = put_entry((int)handle - 1, key, false);
    if (!e) return ESP_ERR_NO_MEM;
    memcpy(e->data, value, length);
    e->len = length;
    return ESP_OK;
}

esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out_value,
                      size_t *length)
{
    if (!length) return ESP_ERR_INVALID_ARG;
    mock_entry_t *e = entry_for_handle(handle, key);
    if (!e || !e->is_str) return ESP_ERR_NVS_NOT_FOUND;
    if (*length < e->len) {
        *length = e->len;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    if (out_value && e->len) memcpy(out_value, e->data, e->len);
    *length = e->len;
    return ESP_OK;
}

esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value)
{
    if (!value || handle == 0) return ESP_ERR_INVALID_ARG;
    size_t len = strlen(value) + 1;
    if (len > MOCK_BLOB_MAX) return ESP_ERR_NO_MEM;
    mock_entry_t *e = put_entry((int)handle - 1, key, true);
    if (!e) return ESP_ERR_NO_MEM;
    memcpy(e->data, value, len);
    e->len = len;
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out_value)
{
    if (!out_value) return ESP_ERR_INVALID_ARG;
    size_t len = 1;
    return nvs_get_blob(handle, key, out_value, &len);
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    return nvs_set_blob(handle, key, &value, sizeof value);
}

esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
    mock_entry_t *e = entry_for_handle(handle, key);
    if (!e) return ESP_ERR_NVS_NOT_FOUND;
    memset(e, 0, sizeof *e);
    s_erase_calls++;
    return ESP_OK;
}

bool nvs_mock_has_namespace(const char *namespace_name)
{
    return find_ns(namespace_name) >= 0;
}

bool nvs_mock_has(const char *namespace_name, const char *key)
{
    int ns = find_ns(namespace_name);
    return find_entry(ns, key) != NULL;
}

bool nvs_mock_set_blob(const char *namespace_name, const char *key,
                       const void *data, size_t len)
{
    int ns = get_or_create_ns(namespace_name);
    if (ns < 0 || len > MOCK_BLOB_MAX) return false;
    mock_entry_t *e = put_entry(ns, key, false);
    if (!e) return false;
    memcpy(e->data, data, len);
    e->len = len;
    return true;
}

bool nvs_mock_set_str(const char *namespace_name, const char *key,
                      const char *value)
{
    int ns = get_or_create_ns(namespace_name);
    if (ns < 0 || !value) return false;
    size_t len = strlen(value) + 1;
    if (len > MOCK_BLOB_MAX) return false;
    mock_entry_t *e = put_entry(ns, key, true);
    if (!e) return false;
    memcpy(e->data, value, len);
    e->len = len;
    return true;
}

bool nvs_mock_get_blob_copy(const char *namespace_name, const char *key,
                            void *out, size_t *len)
{
    int ns = find_ns(namespace_name);
    mock_entry_t *e = find_entry(ns, key);
    if (!e || e->is_str || !len || *len < e->len) return false;
    if (out && e->len) memcpy(out, e->data, e->len);
    *len = e->len;
    return true;
}

size_t nvs_mock_max_blob_len(void)
{
    return MOCK_BLOB_MAX;
}
