#include "mira_ota_logic.h"

#include <ctype.h>
#include <stdint.h>
#include <string.h>

#define OTA_MIN_PARTICLES 64u
#define OTA_PARTICLE_SPAN ((uint32_t)MIRA_UI_MAX_PARTICLES - OTA_MIN_PARTICLES)
#define OTA_MEDIA_TYPE "application/octet-stream"

bool mira_ota_is_octet_stream(const char *content_type)
{
    if (content_type == NULL)
        return false;

    const char *p = content_type;
    while (isspace((unsigned char)*p))
        p++;

    const char *start = p;
    while (*p != '\0' && *p != ';' && !isspace((unsigned char)*p))
        p++;
    size_t len = (size_t)(p - start);

    while (isspace((unsigned char)*p))
        p++;
    if (*p != '\0' && *p != ';')
        return false;

    if (len != strlen(OTA_MEDIA_TYPE))
        return false;
    for (size_t i = 0; i < len; i++) {
        if (tolower((unsigned char)start[i]) != OTA_MEDIA_TYPE[i])
            return false;
    }
    return true;
}

bool mira_ota_length_valid(size_t content_length, size_t partition_size)
{
    return content_length > 0 && content_length <= partition_size &&
           content_length <= (size_t)UINT32_MAX;
}

bool mira_ota_progress_desc(const mira_ui_state_desc_t *base, size_t written,
                            size_t total, mira_ui_state_desc_t *out)
{
    if (base == NULL || out == NULL || total == 0 || written > total)
        return false;

    *out = *base;

    size_t whole = written / total;
    size_t rem = written % total;
    uint64_t scaled;
    if (total <= (size_t)(SIZE_MAX / OTA_PARTICLE_SPAN)) {
        scaled = (uint64_t)(rem * OTA_PARTICLE_SPAN / total);
    } else {
        scaled = (uint64_t)((double)rem * (double)OTA_PARTICLE_SPAN / (double)total);
    }
    uint32_t count = OTA_MIN_PARTICLES + (uint32_t)(whole * OTA_PARTICLE_SPAN) +
                     (uint32_t)scaled;
    if (count > MIRA_UI_MAX_PARTICLES)
        count = MIRA_UI_MAX_PARTICLES;
    out->particle_count = (uint16_t)count;
    return true;
}
