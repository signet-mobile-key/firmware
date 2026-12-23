#pragma once

#include <stddef.h>
#include <stdint.h>

/* Returns an embedded portal asset for an exact path, or NULL if unknown. */
const uint8_t *signet_web_asset(const char *path, size_t *len, const char **mime);
