#include "mira_ui_owner.h"

#include <string.h>

static void copy_desc(mira_ui_state_desc_t *dst, const mira_ui_state_desc_t *src)
{
    *dst = *src;
    if (dst->motion == MIRA_MOTION_GLYPH && dst->glyph == NULL)
        dst->motion = MIRA_MOTION_SWARM;
    if (dst->particle_count == 0 || dst->particle_count > MIRA_UI_MAX_PARTICLES)
        dst->particle_count = MIRA_UI_MAX_PARTICLES;
}

static mira_ui_source_t active_source(const mira_ui_owner_t *o)
{
    if (o->app_active) return MIRA_UI_SOURCE_APP;
    if (o->network_active) return MIRA_UI_SOURCE_NETWORK;
    if (o->demo_active) return MIRA_UI_SOURCE_DEMO;
    return MIRA_UI_SOURCE_NONE;
}

static const mira_ui_state_desc_t *source_desc(const mira_ui_owner_t *o, mira_ui_source_t s)
{
    switch (s) {
    case MIRA_UI_SOURCE_APP: return &o->app_desc;
    case MIRA_UI_SOURCE_NETWORK: return &o->network_desc;
    case MIRA_UI_SOURCE_DEMO: return &o->demo_desc;
    default: return NULL;
    }
}

static bool descs_equal(const mira_ui_state_desc_t *a, const mira_ui_state_desc_t *b)
{
    return a->id == b->id && a->glyph == b->glyph && a->bg == b->bg &&
           a->motion == b->motion && a->transition_ms == b->transition_ms &&
           a->particle_count == b->particle_count &&
           a->palette[0] == b->palette[0] && a->palette[1] == b->palette[1] &&
           a->palette[2] == b->palette[2] && strncmp(a->name, b->name, sizeof(a->name)) == 0;
}

static bool paint_active(mira_ui_owner_t *o, uint32_t now_ms)
{
    mira_ui_source_t src = active_source(o);
    const mira_ui_state_desc_t *d = source_desc(o, src);
    if (!d) return false;
    if (o->core.has_state && descs_equal(&o->core.desc, d))
        return false;
    return mira_ui_core_apply_state(&o->core, d, now_ms);
}

void mira_ui_owner_init(mira_ui_owner_t *o, uint32_t seed)
{
    memset(o, 0, sizeof(*o));
    mira_ui_core_init(&o->core, seed);
}

bool mira_ui_owner_set_demo(mira_ui_owner_t *o, const mira_ui_state_desc_t *desc, uint32_t now_ms)
{
    if (!desc) return false;
    copy_desc(&o->demo_desc, desc);
    o->demo_id = desc->id;
    o->demo_active = true;
    if (active_source(o) != MIRA_UI_SOURCE_DEMO) return true;
    return paint_active(o, now_ms);
}

bool mira_ui_owner_clear_demo(mira_ui_owner_t *o, uint32_t now_ms)
{
    (void)now_ms;
    o->demo_active = false;
    return true;
}

bool mira_ui_owner_set_network(mira_ui_owner_t *o, const mira_ui_state_desc_t *desc, uint32_t now_ms)
{
    if (!desc) return false;
    copy_desc(&o->network_desc, desc);
    o->network_id = desc->id;
    o->network_active = true;
    if (active_source(o) != MIRA_UI_SOURCE_NETWORK) return true;
    return paint_active(o, now_ms);
}

bool mira_ui_owner_release_network(mira_ui_owner_t *o, uint32_t now_ms)
{
    o->network_active = false;
    return paint_active(o, now_ms);
}

bool mira_ui_owner_set_app(mira_ui_owner_t *o, const mira_ui_state_desc_t *desc, uint32_t now_ms)
{
    if (!desc) return false;
    bool was_same = o->app_active && descs_equal(&o->app_desc, desc);
    copy_desc(&o->app_desc, desc);
    o->app_id = desc->id;
    o->app_active = true;
    if (was_same) return false;
    return paint_active(o, now_ms);
}

bool mira_ui_owner_release_app(mira_ui_owner_t *o, uint32_t now_ms)
{
    o->app_active = false;
    return paint_active(o, now_ms);
}

void mira_ui_owner_step(mira_ui_owner_t *o, uint32_t now_ms)
{
    mira_ui_core_step(&o->core, now_ms);
}

const mira_ui_core_t *mira_ui_owner_core(const mira_ui_owner_t *o)
{
    return &o->core;
}

mira_ui_source_t mira_ui_owner_source(const mira_ui_owner_t *o)
{
    return active_source(o);
}

const mira_ui_state_desc_t *mira_ui_owner_active_desc(const mira_ui_owner_t *o)
{
    return source_desc(o, active_source(o));
}
