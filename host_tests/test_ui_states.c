#include "test_util.h"
#include "signet_ui.h"
#include "signet_ui_core.h"
#include "signet_ui_owner.h"
#include "signet_ui_system.h"
#include "signet_ui_internal.h"
#include "signet_glyphs.h"
#include <string.h>

static bool same_appearance(const signet_ui_state_desc_t *a,
                            const signet_ui_state_desc_t *b)
{
    return a->glyph == b->glyph &&
           a->palette[0] == b->palette[0] &&
           a->palette[1] == b->palette[1] &&
           a->palette[2] == b->palette[2] &&
           a->motion == b->motion &&
           a->color_mode == b->color_mode;
}

static void test_builtin_catalog(void)
{
    for (int id = SIGNET_STATE_BOOT; id <= SIGNET_STATE_LAST_BUILTIN; id++) {
        const signet_ui_state_desc_t *d = signet_ui_builtin_state((signet_state_id_t)id);
        TEST_ASSERT(d != NULL);
        TEST_ASSERT(d->id == (uint32_t)id);
        TEST_ASSERT(d->name[0] != '\0');
        /* IDLE uses the glyph-less SWARM motion by design. */
        if (id != SIGNET_STATE_IDLE)
            TEST_ASSERT(d->glyph != NULL);
        TEST_ASSERT(d->transition_ms > 0 && d->transition_ms <= 1000);
        TEST_ASSERT(d->palette[0] != 0 || d->palette[1] != 0 || d->palette[2] != 0);
    }

    const signet_state_id_t new_ids[] = {
        SIGNET_STATE_AGENT_WAIT_KEY,
        SIGNET_STATE_AGENT_WAIT_TOUCH,
        SIGNET_STATE_AGENT_SIGNED,
        SIGNET_STATE_AGENT_ERROR,
        SIGNET_STATE_OTA_UPDATING,
        SIGNET_STATE_OTA_SUCCESS,
        SIGNET_STATE_OTA_ERROR,
    };
    for (size_t i = 0; i < sizeof(new_ids) / sizeof(new_ids[0]); i++) {
        const signet_ui_state_desc_t *a = signet_ui_builtin_state(new_ids[i]);
        TEST_ASSERT(a != NULL);
        TEST_ASSERT(a->glyph != NULL);
        for (size_t j = i + 1; j < sizeof(new_ids) / sizeof(new_ids[0]); j++) {
            const signet_ui_state_desc_t *b = signet_ui_builtin_state(new_ids[j]);
            TEST_ASSERT(b != NULL);
            TEST_ASSERT(!same_appearance(a, b));
        }
    }
    TEST_ASSERT(signet_ui_builtin_state(SIGNET_STATE_CUSTOM) == NULL);
}

static void test_smoothstep(void)
{
    TEST_ASSERT(signet_ui_smoothstep_q16(0, 500) == 0);
    TEST_ASSERT(signet_ui_smoothstep_q16(250, 500) == 32768);
    TEST_ASSERT(signet_ui_smoothstep_q16(500, 500) == 65536);
    TEST_ASSERT(signet_ui_smoothstep_q16(700, 500) == 65536);
    uint32_t prev = 0;
    for (uint32_t t = 0; t <= 500; t += 25) {
        uint32_t v = signet_ui_smoothstep_q16(t, 500);
        TEST_ASSERT(v >= prev);
        prev = v;
    }
}

static void test_transition_interrupt_preserves_positions_and_colors(void)
{
    signet_ui_core_t core;
    signet_ui_core_init(&core, 0x12345678u);
    TEST_ASSERT(signet_ui_core_apply_state(&core, signet_ui_builtin_state(SIGNET_STATE_BOOT), 0));
    signet_ui_core_step(&core, 300);
    size_t n = 0;
    const signet_particle_t *snap = signet_ui_core_particles(&core, &n);
    TEST_ASSERT(n > 0);
    signet_particle_t before[SIGNET_UI_MAX_PARTICLES];
    memcpy(before, snap, n * sizeof(before[0]));
    TEST_ASSERT(signet_ui_core_apply_state(&core, signet_ui_builtin_state(SIGNET_STATE_ONLINE), 300));
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT(core.p[i].x == before[i].x && core.p[i].y == before[i].y);
        TEST_ASSERT(core.p[i].vx == before[i].vx && core.p[i].vy == before[i].vy);
        TEST_ASSERT(core.p[i].color == before[i].color);
    }
    /* Re-applying the same id during the transition is a no-op. */
    TEST_ASSERT(!signet_ui_core_apply_state(&core, signet_ui_builtin_state(SIGNET_STATE_ONLINE), 350));
    /* Interrupted render stays fully initialized. */
    uint16_t buf[SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H];
    for (int y = 0; y < SIGNET_UI_HEIGHT; y += SIGNET_UI_STRIP_H) {
        signet_ui_core_step(&core, 400);
        signet_ui_core_render_strip(&core, y, buf);
        for (int i = 0; i < SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H; i++)
            TEST_ASSERT(buf[i] != 0xBEEF);
    }
}

static void test_owner_priority_and_latest_wins(void)
{
    signet_ui_owner_t o;
    signet_ui_owner_init(&o, 0x12345678u);
    TEST_ASSERT(o.app_active == false && o.network_active == false && o.demo_active == false);

    TEST_ASSERT(signet_ui_owner_set_demo(&o, signet_ui_builtin_state(SIGNET_STATE_IDLE), 0));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_DEMO);
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->id == SIGNET_STATE_IDLE);

    TEST_ASSERT(signet_ui_owner_set_network(&o, signet_ui_builtin_state(SIGNET_STATE_READY), 500));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_NETWORK);
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->id == SIGNET_STATE_READY);

    TEST_ASSERT(signet_ui_owner_set_app(&o, signet_ui_builtin_state(SIGNET_STATE_ONLINE), 600));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_APP);
    TEST_ASSERT(o.core.state_id == SIGNET_STATE_ONLINE);

    /* Network changes are recorded but not painted while the app owns the display. */
    TEST_ASSERT(signet_ui_owner_set_network(&o, signet_ui_builtin_state(SIGNET_STATE_WIFI_ERROR), 700));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_APP);
    TEST_ASSERT(o.core.state_id == SIGNET_STATE_ONLINE);
    uint32_t app_start = o.core.transition_start_ms;
    TEST_ASSERT(!signet_ui_owner_set_app(&o, signet_ui_builtin_state(SIGNET_STATE_ONLINE), 800));
    TEST_ASSERT(o.core.transition_start_ms == app_start);

    /* Releasing immediately paints the latest recorded network state. */
    TEST_ASSERT(signet_ui_owner_release_app(&o, 900));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_NETWORK);
    TEST_ASSERT(o.core.state_id == SIGNET_STATE_WIFI_ERROR);

    /* With network cleared, the recorded demo state can take over again. */
    TEST_ASSERT(signet_ui_owner_release_network(&o, 1000));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_DEMO);
    TEST_ASSERT(o.core.state_id == SIGNET_STATE_IDLE);
}

static void test_system_boot_api_does_not_mask_system_updates(void)
{
    TEST_ASSERT(signet_ui_init() == ESP_OK);
    signet_ui_owner_t *o = signet_ui_api_owner();
    TEST_ASSERT(o != NULL);
    TEST_ASSERT(signet_ui_owner_source(o) == SIGNET_UI_SOURCE_NONE);
    TEST_ASSERT(o->app_active == false);

    /* Same request/apply path used by app_main for BOOT. */
    signet_ui_set_system_state(SIGNET_STATE_BOOT);
    signet_ui_apply_requests(0);
    TEST_ASSERT(signet_ui_owner_source(o) == SIGNET_UI_SOURCE_NETWORK);
    TEST_ASSERT(o->core.state_id == SIGNET_STATE_BOOT);
    TEST_ASSERT(o->app_active == false);

    /* System/network/OTA states keep painting with no app owner stuck. */
    signet_ui_set_system_state(SIGNET_STATE_WIFI_CONNECTING);
    signet_ui_apply_requests(100);
    TEST_ASSERT(o->core.state_id == SIGNET_STATE_WIFI_CONNECTING);
    signet_ui_set_system_state(SIGNET_STATE_OTA_UPDATING);
    signet_ui_apply_requests(200);
    TEST_ASSERT(o->core.state_id == SIGNET_STATE_OTA_UPDATING);
    signet_ui_set_system_state(SIGNET_STATE_OTA_ERROR);
    signet_ui_apply_requests(300);
    TEST_ASSERT(o->core.state_id == SIGNET_STATE_OTA_ERROR);

    /* App-owned boot would mask those system updates; static check guards
     * main/app_main.c against reverting to that call. */
    signet_ui_set_state(SIGNET_STATE_BOOT);
    signet_ui_apply_requests(400);
    TEST_ASSERT(signet_ui_owner_source(o) == SIGNET_UI_SOURCE_APP);
    signet_ui_set_system_state(SIGNET_STATE_OTA_SUCCESS);
    signet_ui_apply_requests(500);
    TEST_ASSERT(o->core.state_id == SIGNET_STATE_BOOT);

    /* Releasing the app paints the latest recorded system state. */
    signet_ui_release_to_system();
    signet_ui_apply_requests(600);
    TEST_ASSERT(signet_ui_owner_source(o) == SIGNET_UI_SOURCE_NETWORK);
    TEST_ASSERT(o->core.state_id == SIGNET_STATE_OTA_SUCCESS);
}

static void test_custom_descriptor_copy_and_fallback(void)
{
    signet_ui_owner_t o;
    signet_ui_owner_init(&o, 7);
    signet_ui_state_desc_t custom = {
        .id = SIGNET_STATE_CUSTOM,
        .name = "CUSTOM",
        .glyph = signet_glyph_spark,
        .palette = {0x1111, 0x2222, 0x3333},
        .bg = 0x0101,
        .motion = SIGNET_MOTION_GLYPH,
        .transition_ms = 300,
        .particle_count = 64,
    };
    TEST_ASSERT(signet_ui_owner_set_app(&o, &custom, 0));
    custom.name[0] = 'X';
    custom.palette[0] = 0xFFFF;
    custom.glyph = NULL;
    custom.motion = SIGNET_MOTION_BEACON;
    const signet_ui_state_desc_t *active = signet_ui_owner_active_desc(&o);
    TEST_ASSERT(strcmp(active->name, "CUSTOM") == 0);
    TEST_ASSERT(active->palette[0] == 0x1111);
    TEST_ASSERT(active->glyph == signet_glyph_spark);
    TEST_ASSERT(active->motion == SIGNET_MOTION_GLYPH);
    TEST_ASSERT(active->color_mode == SIGNET_UI_COLOR_STATIC);

    signet_ui_state_desc_t noglyph = custom;
    noglyph.glyph = NULL;
    noglyph.motion = SIGNET_MOTION_GLYPH;
    noglyph.id = SIGNET_STATE_CUSTOM + 1;
    TEST_ASSERT(signet_ui_owner_set_app(&o, &noglyph, 400));
    active = signet_ui_owner_active_desc(&o);
    TEST_ASSERT(active->glyph == NULL);
    TEST_ASSERT(active->motion == SIGNET_MOTION_SWARM);
    uint16_t buf[SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H];
    signet_ui_core_step(&o.core, 500);
    signet_ui_core_render_strip(&o.core, 0, buf);
    for (int i = 0; i < SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H; i++)
        TEST_ASSERT(buf[i] != 0xBEEF);
}

static void test_owner_color_mode_change_repaints(void)
{
    signet_ui_owner_t o;
    signet_ui_owner_init(&o, 11);
    signet_ui_state_desc_t desc = {
        .id = SIGNET_STATE_CUSTOM + 2,
        .name = "COLOR_CUSTOM",
        .glyph = signet_glyph_spark,
        .palette = {0x07E0, 0x07FF, 0xA81F},
        .bg = 0x0421,
        .motion = SIGNET_MOTION_GLYPH,
        .transition_ms = 300,
        .particle_count = 64,
        .color_mode = SIGNET_UI_COLOR_STATIC,
    };
    TEST_ASSERT(signet_ui_owner_set_app(&o, &desc, 0));
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->color_mode == SIGNET_UI_COLOR_STATIC);
    TEST_ASSERT(o.core.desc.color_mode == SIGNET_UI_COLOR_STATIC);

    desc.color_mode = SIGNET_UI_COLOR_FLOW;
    TEST_ASSERT(signet_ui_owner_set_app(&o, &desc, 400));
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->color_mode == SIGNET_UI_COLOR_FLOW);
    TEST_ASSERT(o.core.desc.color_mode == SIGNET_UI_COLOR_FLOW);

    /* Re-applying the identical descriptor remains a no-op. */
    TEST_ASSERT(!signet_ui_owner_set_app(&o, &desc, 500));
}

static void test_owner_progress_update_preserves_particle_prefix(void)
{
    signet_ui_owner_t o;
    signet_ui_owner_init(&o, 33);
    signet_ui_state_desc_t progress =
        *signet_ui_builtin_state(SIGNET_STATE_OTA_UPDATING);
    progress.particle_count = 64;
    TEST_ASSERT(signet_ui_owner_set_network(&o, &progress, 100));
    signet_ui_owner_step(&o, 350);
    uint32_t start = o.core.transition_start_ms;
    uint32_t end = o.core.transition_end_ms;
    signet_particle_t before[SIGNET_UI_MAX_PARTICLES];
    memcpy(before, o.core.p, 64 * sizeof(before[0]));

    progress.particle_count = 80;
    TEST_ASSERT(signet_ui_owner_set_network(&o, &progress, 400));
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->particle_count == 80);
    TEST_ASSERT(o.core.particle_count == 80);
    TEST_ASSERT(o.core.transition_start_ms == start);
    TEST_ASSERT(o.core.transition_end_ms == end);
    for (size_t i = 0; i < 64; i++) {
        TEST_ASSERT(o.core.p[i].x == before[i].x);
        TEST_ASSERT(o.core.p[i].y == before[i].y);
        TEST_ASSERT(o.core.p[i].color == before[i].color);
    }
}

int main(void)
{
    RUN_TEST(test_builtin_catalog);
    RUN_TEST(test_smoothstep);
    RUN_TEST(test_transition_interrupt_preserves_positions_and_colors);
    RUN_TEST(test_owner_priority_and_latest_wins);
    RUN_TEST(test_system_boot_api_does_not_mask_system_updates);
    RUN_TEST(test_custom_descriptor_copy_and_fallback);
    RUN_TEST(test_owner_color_mode_change_repaints);
    RUN_TEST(test_owner_progress_update_preserves_particle_prefix);
    return 0;
}
