#include "test_util.h"
#include "mira_ui.h"
#include "mira_ui_core.h"
#include "mira_ui_owner.h"
#include "mira_ui_system.h"
#include "mira_ui_internal.h"
#include "mira_glyphs.h"
#include <string.h>

static bool same_appearance(const mira_ui_state_desc_t *a,
                            const mira_ui_state_desc_t *b)
{
    return a->glyph == b->glyph &&
           a->palette[0] == b->palette[0] &&
           a->palette[1] == b->palette[1] &&
           a->palette[2] == b->palette[2] &&
           a->motion == b->motion;
}

static void test_builtin_catalog(void)
{
    for (int id = MIRA_STATE_BOOT; id <= MIRA_STATE_LAST_BUILTIN; id++) {
        const mira_ui_state_desc_t *d = mira_ui_builtin_state((mira_state_id_t)id);
        TEST_ASSERT(d != NULL);
        TEST_ASSERT(d->id == (uint32_t)id);
        TEST_ASSERT(d->name[0] != '\0');
        /* IDLE uses the glyph-less SWARM motion by design. */
        if (id != MIRA_STATE_IDLE)
            TEST_ASSERT(d->glyph != NULL);
        TEST_ASSERT(d->transition_ms > 0 && d->transition_ms <= 1000);
        TEST_ASSERT(d->palette[0] != 0 || d->palette[1] != 0 || d->palette[2] != 0);
    }

    const mira_state_id_t new_ids[] = {
        MIRA_STATE_AGENT_WAIT_KEY,
        MIRA_STATE_AGENT_WAIT_TOUCH,
        MIRA_STATE_AGENT_SIGNED,
        MIRA_STATE_AGENT_ERROR,
        MIRA_STATE_OTA_UPDATING,
        MIRA_STATE_OTA_SUCCESS,
        MIRA_STATE_OTA_ERROR,
    };
    for (size_t i = 0; i < sizeof(new_ids) / sizeof(new_ids[0]); i++) {
        const mira_ui_state_desc_t *a = mira_ui_builtin_state(new_ids[i]);
        TEST_ASSERT(a != NULL);
        TEST_ASSERT(a->glyph != NULL);
        for (size_t j = i + 1; j < sizeof(new_ids) / sizeof(new_ids[0]); j++) {
            const mira_ui_state_desc_t *b = mira_ui_builtin_state(new_ids[j]);
            TEST_ASSERT(b != NULL);
            TEST_ASSERT(!same_appearance(a, b));
        }
    }
    TEST_ASSERT(mira_ui_builtin_state(MIRA_STATE_CUSTOM) == NULL);
}

static void test_smoothstep(void)
{
    TEST_ASSERT(mira_ui_smoothstep_q16(0, 500) == 0);
    TEST_ASSERT(mira_ui_smoothstep_q16(250, 500) == 32768);
    TEST_ASSERT(mira_ui_smoothstep_q16(500, 500) == 65536);
    TEST_ASSERT(mira_ui_smoothstep_q16(700, 500) == 65536);
    uint32_t prev = 0;
    for (uint32_t t = 0; t <= 500; t += 25) {
        uint32_t v = mira_ui_smoothstep_q16(t, 500);
        TEST_ASSERT(v >= prev);
        prev = v;
    }
}

static void test_transition_interrupt_preserves_positions_and_colors(void)
{
    mira_ui_core_t core;
    mira_ui_core_init(&core, 0x12345678u);
    TEST_ASSERT(mira_ui_core_apply_state(&core, mira_ui_builtin_state(MIRA_STATE_BOOT), 0));
    mira_ui_core_step(&core, 300);
    size_t n = 0;
    const mira_particle_t *snap = mira_ui_core_particles(&core, &n);
    TEST_ASSERT(n > 0);
    mira_particle_t before[MIRA_UI_MAX_PARTICLES];
    memcpy(before, snap, n * sizeof(before[0]));
    TEST_ASSERT(mira_ui_core_apply_state(&core, mira_ui_builtin_state(MIRA_STATE_ONLINE), 300));
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT(core.p[i].x == before[i].x && core.p[i].y == before[i].y);
        TEST_ASSERT(core.p[i].vx == before[i].vx && core.p[i].vy == before[i].vy);
        TEST_ASSERT(core.p[i].color == before[i].color);
    }
    /* Re-applying the same id during the transition is a no-op. */
    TEST_ASSERT(!mira_ui_core_apply_state(&core, mira_ui_builtin_state(MIRA_STATE_ONLINE), 350));
    /* Interrupted render stays fully initialized. */
    uint16_t buf[MIRA_UI_WIDTH * MIRA_UI_STRIP_H];
    for (int y = 0; y < MIRA_UI_HEIGHT; y += MIRA_UI_STRIP_H) {
        mira_ui_core_step(&core, 400);
        mira_ui_core_render_strip(&core, y, buf);
        for (int i = 0; i < MIRA_UI_WIDTH * MIRA_UI_STRIP_H; i++)
            TEST_ASSERT(buf[i] != 0xBEEF);
    }
}

static void test_owner_priority_and_latest_wins(void)
{
    mira_ui_owner_t o;
    mira_ui_owner_init(&o, 0x12345678u);
    TEST_ASSERT(o.app_active == false && o.network_active == false && o.demo_active == false);

    TEST_ASSERT(mira_ui_owner_set_demo(&o, mira_ui_builtin_state(MIRA_STATE_IDLE), 0));
    TEST_ASSERT(mira_ui_owner_source(&o) == MIRA_UI_SOURCE_DEMO);
    TEST_ASSERT(mira_ui_owner_active_desc(&o)->id == MIRA_STATE_IDLE);

    TEST_ASSERT(mira_ui_owner_set_network(&o, mira_ui_builtin_state(MIRA_STATE_READY), 500));
    TEST_ASSERT(mira_ui_owner_source(&o) == MIRA_UI_SOURCE_NETWORK);
    TEST_ASSERT(mira_ui_owner_active_desc(&o)->id == MIRA_STATE_READY);

    TEST_ASSERT(mira_ui_owner_set_app(&o, mira_ui_builtin_state(MIRA_STATE_ONLINE), 600));
    TEST_ASSERT(mira_ui_owner_source(&o) == MIRA_UI_SOURCE_APP);
    TEST_ASSERT(o.core.state_id == MIRA_STATE_ONLINE);

    /* Network changes are recorded but not painted while the app owns the display. */
    TEST_ASSERT(mira_ui_owner_set_network(&o, mira_ui_builtin_state(MIRA_STATE_WIFI_ERROR), 700));
    TEST_ASSERT(mira_ui_owner_source(&o) == MIRA_UI_SOURCE_APP);
    TEST_ASSERT(o.core.state_id == MIRA_STATE_ONLINE);
    uint32_t app_start = o.core.transition_start_ms;
    TEST_ASSERT(!mira_ui_owner_set_app(&o, mira_ui_builtin_state(MIRA_STATE_ONLINE), 800));
    TEST_ASSERT(o.core.transition_start_ms == app_start);

    /* Releasing immediately paints the latest recorded network state. */
    TEST_ASSERT(mira_ui_owner_release_app(&o, 900));
    TEST_ASSERT(mira_ui_owner_source(&o) == MIRA_UI_SOURCE_NETWORK);
    TEST_ASSERT(o.core.state_id == MIRA_STATE_WIFI_ERROR);

    /* With network cleared, the recorded demo state can take over again. */
    TEST_ASSERT(mira_ui_owner_release_network(&o, 1000));
    TEST_ASSERT(mira_ui_owner_source(&o) == MIRA_UI_SOURCE_DEMO);
    TEST_ASSERT(o.core.state_id == MIRA_STATE_IDLE);
}

static void test_system_boot_api_does_not_mask_system_updates(void)
{
    TEST_ASSERT(mira_ui_init() == ESP_OK);
    mira_ui_owner_t *o = mira_ui_api_owner();
    TEST_ASSERT(o != NULL);
    TEST_ASSERT(mira_ui_owner_source(o) == MIRA_UI_SOURCE_NONE);
    TEST_ASSERT(o->app_active == false);

    /* Same request/apply path used by app_main for BOOT. */
    mira_ui_set_system_state(MIRA_STATE_BOOT);
    mira_ui_apply_requests(0);
    TEST_ASSERT(mira_ui_owner_source(o) == MIRA_UI_SOURCE_NETWORK);
    TEST_ASSERT(o->core.state_id == MIRA_STATE_BOOT);
    TEST_ASSERT(o->app_active == false);

    /* System/network/OTA states keep painting with no app owner stuck. */
    mira_ui_set_system_state(MIRA_STATE_WIFI_CONNECTING);
    mira_ui_apply_requests(100);
    TEST_ASSERT(o->core.state_id == MIRA_STATE_WIFI_CONNECTING);
    mira_ui_set_system_state(MIRA_STATE_OTA_UPDATING);
    mira_ui_apply_requests(200);
    TEST_ASSERT(o->core.state_id == MIRA_STATE_OTA_UPDATING);
    mira_ui_set_system_state(MIRA_STATE_OTA_ERROR);
    mira_ui_apply_requests(300);
    TEST_ASSERT(o->core.state_id == MIRA_STATE_OTA_ERROR);

    /* App-owned boot would mask those system updates; static check guards
     * main/app_main.c against reverting to that call. */
    mira_ui_set_state(MIRA_STATE_BOOT);
    mira_ui_apply_requests(400);
    TEST_ASSERT(mira_ui_owner_source(o) == MIRA_UI_SOURCE_APP);
    mira_ui_set_system_state(MIRA_STATE_OTA_SUCCESS);
    mira_ui_apply_requests(500);
    TEST_ASSERT(o->core.state_id == MIRA_STATE_BOOT);

    /* Releasing the app paints the latest recorded system state. */
    mira_ui_release_to_system();
    mira_ui_apply_requests(600);
    TEST_ASSERT(mira_ui_owner_source(o) == MIRA_UI_SOURCE_NETWORK);
    TEST_ASSERT(o->core.state_id == MIRA_STATE_OTA_SUCCESS);
}

static void test_custom_descriptor_copy_and_fallback(void)
{
    mira_ui_owner_t o;
    mira_ui_owner_init(&o, 7);
    mira_ui_state_desc_t custom = {
        .id = MIRA_STATE_CUSTOM,
        .name = "CUSTOM",
        .glyph = mira_glyph_spark,
        .palette = {0x1111, 0x2222, 0x3333},
        .bg = 0x0101,
        .motion = MIRA_MOTION_GLYPH,
        .transition_ms = 300,
        .particle_count = 64,
    };
    TEST_ASSERT(mira_ui_owner_set_app(&o, &custom, 0));
    custom.name[0] = 'X';
    custom.palette[0] = 0xFFFF;
    custom.glyph = NULL;
    custom.motion = MIRA_MOTION_BEACON;
    const mira_ui_state_desc_t *active = mira_ui_owner_active_desc(&o);
    TEST_ASSERT(strcmp(active->name, "CUSTOM") == 0);
    TEST_ASSERT(active->palette[0] == 0x1111);
    TEST_ASSERT(active->glyph == mira_glyph_spark);
    TEST_ASSERT(active->motion == MIRA_MOTION_GLYPH);

    mira_ui_state_desc_t noglyph = custom;
    noglyph.glyph = NULL;
    noglyph.motion = MIRA_MOTION_GLYPH;
    noglyph.id = MIRA_STATE_CUSTOM + 1;
    TEST_ASSERT(mira_ui_owner_set_app(&o, &noglyph, 400));
    active = mira_ui_owner_active_desc(&o);
    TEST_ASSERT(active->glyph == NULL);
    TEST_ASSERT(active->motion == MIRA_MOTION_SWARM);
    uint16_t buf[MIRA_UI_WIDTH * MIRA_UI_STRIP_H];
    mira_ui_core_step(&o.core, 500);
    mira_ui_core_render_strip(&o.core, 0, buf);
    for (int i = 0; i < MIRA_UI_WIDTH * MIRA_UI_STRIP_H; i++)
        TEST_ASSERT(buf[i] != 0xBEEF);
}

int main(void)
{
    RUN_TEST(test_builtin_catalog);
    RUN_TEST(test_smoothstep);
    RUN_TEST(test_transition_interrupt_preserves_positions_and_colors);
    RUN_TEST(test_owner_priority_and_latest_wins);
    RUN_TEST(test_system_boot_api_does_not_mask_system_updates);
    RUN_TEST(test_custom_descriptor_copy_and_fallback);
    return 0;
}
