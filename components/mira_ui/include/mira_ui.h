#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#define MIRA_UI_WIDTH 240
#define MIRA_UI_HEIGHT 240
#define MIRA_UI_STRIP_H 16
#define MIRA_UI_MAX_PARTICLES 512
#define MIRA_UI_MAX_GLYPH_POINTS 140
#define MIRA_GLYPH_BYTES 128

typedef struct {
    int16_t x, y;
} mira_point_t;

typedef enum {
    MIRA_STATE_BOOT = 0,
    MIRA_STATE_SETUP,
    MIRA_STATE_WIFI_CONNECTING,
    MIRA_STATE_WIFI_ERROR,
    MIRA_STATE_READY,
    MIRA_STATE_VPN_CONNECTING,
    MIRA_STATE_VPN_ERROR,
    MIRA_STATE_ONLINE,
    MIRA_STATE_IDLE,
    MIRA_STATE_AGENT_WAIT_KEY,
    MIRA_STATE_AGENT_WAIT_TOUCH,
    MIRA_STATE_AGENT_SIGNED,
    MIRA_STATE_AGENT_ERROR,
    MIRA_STATE_OTA_UPDATING,
    MIRA_STATE_OTA_SUCCESS,
    MIRA_STATE_OTA_ERROR,
    MIRA_STATE_CUSTOM = 0x100
} mira_state_id_t;

#define MIRA_STATE_LAST_BUILTIN MIRA_STATE_OTA_ERROR

typedef enum {
    MIRA_MOTION_SWARM = 0,
    MIRA_MOTION_GLYPH,
    MIRA_MOTION_PULSE,
    MIRA_MOTION_RING,
    MIRA_MOTION_BEACON
} mira_motion_t;

typedef struct {
    uint32_t id;
    char name[24];
    const uint8_t *glyph;
    uint16_t palette[3];
    uint16_t bg;
    mira_motion_t motion;
    uint16_t transition_ms;
    uint16_t particle_count;
} mira_ui_state_desc_t;

const mira_ui_state_desc_t *mira_ui_builtin_state(mira_state_id_t id);
uint32_t mira_ui_smoothstep_q16(uint32_t t_ms, uint32_t duration_ms);

esp_err_t mira_ui_init(void);
esp_err_t mira_ui_start(void);
void mira_ui_set_state(mira_state_id_t id);
esp_err_t mira_ui_set_custom_state(const mira_ui_state_desc_t *desc);
void mira_ui_set_system_custom_state(const mira_ui_state_desc_t *desc);
void mira_ui_release_to_system(void);
void mira_ui_set_display_enabled(bool enabled);
mira_state_id_t mira_ui_get_state(void);
