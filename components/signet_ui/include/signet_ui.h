#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#define SIGNET_UI_WIDTH 240
#define SIGNET_UI_HEIGHT 240
#define SIGNET_UI_STRIP_H 16
#define SIGNET_UI_MAX_PARTICLES 512
#define SIGNET_UI_MAX_GLYPH_POINTS 140
#define SIGNET_GLYPH_BYTES 128

typedef struct {
    int16_t x, y;
} signet_point_t;

typedef enum {
    SIGNET_STATE_BOOT = 0,
    SIGNET_STATE_SETUP,
    SIGNET_STATE_WIFI_CONNECTING,
    SIGNET_STATE_WIFI_ERROR,
    SIGNET_STATE_READY,
    SIGNET_STATE_VPN_CONNECTING,
    SIGNET_STATE_VPN_ERROR,
    SIGNET_STATE_ONLINE,
    SIGNET_STATE_IDLE,
    SIGNET_STATE_AGENT_WAIT_KEY,
    SIGNET_STATE_AGENT_WAIT_TOUCH,
    SIGNET_STATE_AGENT_SIGNED,
    SIGNET_STATE_AGENT_ERROR,
    SIGNET_STATE_OTA_UPDATING,
    SIGNET_STATE_OTA_SUCCESS,
    SIGNET_STATE_OTA_ERROR,
    SIGNET_STATE_CUSTOM = 0x100
} signet_state_id_t;

#define SIGNET_STATE_LAST_BUILTIN SIGNET_STATE_OTA_ERROR

typedef enum {
    SIGNET_MOTION_SWARM = 0,
    SIGNET_MOTION_GLYPH,
    SIGNET_MOTION_PULSE,
    SIGNET_MOTION_RING,
    SIGNET_MOTION_BEACON
} signet_motion_t;

typedef enum {
    SIGNET_UI_COLOR_STATIC = 0,
    SIGNET_UI_COLOR_FLOW
} signet_ui_color_mode_t;

typedef struct {
    uint32_t id;
    char name[24];
    const uint8_t *glyph;
    uint16_t palette[3];
    uint16_t bg;
    signet_motion_t motion;
    uint16_t transition_ms;
    uint16_t particle_count;
    signet_ui_color_mode_t color_mode;
} signet_ui_state_desc_t;

const signet_ui_state_desc_t *signet_ui_builtin_state(signet_state_id_t id);
uint32_t signet_ui_smoothstep_q16(uint32_t t_ms, uint32_t duration_ms);

esp_err_t signet_ui_init(void);
esp_err_t signet_ui_start(void);
void signet_ui_set_state(signet_state_id_t id);
esp_err_t signet_ui_set_custom_state(const signet_ui_state_desc_t *desc);
void signet_ui_set_system_custom_state(const signet_ui_state_desc_t *desc);
void signet_ui_release_to_system(void);
void signet_ui_set_display_enabled(bool enabled);
signet_state_id_t signet_ui_get_state(void);
