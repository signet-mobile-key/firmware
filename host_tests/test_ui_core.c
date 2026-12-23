#include "signet_ui.h"
#include "signet_ui_core.h"
#include "signet_glyphs.h"
#include "test_util.h"

static void render_frame(const signet_ui_core_t *core, uint16_t *fb)
{
    for (int y0 = 0; y0 < SIGNET_UI_HEIGHT; y0 += SIGNET_UI_STRIP_H) {
        signet_ui_core_render_strip(core, y0, fb + y0 * SIGNET_UI_WIDTH);
    }
}

static void test_frame_render_is_bounded_and_deterministic(void)
{
    static uint16_t fb_a[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    static uint16_t fb_b[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    const uint32_t times[] = {0, 100, 400, 800, 5000};

    for (int state = SIGNET_STATE_BOOT; state <= SIGNET_STATE_IDLE; state++) {
        signet_ui_core_t a, b;
        signet_ui_core_init(&a, 0x12345678u);
        signet_ui_core_init(&b, 0x12345678u);
        const signet_ui_state_desc_t *desc = signet_ui_builtin_state((signet_state_id_t)state);
        TEST_ASSERT(desc != NULL);
        TEST_ASSERT(signet_ui_core_apply_state(&a, desc, 0));
        TEST_ASSERT(signet_ui_core_apply_state(&b, desc, 0));
        for (size_t ti = 0; ti < sizeof(times) / sizeof(times[0]); ti++) {
            signet_ui_core_step(&a, times[ti]);
            signet_ui_core_step(&b, times[ti]);
            for (size_t i = 0; i < SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT; i++) {
                fb_a[i] = 0xBEEF;
                fb_b[i] = 0xBEEF;
            }
            render_frame(&a, fb_a);
            render_frame(&b, fb_b);
            TEST_ASSERT(memcmp(fb_a, fb_b, sizeof(fb_a)) == 0);
            for (size_t i = 0; i < SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT; i++) {
                TEST_ASSERT(fb_a[i] != 0xBEEF);
            }
        }
        size_t count = 0;
        const signet_particle_t *p = signet_ui_core_particles(&a, &count);
        TEST_ASSERT(p != NULL);
        TEST_ASSERT(count <= SIGNET_UI_MAX_PARTICLES);
        for (size_t i = 0; i < count; i++) {
            TEST_ASSERT(p[i].x >= 0 && p[i].x <= SIGNET_UI_WIDTH * 65536);
            TEST_ASSERT(p[i].y >= 0 && p[i].y <= SIGNET_UI_HEIGHT * 65536);
        }
    }
}

static void test_strip_clips_particles_and_fills_background(void)
{
    uint16_t top[SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H + 32];
    uint16_t bottom[SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H + 32];
    signet_ui_core_t core;
    signet_ui_core_init(&core, 0xCAFEBABEu);
    TEST_ASSERT(signet_ui_core_apply_state(&core, signet_ui_builtin_state(SIGNET_STATE_IDLE), 0));
    signet_ui_core_step(&core, 1500);

    for (size_t i = 0; i < sizeof(top) / sizeof(top[0]); i++) {
        top[i] = 0xBEEF;
        bottom[i] = 0xBEEF;
    }
    signet_ui_core_render_strip(&core, 0, top);
    signet_ui_core_render_strip(&core, SIGNET_UI_HEIGHT - SIGNET_UI_STRIP_H, bottom);
    for (size_t i = 0; i < SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H; i++) {
        TEST_ASSERT(top[i] != 0xBEEF);
        TEST_ASSERT(bottom[i] != 0xBEEF);
    }
    for (size_t i = SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H; i < sizeof(top) / sizeof(top[0]); i++) {
        TEST_ASSERT(top[i] == 0xBEEF);
        TEST_ASSERT(bottom[i] == 0xBEEF);
    }

    /* Particles far outside a strip must leave that strip equal to an empty core. */
    signet_ui_core_t moved = core;
    signet_ui_core_t empty = core;
    empty.particle_count = 0;
    for (size_t i = 0; i < core.particle_count; i++) {
        moved.p[i].y = (int32_t)(1000 << 16);
    }
    uint16_t a[SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H];
    uint16_t b[SIGNET_UI_WIDTH * SIGNET_UI_STRIP_H];
    signet_ui_core_render_strip(&moved, 0, a);
    signet_ui_core_render_strip(&empty, 0, b);
    TEST_ASSERT(memcmp(a, b, sizeof(a)) == 0);
    CHECK(sizeof(signet_ui_core_t) <= 32768);
}

static void test_glyph_sampling_bounded_deterministic(void)
{
    uint8_t empty[SIGNET_GLYPH_BYTES] = {0};
    uint8_t full[SIGNET_GLYPH_BYTES];
    memset(full, 0xFF, sizeof(full));
    signet_point_t a[256], b[256];

    TEST_ASSERT(signet_glyph_sample(empty, a, 200) == 0);
    size_t n = signet_glyph_sample(full, a, 200);
    TEST_ASSERT(n == 140);
    size_t n2 = signet_glyph_sample(full, b, 200);
    TEST_ASSERT(n == n2);
    TEST_ASSERT(memcmp(a, b, n * sizeof(a[0])) == 0);
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT(a[i].x >= 0 && a[i].x < 32);
        TEST_ASSERT(a[i].y >= 0 && a[i].y < 32);
    }
    /* Sampling must keep the evenly spaced set-pixel ranks. */
    TEST_ASSERT(a[0].x == 3 && a[0].y == 0);
    TEST_ASSERT(a[139].x == 28 && a[139].y == 31);
    size_t capped = signet_glyph_sample(full, a, 7);
    TEST_ASSERT(capped <= 7);

    const uint8_t *spark = signet_glyph_find("spark");
    TEST_ASSERT(spark != NULL);
    TEST_ASSERT(signet_glyph_sample(spark, a, 200) > 0);
    TEST_ASSERT(signet_glyph_find("no_such_glyph") == NULL);
}

int main(void)
{
    puts("test_ui_core");
    RUN_TEST(test_frame_render_is_bounded_and_deterministic);
    RUN_TEST(test_strip_clips_particles_and_fills_background);
    RUN_TEST(test_glyph_sampling_bounded_deterministic);
    puts("OK");
    return 0;
}
