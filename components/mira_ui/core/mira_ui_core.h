#pragma once

#include "mira_ui.h"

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
} mira_particle_t;

typedef struct {
    mira_particle_t p[MIRA_UI_MAX_PARTICLES];
    uint16_t particle_count;
    uint16_t glyph_n;
    uint16_t order[MIRA_UI_MAX_PARTICLES];
    mira_point_t glyph_pts[MIRA_UI_MAX_GLYPH_POINTS];
    mira_point_t slots[MIRA_UI_MAX_PARTICLES];
    uint16_t slot_count;
    mira_ui_state_desc_t desc;
    uint32_t state_id;
    uint32_t seed;
    uint32_t now_ms;
    uint32_t transition_start_ms;
    uint32_t transition_end_ms;
    uint16_t transition_ms;
    bool has_state;
} mira_ui_core_t;

_Static_assert(sizeof(mira_ui_core_t) <= 32768, "mira_ui_core_t exceeds its RAM budget");

size_t mira_glyph_sample(const uint8_t glyph[MIRA_GLYPH_BYTES], mira_point_t *out, size_t max_points);
void mira_ui_core_init(mira_ui_core_t *core, uint32_t seed);
void mira_ui_core_step(mira_ui_core_t *core, uint32_t now_ms);
void mira_ui_core_render_strip(const mira_ui_core_t *core, int y0, uint16_t *pixels);
bool mira_ui_core_apply_state(mira_ui_core_t *core, const mira_ui_state_desc_t *desc, uint32_t now_ms);
const mira_particle_t *mira_ui_core_particles(const mira_ui_core_t *core, size_t *count);
