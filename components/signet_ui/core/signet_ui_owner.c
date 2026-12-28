#include "signet_ui_owner.h"

#include <string.h>

static void copy_desc(signet_ui_state_desc_t *dst, const signet_ui_state_desc_t *src)
{
    *dst = *src;
    if (dst->motion == SIGNET_MOTION_GLYPH && dst->glyph == NULL)
        dst->motion = SIGNET_MOTION_SWARM;
    if (dst->particle_count == 0 || dst->particle_count > SIGNET_UI_MAX_PARTICLES)
        dst->particle_count = SIGNET_UI_MAX_PARTICLES;
}

static signet_ui_source_t active_source(const signet_ui_owner_t *o)
{
    if (o->app_active) return SIGNET_UI_SOURCE_APP;
    if (o->network_active) return SIGNET_UI_SOURCE_NETWORK;
    if (o->demo_active) return SIGNET_UI_SOURCE_DEMO;
    return SIGNET_UI_SOURCE_NONE;
}

static const signet_ui_state_desc_t *source_desc(const signet_ui_owner_t *o, signet_ui_source_t s)
{
    switch (s) {
    case SIGNET_UI_SOURCE_APP: return &o->app_desc;
    case SIGNET_UI_SOURCE_NETWORK: return &o->network_desc;
    case SIGNET_UI_SOURCE_DEMO: return &o->demo_desc;
    default: return NULL;
    }
}

static bool descs_equal(const signet_ui_state_desc_t *a, const signet_ui_state_desc_t *b)
{
    return a->id == b->id && a->glyph == b->glyph && a->bg == b->bg &&
           a->motion == b->motion && a->transition_ms == b->transition_ms &&
           a->particle_count == b->particle_count &&
           a->color_mode == b->color_mode &&
           a->palette[0] == b->palette[0] && a->palette[1] == b->palette[1] &&
           a->palette[2] == b->palette[2] && strncmp(a->name, b->name, sizeof(a->name)) == 0;
}

static bool paint_active(signet_ui_owner_t *o, uint32_t now_ms)
{
    signet_ui_source_t src = active_source(o);
    const signet_ui_state_desc_t *d = source_desc(o, src);
    if (!d) return false;
    if (o->core.has_state && descs_equal(&o->core.desc, d))
        return false;
    return signet_ui_core_apply_state(&o->core, d, now_ms);
}

void signet_ui_owner_init(signet_ui_owner_t *o, uint32_t seed)
{
    memset(o, 0, sizeof(*o));
    signet_ui_core_init(&o->core, seed);
}

bool signet_ui_owner_set_demo(signet_ui_owner_t *o, const signet_ui_state_desc_t *desc, uint32_t now_ms)
{
    if (!desc) return false;
    copy_desc(&o->demo_desc, desc);
    o->demo_id = desc->id;
    o->demo_active = true;
    if (active_source(o) != SIGNET_UI_SOURCE_DEMO) return true;
    return paint_active(o, now_ms);
}

bool signet_ui_owner_clear_demo(signet_ui_owner_t *o, uint32_t now_ms)
{
    (void)now_ms;
    o->demo_active = false;
    return true;
}

bool signet_ui_owner_set_network(signet_ui_owner_t *o, const signet_ui_state_desc_t *desc, uint32_t now_ms)
{
    if (!desc) return false;
    copy_desc(&o->network_desc, desc);
    o->network_id = desc->id;
    o->network_active = true;
    if (active_source(o) != SIGNET_UI_SOURCE_NETWORK) return true;
    return paint_active(o, now_ms);
}

bool signet_ui_owner_release_network(signet_ui_owner_t *o, uint32_t now_ms)
{
    o->network_active = false;
    return paint_active(o, now_ms);
}

bool signet_ui_owner_set_app(signet_ui_owner_t *o, const signet_ui_state_desc_t *desc, uint32_t now_ms)
{
    if (!desc) return false;
    bool was_same = o->app_active && descs_equal(&o->app_desc, desc);
    copy_desc(&o->app_desc, desc);
    o->app_id = desc->id;
    o->app_active = true;
    if (was_same) return false;
    return paint_active(o, now_ms);
}

bool signet_ui_owner_release_app(signet_ui_owner_t *o, uint32_t now_ms)
{
    o->app_active = false;
    return paint_active(o, now_ms);
}

void signet_ui_owner_step(signet_ui_owner_t *o, uint32_t now_ms)
{
    signet_ui_core_step(&o->core, now_ms);
}

const signet_ui_core_t *signet_ui_owner_core(const signet_ui_owner_t *o)
{
    return &o->core;
}

signet_ui_source_t signet_ui_owner_source(const signet_ui_owner_t *o)
{
    return active_source(o);
}

const signet_ui_state_desc_t *signet_ui_owner_active_desc(const signet_ui_owner_t *o)
{
    return source_desc(o, active_source(o));
}
