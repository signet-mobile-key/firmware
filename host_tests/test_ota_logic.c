#include "test_util.h"
#include "signet_ota_logic.h"
#include "signet_ota_health.h"
#include "signet_ui.h"
#include "signet_ui_owner.h"
#include "signet_glyphs.h"
#include <stdint.h>
#include <string.h>

static void test_octet_stream(void)
{
    TEST_ASSERT(signet_ota_is_octet_stream("application/octet-stream"));
    TEST_ASSERT(signet_ota_is_octet_stream("APPLICATION/OCTET-STREAM"));
    TEST_ASSERT(signet_ota_is_octet_stream("Application/Octet-Stream"));
    TEST_ASSERT(signet_ota_is_octet_stream("application/octet-stream; charset=binary"));
    TEST_ASSERT(signet_ota_is_octet_stream("  application/octet-stream ; charset=binary  "));
    TEST_ASSERT(!signet_ota_is_octet_stream(NULL));
    TEST_ASSERT(!signet_ota_is_octet_stream(""));
    TEST_ASSERT(!signet_ota_is_octet_stream("   "));
    TEST_ASSERT(!signet_ota_is_octet_stream("application/json"));
    TEST_ASSERT(!signet_ota_is_octet_stream("text/plain"));
    TEST_ASSERT(!signet_ota_is_octet_stream("application/octet-streamx"));
    TEST_ASSERT(!signet_ota_is_octet_stream("application/octet-stream garbage"));
}

static void test_length_validation(void)
{
    const size_t slot = 0x1e0000u;
    TEST_ASSERT(!signet_ota_length_valid(0, slot));
    TEST_ASSERT(!signet_ota_length_valid(1, 0));
    TEST_ASSERT(signet_ota_length_valid(1, slot));
    TEST_ASSERT(signet_ota_length_valid(slot, slot));
    TEST_ASSERT(!signet_ota_length_valid(slot + 1, slot));
    TEST_ASSERT(!signet_ota_length_valid(101, 100));
    TEST_ASSERT(!signet_ota_length_valid((size_t)UINT32_MAX + 1u, (size_t)UINT32_MAX + 1u));
    TEST_ASSERT(!signet_ota_length_valid((size_t)UINT32_MAX + 1u, SIZE_MAX));
    TEST_ASSERT(signet_ota_length_valid(UINT32_MAX, UINT32_MAX));
}

static void test_progress_descriptor(void)
{
    const signet_ui_state_desc_t base = {
        .id = SIGNET_STATE_OTA_UPDATING,
        .name = "OTA",
        .glyph = signet_glyph_update,
        .palette = {0x1234, 0x5678, 0x9abc},
        .bg = 0x0010,
        .motion = SIGNET_MOTION_PULSE,
        .transition_ms = 250,
        .particle_count = 9,
    };
    signet_ui_state_desc_t out;

    memset(&out, 0xaa, sizeof(out));
    TEST_ASSERT(signet_ota_progress_desc(&base, 0, 100, &out));
    TEST_ASSERT(out.particle_count == 64);
    TEST_ASSERT(out.id == base.id);
    TEST_ASSERT(strcmp(out.name, base.name) == 0);
    TEST_ASSERT(out.glyph == base.glyph);
    TEST_ASSERT(out.palette[0] == base.palette[0]);
    TEST_ASSERT(out.palette[1] == base.palette[1]);
    TEST_ASSERT(out.palette[2] == base.palette[2]);
    TEST_ASSERT(out.bg == base.bg);
    TEST_ASSERT(out.motion == base.motion);
    TEST_ASSERT(out.transition_ms == base.transition_ms);

    TEST_ASSERT(signet_ota_progress_desc(&base, 100, 100, &out));
    TEST_ASSERT(out.particle_count == SIGNET_UI_MAX_PARTICLES);
    TEST_ASSERT(out.particle_count == 512);

    uint16_t prev = 64;
    for (size_t written = 1; written <= 100; written++) {
        TEST_ASSERT(signet_ota_progress_desc(&base, written, 100, &out));
        TEST_ASSERT(out.particle_count >= 64);
        TEST_ASSERT(out.particle_count <= SIGNET_UI_MAX_PARTICLES);
        TEST_ASSERT(out.particle_count >= prev);
        prev = out.particle_count;
    }

    TEST_ASSERT(signet_ota_progress_desc(&base, 50, 100, &out));
    TEST_ASSERT(out.particle_count > 64);
    TEST_ASSERT(out.particle_count < SIGNET_UI_MAX_PARTICLES);

    TEST_ASSERT(!signet_ota_progress_desc(NULL, 0, 100, &out));
    TEST_ASSERT(!signet_ota_progress_desc(&base, 0, 100, NULL));
    TEST_ASSERT(!signet_ota_progress_desc(&base, 0, 0, &out));
    TEST_ASSERT(!signet_ota_progress_desc(&base, 101, 100, &out));
}

static void test_success_animation_timing(void)
{
    const signet_ui_state_desc_t *success =
        signet_ui_builtin_state(SIGNET_STATE_OTA_SUCCESS);
    TEST_ASSERT(success != NULL);
    TEST_ASSERT(success->transition_ms > 0);
    TEST_ASSERT(SIGNET_OTA_SUCCESS_HOLD_MS >= 500);

    uint32_t reboot = signet_ota_success_reboot_ms(success);
    TEST_ASSERT(reboot == (uint32_t)success->transition_ms + SIGNET_OTA_SUCCESS_HOLD_MS);
    TEST_ASSERT(reboot > success->transition_ms);

    signet_ui_state_desc_t custom = *success;
    custom.transition_ms = 900;
    TEST_ASSERT(signet_ota_success_reboot_ms(&custom) ==
                900u + SIGNET_OTA_SUCCESS_HOLD_MS);
    TEST_ASSERT(signet_ota_success_reboot_ms(NULL) == SIGNET_OTA_SUCCESS_HOLD_MS);
}

static void test_health_confirm(void)
{
    TEST_ASSERT(!signet_ota_health_should_confirm(0, true));
    TEST_ASSERT(!signet_ota_health_should_confirm(29999, true));
    TEST_ASSERT(signet_ota_health_should_confirm(30000, true));
    TEST_ASSERT(signet_ota_health_should_confirm(60000, true));
    TEST_ASSERT(!signet_ota_health_should_confirm(30000, false));
    TEST_ASSERT(!signet_ota_health_should_confirm(60000, false));
}

static void test_network_custom_ota_descriptor(void)
{
    signet_ui_owner_t o;
    signet_ui_owner_init(&o, 0x12345678u);

    const signet_ui_state_desc_t progress_50 = {
        .id = SIGNET_STATE_CUSTOM + 7,
        .name = "OTA 50%",
        .glyph = signet_glyph_update,
        .palette = {0x0123, 0x0456, 0x0789},
        .bg = 0x0020,
        .motion = SIGNET_MOTION_PULSE,
        .transition_ms = 200,
        .particle_count = 150,
    };
    const signet_ui_state_desc_t progress_100 = {
        .id = SIGNET_STATE_CUSTOM + 8,
        .name = "OTA 100%",
        .glyph = signet_glyph_update_check,
        .palette = {0x0223, 0x0556, 0x0889},
        .bg = 0x0021,
        .motion = SIGNET_MOTION_RING,
        .transition_ms = 200,
        .particle_count = SIGNET_UI_MAX_PARTICLES,
    };

    TEST_ASSERT(signet_ui_owner_set_network(&o, &progress_50, 0));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_NETWORK);
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->id == progress_50.id);
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->particle_count == 150);
    TEST_ASSERT(strcmp(signet_ui_owner_active_desc(&o)->name, "OTA 50%") == 0);
    TEST_ASSERT(o.core.state_id == progress_50.id);

    /* Latest network descriptor wins. */
    TEST_ASSERT(signet_ui_owner_set_network(&o, &progress_100, 100));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_NETWORK);
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->id == progress_100.id);
    TEST_ASSERT(signet_ui_owner_active_desc(&o)->particle_count == SIGNET_UI_MAX_PARTICLES);
    TEST_ASSERT(o.core.state_id == progress_100.id);

    /* App priority remains above the custom network descriptor. */
    const signet_ui_state_desc_t *online = signet_ui_builtin_state(SIGNET_STATE_ONLINE);
    TEST_ASSERT(online != NULL);
    TEST_ASSERT(signet_ui_owner_set_app(&o, online, 200));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_APP);
    TEST_ASSERT(o.core.state_id == SIGNET_STATE_ONLINE);

    TEST_ASSERT(signet_ui_owner_set_network(&o, signet_ui_builtin_state(SIGNET_STATE_OTA_SUCCESS), 300));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_APP);
    TEST_ASSERT(o.core.state_id == SIGNET_STATE_ONLINE);

    TEST_ASSERT(signet_ui_owner_release_app(&o, 400));
    TEST_ASSERT(signet_ui_owner_source(&o) == SIGNET_UI_SOURCE_NETWORK);
    TEST_ASSERT(o.core.state_id == SIGNET_STATE_OTA_SUCCESS);
}

int main(void)
{
    RUN_TEST(test_octet_stream);
    RUN_TEST(test_length_validation);
    RUN_TEST(test_progress_descriptor);
    RUN_TEST(test_success_animation_timing);
    RUN_TEST(test_health_confirm);
    RUN_TEST(test_network_custom_ota_descriptor);
    return 0;
}
