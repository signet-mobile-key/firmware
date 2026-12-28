#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "signet_ui.h"

#define SIGNET_OTA_SUCCESS_HOLD_MS 1000u

bool signet_ota_is_octet_stream(const char *content_type);
bool signet_ota_length_valid(size_t content_length, size_t partition_size);
bool signet_ota_progress_desc(const signet_ui_state_desc_t *base, size_t written,
                            size_t total, signet_ui_state_desc_t *out);
uint32_t signet_ota_success_reboot_ms(const signet_ui_state_desc_t *success_desc);
