#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "signet_ui.h"

bool signet_ota_is_octet_stream(const char *content_type);
bool signet_ota_length_valid(size_t content_length, size_t partition_size);
bool signet_ota_progress_desc(const signet_ui_state_desc_t *base, size_t written,
                            size_t total, signet_ui_state_desc_t *out);
