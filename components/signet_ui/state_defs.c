#include "signet_ui.h"
#include "signet_glyphs.h"

#define DEF_STATE(sym, state_id, label, glyph_ptr, pal0, pal1, pal2, bgc, mot, ms, cm) \
    static const signet_ui_state_desc_t sym = {                                          \
        .id = (state_id), .name = (label), .glyph = (glyph_ptr),                       \
        .palette = {(pal0), (pal1), (pal2)}, .bg = (bgc),                              \
        .motion = (mot), .transition_ms = (ms), .particle_count = SIGNET_UI_MAX_PARTICLES, \
        .color_mode = (cm)}

DEF_STATE(s_boot, SIGNET_STATE_BOOT, "BOOT", signet_glyph_power, 0x07FF, 0xA81F, 0xFFFF, 0x0841, SIGNET_MOTION_PULSE, 800, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_setup, SIGNET_STATE_SETUP, "SETUP", signet_glyph_gear, 0x07FF, 0xFFFF, 0xFD20, 0x0841, SIGNET_MOTION_BEACON, 700, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_wifi_connecting, SIGNET_STATE_WIFI_CONNECTING, "WIFI_CONNECTING", signet_glyph_wifi, 0x07FF, 0x041F, 0xFFFF, 0x0841, SIGNET_MOTION_GLYPH, 700, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_wifi_error, SIGNET_STATE_WIFI_ERROR, "WIFI_ERROR", signet_glyph_wifi_off, 0xF800, 0xFD20, 0xFFFF, 0x0841, SIGNET_MOTION_PULSE, 500, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_ready, SIGNET_STATE_READY, "READY", signet_glyph_check, 0x07E0, 0x07FF, 0xFFFF, 0x0421, SIGNET_MOTION_RING, 700, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_vpn_connecting, SIGNET_STATE_VPN_CONNECTING, "VPN_CONNECTING", signet_glyph_cloud, 0xA81F, 0x07FF, 0xFFFF, 0x0841, SIGNET_MOTION_RING, 700, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_vpn_error, SIGNET_STATE_VPN_ERROR, "VPN_ERROR", signet_glyph_cloud_off, 0xF800, 0xA81F, 0xFFFF, 0x0841, SIGNET_MOTION_PULSE, 500, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_online, SIGNET_STATE_ONLINE, "ONLINE", signet_glyph_online, 0x07E0, 0x07FF, 0xA81F, 0x0841, SIGNET_MOTION_GLYPH, 700, SIGNET_UI_COLOR_FLOW);
DEF_STATE(s_idle, SIGNET_STATE_IDLE, "IDLE", NULL, 0x07FF, 0xA81F, 0x041F, 0x0000, SIGNET_MOTION_SWARM, 1000, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_agent_wait_key, SIGNET_STATE_AGENT_WAIT_KEY, "AGENT_WAIT_KEY", signet_glyph_usb_missing, 0xFD20, 0xF800, 0xFFFF, 0x0841, SIGNET_MOTION_PULSE, 500, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_agent_wait_touch, SIGNET_STATE_AGENT_WAIT_TOUCH, "AGENT_WAIT_TOUCH", signet_glyph_touch, 0xFD20, 0xFFE0, 0xFFFF, 0x0841, SIGNET_MOTION_PULSE, 400, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_agent_signed, SIGNET_STATE_AGENT_SIGNED, "AGENT_SIGNED", signet_glyph_key_check, 0x07E0, 0xFFFF, 0x07FF, 0x0421, SIGNET_MOTION_RING, 500, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_agent_error, SIGNET_STATE_AGENT_ERROR, "AGENT_ERROR", signet_glyph_key_off, 0xF800, 0xFD20, 0xFFFF, 0x0841, SIGNET_MOTION_PULSE, 500, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_ota_updating, SIGNET_STATE_OTA_UPDATING, "OTA_UPDATING", signet_glyph_update, 0x07FF, 0x041F, 0xFFFF, 0x0841, SIGNET_MOTION_BEACON, 700, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_ota_success, SIGNET_STATE_OTA_SUCCESS, "OTA_SUCCESS", signet_glyph_update_check, 0x07E0, 0x07FF, 0xFFFF, 0x0421, SIGNET_MOTION_RING, 500, SIGNET_UI_COLOR_STATIC);
DEF_STATE(s_ota_error, SIGNET_STATE_OTA_ERROR, "OTA_ERROR", signet_glyph_update_off, 0xF800, 0xFD20, 0xFFFF, 0x0841, SIGNET_MOTION_PULSE, 500, SIGNET_UI_COLOR_STATIC);

const signet_ui_state_desc_t *signet_ui_builtin_state(signet_state_id_t id)
{
    switch (id) {
    case SIGNET_STATE_BOOT: return &s_boot;
    case SIGNET_STATE_SETUP: return &s_setup;
    case SIGNET_STATE_WIFI_CONNECTING: return &s_wifi_connecting;
    case SIGNET_STATE_WIFI_ERROR: return &s_wifi_error;
    case SIGNET_STATE_READY: return &s_ready;
    case SIGNET_STATE_VPN_CONNECTING: return &s_vpn_connecting;
    case SIGNET_STATE_VPN_ERROR: return &s_vpn_error;
    case SIGNET_STATE_ONLINE: return &s_online;
    case SIGNET_STATE_IDLE: return &s_idle;
    case SIGNET_STATE_AGENT_WAIT_KEY: return &s_agent_wait_key;
    case SIGNET_STATE_AGENT_WAIT_TOUCH: return &s_agent_wait_touch;
    case SIGNET_STATE_AGENT_SIGNED: return &s_agent_signed;
    case SIGNET_STATE_AGENT_ERROR: return &s_agent_error;
    case SIGNET_STATE_OTA_UPDATING: return &s_ota_updating;
    case SIGNET_STATE_OTA_SUCCESS: return &s_ota_success;
    case SIGNET_STATE_OTA_ERROR: return &s_ota_error;
    default: return NULL;
    }
}

uint32_t signet_ui_smoothstep_q16(uint32_t t_ms, uint32_t duration_ms)
{
    if (duration_ms == 0 || t_ms >= duration_ms) return 65536u;
    uint32_t x = (uint32_t)(((uint64_t)t_ms << 16) / duration_ms);
    return (uint32_t)(((uint64_t)x * x * (3u * 65536u - 2u * x)) >> 32);
}
