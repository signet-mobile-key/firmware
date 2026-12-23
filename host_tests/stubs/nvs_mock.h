#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Test helpers for the host NVS mock (host_tests/stubs/nvs_stub.c). */
void nvs_mock_reset(void);
int nvs_mock_erase_calls(void);
bool nvs_mock_has(const char *namespace_name, const char *key);
bool nvs_mock_has_namespace(const char *namespace_name);
bool nvs_mock_set_blob(const char *namespace_name, const char *key,
                       const void *data, size_t len);
bool nvs_mock_set_str(const char *namespace_name, const char *key,
                      const char *value);
bool nvs_mock_get_blob_copy(const char *namespace_name, const char *key,
                            void *out, size_t *len);
size_t nvs_mock_max_blob_len(void);
