#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "mira_ui.h"

bool mira_ota_is_octet_stream(const char *content_type);
bool mira_ota_length_valid(size_t content_length, size_t partition_size);
bool mira_ota_progress_desc(const mira_ui_state_desc_t *base, size_t written,
                            size_t total, mira_ui_state_desc_t *out);
