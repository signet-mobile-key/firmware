#pragma once

#include "signet_ui.h"

typedef struct {
    int32_t x, y;            /* Q16.16 current position */
    int32_t vx, vy;          /* Q16.16 velocity */
    int32_t tx, ty;          /* Q16.16 target position */
    int32_t ox, oy;          /* Q16.16 transition origin */
    uint16_t color;
    uint16_t target_color;
    uint16_t from_color;
    uint32_t phase;
    uint8_t size;
    uint8_t flags;
} signet_particle_t;

typedef struct {
    signet_particle_t p[SIGNET_UI_MAX_PARTICLES];
    uint16_t particle_count;
    uint16_t glyph_n;
    uint16_t order[SIGNET_UI_MAX_PARTICLES];
    signet_point_t glyph_pts[SIGNET_UI_MAX_GLYPH_POINTS];
    signet_point_t slots[SIGNET_UI_MAX_PARTICLES];
    uint16_t slot_count;
    signet_ui_state_desc_t desc;
    uint32_t state_id;
    uint32_t seed;
    uint32_t now_ms;
    uint32_t transition_start_ms;
    uint32_t transition_end_ms;
    uint32_t layout_start_ms;
    uint32_t layout_end_ms;
    uint32_t layout_ms;
    uint16_t transition_ms;
    bool has_state;
} signet_ui_core_t;

_Static_assert(sizeof(signet_ui_core_t) <= 32768, "signet_ui_core_t exceeds its RAM budget");

size_t signet_glyph_sample(const uint8_t glyph[SIGNET_GLYPH_BYTES], signet_point_t *out, size_t max_points);
void signet_ui_core_init(signet_ui_core_t *core, uint32_t seed);
void signet_ui_core_step(signet_ui_core_t *core, uint32_t now_ms);
void signet_ui_core_render_strip(const signet_ui_core_t *core, int y0, uint16_t *pixels);
bool signet_ui_core_apply_state(signet_ui_core_t *core, const signet_ui_state_desc_t *desc, uint32_t now_ms);
const signet_particle_t *signet_ui_core_particles(const signet_ui_core_t *core, size_t *count);
