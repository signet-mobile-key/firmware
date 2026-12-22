#include "mira_ui.h"
#include "mira_glyphs.h"

#define DEF_STATE(sym, state_id, label, glyph_ptr, pal0, pal1, pal2, bgc, mot, ms) \
    static const mira_ui_state_desc_t sym = {                                          \
        .id = (state_id), .name = (label), .glyph = (glyph_ptr),                       \
        .palette = {(pal0), (pal1), (pal2)}, .bg = (bgc),                              \
        .motion = (mot), .transition_ms = (ms), .particle_count = MIRA_UI_MAX_PARTICLES}

DEF_STATE(s_boot, MIRA_STATE_BOOT, "BOOT", mira_glyph_power, 0x07FF, 0xA81F, 0xFFFF, 0x0841, MIRA_MOTION_PULSE, 800);
DEF_STATE(s_setup, MIRA_STATE_SETUP, "SETUP", mira_glyph_gear, 0x07FF, 0xFFFF, 0xFD20, 0x0841, MIRA_MOTION_BEACON, 700);
DEF_STATE(s_wifi_connecting, MIRA_STATE_WIFI_CONNECTING, "WIFI_CONNECTING", mira_glyph_wifi, 0x07FF, 0x041F, 0xFFFF, 0x0841, MIRA_MOTION_GLYPH, 700);
DEF_STATE(s_wifi_error, MIRA_STATE_WIFI_ERROR, "WIFI_ERROR", mira_glyph_wifi_off, 0xF800, 0xFD20, 0xFFFF, 0x0841, MIRA_MOTION_PULSE, 500);
DEF_STATE(s_ready, MIRA_STATE_READY, "READY", mira_glyph_check, 0x07E0, 0x07FF, 0xFFFF, 0x0421, MIRA_MOTION_RING, 700);
DEF_STATE(s_vpn_connecting, MIRA_STATE_VPN_CONNECTING, "VPN_CONNECTING", mira_glyph_cloud, 0xA81F, 0x07FF, 0xFFFF, 0x0841, MIRA_MOTION_RING, 700);
DEF_STATE(s_vpn_error, MIRA_STATE_VPN_ERROR, "VPN_ERROR", mira_glyph_cloud_off, 0xF800, 0xA81F, 0xFFFF, 0x0841, MIRA_MOTION_PULSE, 500);
DEF_STATE(s_online, MIRA_STATE_ONLINE, "ONLINE", mira_glyph_cloud, 0x07E0, 0x07FF, 0xA81F, 0x0421, MIRA_MOTION_GLYPH, 700);
DEF_STATE(s_idle, MIRA_STATE_IDLE, "IDLE", NULL, 0x07FF, 0xA81F, 0x041F, 0x0000, MIRA_MOTION_SWARM, 1000);

const mira_ui_state_desc_t *mira_ui_builtin_state(mira_state_id_t id)
{
    switch (id) {
    case MIRA_STATE_BOOT: return &s_boot;
    case MIRA_STATE_SETUP: return &s_setup;
    case MIRA_STATE_WIFI_CONNECTING: return &s_wifi_connecting;
    case MIRA_STATE_WIFI_ERROR: return &s_wifi_error;
    case MIRA_STATE_READY: return &s_ready;
    case MIRA_STATE_VPN_CONNECTING: return &s_vpn_connecting;
    case MIRA_STATE_VPN_ERROR: return &s_vpn_error;
    case MIRA_STATE_ONLINE: return &s_online;
    case MIRA_STATE_IDLE: return &s_idle;
    default: return NULL;
    }
}

uint32_t mira_ui_smoothstep_q16(uint32_t t_ms, uint32_t duration_ms)
{
    if (duration_ms == 0 || t_ms >= duration_ms) return 65536u;
    uint32_t x = (uint32_t)(((uint64_t)t_ms << 16) / duration_ms);
    return (uint32_t)(((uint64_t)x * x * (3u * 65536u - 2u * x)) >> 32);
}
