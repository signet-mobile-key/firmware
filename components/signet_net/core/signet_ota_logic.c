#include "signet_ota_logic.h"

#include <ctype.h>
#include <stdint.h>
#include <string.h>

#define OTA_MIN_PARTICLES 64u
#define OTA_PARTICLE_SPAN ((uint32_t)SIGNET_UI_MAX_PARTICLES - OTA_MIN_PARTICLES)
#define OTA_MEDIA_TYPE "application/octet-stream"

bool signet_ota_is_octet_stream(const char *content_type)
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

bool signet_ota_length_valid(size_t content_length, size_t partition_size)
{
    return content_length > 0 && content_length <= partition_size &&
           content_length <= (size_t)UINT32_MAX;
}

bool signet_ota_progress_desc(const signet_ui_state_desc_t *base, size_t written,
                            size_t total, signet_ui_state_desc_t *out)
{
    if (base == NULL || out == NULL || total == 0 || written > total)
        return false;

    *out = *base;

    uint64_t scaled = ((uint64_t)written * OTA_PARTICLE_SPAN) / (uint64_t)total;
    uint32_t count = OTA_MIN_PARTICLES + (uint32_t)scaled;
    if (count > SIGNET_UI_MAX_PARTICLES)
        count = SIGNET_UI_MAX_PARTICLES;
    out->particle_count = (uint16_t)count;
    return true;
}

uint32_t signet_ota_success_reboot_ms(const signet_ui_state_desc_t *success_desc)
{
    uint32_t transition_ms = success_desc ? success_desc->transition_ms : 0u;
    if (transition_ms > UINT32_MAX - SIGNET_OTA_SUCCESS_HOLD_MS)
        return UINT32_MAX;
    return transition_ms + SIGNET_OTA_SUCCESS_HOLD_MS;
}
