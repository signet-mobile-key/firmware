#include "signet_ui.h"
#include "signet_ui_core.h"
#include "signet_glyphs.h"
#include "test_util.h"
#include <stdlib.h>

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x > y ? 1 : (x < y ? -1 : 0);
}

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

static uint16_t expected_background(uint16_t bg, int x, int y)
{
    uint32_t br = (bg >> 11) & 0x1F, bgc = (bg >> 5) & 0x3F, bb = bg & 0x1F;
    const int cx = SIGNET_UI_WIDTH / 2, cy = SIGNET_UI_HEIGHT / 2;
    int dx = x - cx;
    int dy = y - cy;
    int d2 = dx * dx + dy * dy;
    int vign = (d2 > 95 * 95) ? -((d2 - 95 * 95) / 600) : 0;
    int r = (int)br + (vign > -4 ? vign / 3 : -1);
    int g = (int)bgc + (vign > -8 ? vign / 2 : -1);
    int b = (int)bb + (vign > -4 ? vign / 3 : -1);
    if (r < 0) r = 0;
    if (r > 31) r = 31;
    if (g < 0) g = 0;
    if (g > 63) g = 63;
    if (b < 0) b = 0;
    if (b > 31) b = 31;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void test_online_declares_flow_and_builtin_states_are_static(void)
{
    for (int id = SIGNET_STATE_BOOT; id <= SIGNET_STATE_LAST_BUILTIN; id++) {
        const signet_ui_state_desc_t *d = signet_ui_builtin_state((signet_state_id_t)id);
        TEST_ASSERT(d != NULL);
        if (id == SIGNET_STATE_ONLINE)
            TEST_ASSERT(d->color_mode == SIGNET_UI_COLOR_FLOW);
        else
            TEST_ASSERT(d->color_mode == SIGNET_UI_COLOR_STATIC);
    }
    TEST_ASSERT(signet_ui_builtin_state(SIGNET_STATE_BOOT)->color_mode == SIGNET_UI_COLOR_STATIC);
    TEST_ASSERT(signet_ui_builtin_state(SIGNET_STATE_IDLE)->color_mode == SIGNET_UI_COLOR_STATIC);
    TEST_ASSERT(signet_ui_builtin_state(SIGNET_STATE_READY)->color_mode == SIGNET_UI_COLOR_STATIC);

    const signet_ui_state_desc_t *online = signet_ui_builtin_state(SIGNET_STATE_ONLINE);
    const signet_ui_state_desc_t *vpn_connecting =
        signet_ui_builtin_state(SIGNET_STATE_VPN_CONNECTING);
    TEST_ASSERT(online->color_mode == SIGNET_UI_COLOR_FLOW);
    TEST_ASSERT(online->palette[0] == 0x07E0);
    TEST_ASSERT(online->palette[1] == 0x07FF);
    TEST_ASSERT(online->palette[2] == 0xA81F);
    TEST_ASSERT(online->bg == 0x0841);
    TEST_ASSERT(online->bg == vpn_connecting->bg);
    const uint8_t *online_mask = signet_glyph_find("online");
    TEST_ASSERT(online_mask != NULL);
    TEST_ASSERT(online->glyph != NULL);
    TEST_ASSERT(memcmp(online->glyph, online_mask, SIGNET_GLYPH_BYTES) == 0);
    TEST_ASSERT(memcmp(online->glyph, signet_glyph_cloud, SIGNET_GLYPH_BYTES) != 0);
    TEST_ASSERT(online->motion == SIGNET_MOTION_GLYPH);
}

static void test_online_particle_colors_flow_deterministically(void)
{
    static uint16_t fb_a[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    static uint16_t fb_b[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    signet_ui_core_t a, b;
    signet_ui_core_init(&a, 0x13579BDFu);
    signet_ui_core_init(&b, 0x13579BDFu);
    const signet_ui_state_desc_t *online = signet_ui_builtin_state(SIGNET_STATE_ONLINE);
    TEST_ASSERT(online != NULL);
    TEST_ASSERT(signet_ui_core_apply_state(&a, online, 0));
    TEST_ASSERT(signet_ui_core_apply_state(&b, online, 0));

    const uint32_t times[] = {0, 1000, 2000, 3000};
    uint16_t colors_at_zero[SIGNET_UI_MAX_PARTICLES];
    size_t count = 0;
    bool changed = false;
    unsigned distinct = 0;
    for (size_t ti = 0; ti < sizeof(times) / sizeof(times[0]); ti++) {
        signet_ui_core_step(&a, times[ti]);
        signet_ui_core_step(&b, times[ti]);
        size_t na = 0, nb = 0;
        const signet_particle_t *pa = signet_ui_core_particles(&a, &na);
        const signet_particle_t *pb = signet_ui_core_particles(&b, &nb);
        TEST_ASSERT(pa != NULL && pb != NULL);
        TEST_ASSERT(na == nb && na > 0);
        count = na;
        for (size_t i = 0; i < na; i++)
            TEST_ASSERT(pa[i].color == pb[i].color);
        for (size_t i = 0; i < SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT; i++) {
            fb_a[i] = 0xBEEF;
            fb_b[i] = 0xBEEF;
        }
        render_frame(&a, fb_a);
        render_frame(&b, fb_b);
        TEST_ASSERT(memcmp(fb_a, fb_b, sizeof(fb_a)) == 0);

        if (ti == 0) {
            for (size_t i = 0; i < count; i++)
                colors_at_zero[i] = pa[i].color;
        } else if (ti == 1) {
            for (size_t i = 0; i < count; i++) {
                if (pa[i].color != colors_at_zero[i]) changed = true;
            }
        }
        if (ti == sizeof(times) / sizeof(times[0]) - 1) {
            for (size_t i = 0; i < count; i++) {
                TEST_ASSERT(pa[i].color != online->bg);
                bool seen = false;
                for (size_t j = 0; j < i; j++) {
                    if (pa[j].color == pa[i].color) {
                        seen = true;
                        break;
                    }
                }
                if (!seen) distinct++;
            }
        }
    }
    TEST_ASSERT(changed);
    TEST_ASSERT(distinct >= 2);
}

static void test_online_background_remains_static(void)
{
    static uint16_t fb_t0[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    static uint16_t fb_t1500[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    static uint16_t bg_frame[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    const signet_ui_state_desc_t *online = signet_ui_builtin_state(SIGNET_STATE_ONLINE);
    TEST_ASSERT(online != NULL);

    signet_ui_core_t core, empty;
    signet_ui_core_init(&core, 0x2468ACE0u);
    TEST_ASSERT(signet_ui_core_apply_state(&core, online, 0));
    empty = core;
    empty.particle_count = 0;

    const int corners[][2] = {
        {0, 0}, {SIGNET_UI_WIDTH - 1, 0},
        {0, SIGNET_UI_HEIGHT - 1}, {SIGNET_UI_WIDTH - 1, SIGNET_UI_HEIGHT - 1}
    };
    signet_ui_core_step(&core, 0);
    render_frame(&core, fb_t0);
    signet_ui_core_step(&core, 1500);
    render_frame(&core, fb_t1500);
    for (size_t i = 0; i < sizeof(corners) / sizeof(corners[0]); i++) {
        int x = corners[i][0], y = corners[i][1];
        uint16_t expected = expected_background(online->bg, x, y);
        size_t idx = (size_t)y * SIGNET_UI_WIDTH + (size_t)x;
        TEST_ASSERT(fb_t0[idx] == expected);
        TEST_ASSERT(fb_t1500[idx] == expected);
        TEST_ASSERT(fb_t0[idx] == fb_t1500[idx]);
    }

    render_frame(&empty, bg_frame);
    for (int y = 0; y < SIGNET_UI_HEIGHT; y++) {
        for (int x = 0; x < SIGNET_UI_WIDTH; x++) {
            size_t idx = (size_t)y * SIGNET_UI_WIDTH + (size_t)x;
            TEST_ASSERT(bg_frame[idx] == expected_background(online->bg, x, y));
        }
    }
    signet_ui_core_step(&empty, 1500);
    static uint16_t bg_later[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    render_frame(&empty, bg_later);
    TEST_ASSERT(memcmp(bg_frame, bg_later, sizeof(bg_frame)) == 0);
}

static void test_static_state_particles_do_not_flow(void)
{
    const signet_state_id_t states[] = {SIGNET_STATE_IDLE, SIGNET_STATE_READY};
    for (size_t si = 0; si < sizeof(states) / sizeof(states[0]); si++) {
        const signet_ui_state_desc_t *desc = signet_ui_builtin_state(states[si]);
        TEST_ASSERT(desc != NULL);
        TEST_ASSERT(desc->color_mode == SIGNET_UI_COLOR_STATIC);

        signet_ui_core_t core;
        signet_ui_core_init(&core, 0x0BADF00Du);
        TEST_ASSERT(signet_ui_core_apply_state(&core, desc, 0));
        signet_ui_core_step(&core, 1500);
        size_t count = 0;
        const signet_particle_t *p = signet_ui_core_particles(&core, &count);
        TEST_ASSERT(p != NULL && count > 0);
        uint16_t steady[SIGNET_UI_MAX_PARTICLES];
        for (size_t i = 0; i < count; i++) {
            TEST_ASSERT(p[i].color == desc->palette[i % 3]);
            steady[i] = p[i].color;
        }
        const uint32_t later[] = {2500, 3500};
        for (size_t ti = 0; ti < sizeof(later) / sizeof(later[0]); ti++) {
            signet_ui_core_step(&core, later[ti]);
            p = signet_ui_core_particles(&core, &count);
            for (size_t i = 0; i < count; i++) {
                TEST_ASSERT(p[i].color == steady[i]);
                TEST_ASSERT(p[i].color == desc->palette[i % 3]);
            }
        }
    }
}

static void test_particle_count_update_preserves_prefix_and_transition(void)
{
    signet_ui_core_t core;
    signet_ui_core_init(&core, 0x12345678u);
    signet_ui_state_desc_t base = *signet_ui_builtin_state(SIGNET_STATE_OTA_UPDATING);
    base.particle_count = 64;
    TEST_ASSERT(signet_ui_core_apply_state(&core, &base, 1000));
    uint32_t start = core.transition_start_ms;
    uint32_t end = core.transition_end_ms;
    signet_ui_core_step(&core, 1250);
    TEST_ASSERT(core.particle_count == 64);

    signet_particle_t before[SIGNET_UI_MAX_PARTICLES];
    memcpy(before, core.p, 64 * sizeof(before[0]));

    /* OTA progress grows particle_count mid-transition. Existing particles
     * and the state transition timeline must stay untouched. */
    signet_ui_state_desc_t grow = base;
    grow.particle_count = 80;
    TEST_ASSERT(signet_ui_core_apply_state(&core, &grow, 1300));
    TEST_ASSERT(core.particle_count == 80);
    TEST_ASSERT(core.transition_start_ms == start);
    TEST_ASSERT(core.transition_end_ms == end);
    for (size_t i = 0; i < 64; i++) {
        TEST_ASSERT(core.p[i].x == before[i].x && core.p[i].y == before[i].y);
        TEST_ASSERT(core.p[i].color == before[i].color);
        TEST_ASSERT(core.p[i].phase == before[i].phase);
    }
    for (size_t i = 64; i < core.particle_count; i++) {
        TEST_ASSERT(core.p[i].x >= 0 && core.p[i].x <= SIGNET_UI_WIDTH * 65536);
        TEST_ASSERT(core.p[i].y >= 0 && core.p[i].y <= SIGNET_UI_HEIGHT * 65536);
        TEST_ASSERT(core.p[i].color == base.bg);
        TEST_ASSERT(core.p[i].target_color == base.palette[i % 3]);
    }
    signet_ui_core_step(&core, 1333);
    for (size_t i = 0; i < 64; i++) {
        int32_t dx = core.p[i].x - before[i].x;
        int32_t dy = core.p[i].y - before[i].y;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        TEST_ASSERT(dx <= (16 << 16) && dy <= (16 << 16));
    }

    /* Further updates after the transition ends also avoid restarting it. */
    signet_ui_core_step(&core, 3000);
    memcpy(before, core.p, 80 * sizeof(before[0]));
    signet_ui_state_desc_t more = base;
    more.particle_count = 96;
    TEST_ASSERT(signet_ui_core_apply_state(&core, &more, 3100));
    TEST_ASSERT(core.particle_count == 96);
    TEST_ASSERT(core.transition_start_ms == start);
    TEST_ASSERT(core.transition_end_ms == end);
    for (size_t i = 0; i < 80; i++) {
        TEST_ASSERT(core.p[i].x == before[i].x && core.p[i].y == before[i].y);
        TEST_ASSERT(core.p[i].color == before[i].color);
    }

    /* Shrinking keeps the remaining prefix too. */
    signet_ui_state_desc_t shrink = base;
    shrink.particle_count = 72;
    TEST_ASSERT(signet_ui_core_apply_state(&core, &shrink, 3200));
    TEST_ASSERT(core.particle_count == 72);
    TEST_ASSERT(core.transition_start_ms == start);
    TEST_ASSERT(core.transition_end_ms == end);
    for (size_t i = 0; i < 72; i++) {
        TEST_ASSERT(core.p[i].x == before[i].x && core.p[i].y == before[i].y);
        TEST_ASSERT(core.p[i].color == before[i].color);
    }
}

static void test_progress_particle_update_is_continuous_and_settles(void)
{
    signet_ui_core_t core, fresh;
    signet_ui_core_init(&core, 0x12345678u);
    signet_ui_state_desc_t base = *signet_ui_builtin_state(SIGNET_STATE_OTA_UPDATING);
    base.particle_count = 64;
    TEST_ASSERT(signet_ui_core_apply_state(&core, &base, 0));
    for (uint32_t t = 33; t <= 2000; t += 33)
        signet_ui_core_step(&core, t);

    signet_particle_t before[SIGNET_UI_MAX_PARTICLES];
    memcpy(before, core.p, 64 * sizeof(before[0]));
    signet_ui_state_desc_t grow = base;
    grow.particle_count = 96;
    TEST_ASSERT(signet_ui_core_apply_state(&core, &grow, 2033));
    for (size_t i = 0; i < 64; i++) {
        TEST_ASSERT(core.p[i].x == before[i].x);
        TEST_ASSERT(core.p[i].y == before[i].y);
        TEST_ASSERT(core.p[i].vx == before[i].vx);
        TEST_ASSERT(core.p[i].vy == before[i].vy);
        TEST_ASSERT(core.p[i].color == before[i].color);
    }
    for (size_t i = 64; i < 96; i++) {
        TEST_ASSERT(core.p[i].color == base.bg);
        TEST_ASSERT(core.p[i].target_color == base.palette[i % 3]);
    }

    int32_t prev_x[SIGNET_UI_MAX_PARTICLES];
    int32_t prev_y[SIGNET_UI_MAX_PARTICLES];
    for (size_t i = 0; i < 64; i++) {
        prev_x[i] = core.p[i].x;
        prev_y[i] = core.p[i].y;
    }
    uint32_t max_avg_q16 = 0, max_median_q16 = 0;
    for (uint32_t t = 2033; t <= 2600; t += 33) {
        signet_ui_core_step(&core, t);
        uint32_t ds[64];
        uint64_t sum = 0;
        for (size_t i = 0; i < 64; i++) {
            int32_t dx = core.p[i].x - prev_x[i];
            int32_t dy = core.p[i].y - prev_y[i];
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            ds[i] = (uint32_t)(dx > dy ? dx : dy);
            sum += ds[i];
            prev_x[i] = core.p[i].x;
            prev_y[i] = core.p[i].y;
        }
        qsort(ds, 64, sizeof(ds[0]), cmp_u32);
        uint32_t avg = (uint32_t)(sum / 64u);
        if (avg > max_avg_q16) max_avg_q16 = avg;
        if (ds[32] > max_median_q16) max_median_q16 = ds[32];
    }
    TEST_ASSERT(max_avg_q16 > 0);
    /* Progress growth must not snap the whole field to new ring angles at once. */
    TEST_ASSERT(max_avg_q16 <= (10u << 16));
    TEST_ASSERT(max_median_q16 <= (10u << 16));

    signet_ui_core_step(&core, 3000);
    for (size_t i = 64; i < 96; i++)
        TEST_ASSERT(core.p[i].color == base.palette[i % 3]);

    signet_ui_core_init(&fresh, 0x12345678u);
    TEST_ASSERT(signet_ui_core_apply_state(&fresh, &grow, 0));
    signet_ui_core_step(&fresh, 3000);
    for (size_t i = 0; i < 96; i++) {
        TEST_ASSERT(core.p[i].x == fresh.p[i].x);
        TEST_ASSERT(core.p[i].y == fresh.p[i].y);
        TEST_ASSERT(core.p[i].color == fresh.p[i].color);
    }
}

static void test_beacon_fills_center_without_shrinking_extent(void)
{
    signet_ui_core_t core;
    signet_ui_core_init(&core, 0x12345678u);
    TEST_ASSERT(signet_ui_core_apply_state(&core,
                                            signet_ui_builtin_state(SIGNET_STATE_SETUP), 0));
    const int64_t cx = (int64_t)(SIGNET_UI_WIDTH / 2) << 16;
    const int64_t cy = (int64_t)(SIGNET_UI_HEIGHT / 2) << 16;
    const int64_t near2 = (2LL << 16) * (2LL << 16);
    const int64_t outer2 = (78LL << 16) * (78LL << 16);

    for (uint32_t now = 33; now <= 4000; now += 33) {
        signet_ui_core_step(&core, now);
        if (now < 2000) continue; /* steady state after transition */
        size_t count = 0;
        const signet_particle_t *p = signet_ui_core_particles(&core, &count);
        TEST_ASSERT(p != NULL && count > 0);
        int64_t nearest = INT64_MAX, farthest = 0;
        for (size_t i = 0; i < count; i++) {
            int64_t dx = (int64_t)p[i].x - cx;
            int64_t dy = (int64_t)p[i].y - cy;
            int64_t d2 = dx * dx + dy * dy;
            if (d2 < nearest) nearest = d2;
            if (d2 > farthest) farthest = d2;
        }
        /* BEACON is a continuous spiral beacon: it must keep the center
         * covered (no square/round hole) while still reaching the outer ring. */
        TEST_ASSERT(nearest <= near2);
        TEST_ASSERT(farthest >= outer2);
    }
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

static void test_beacon_center_does_not_saturate_into_block(void)
{
    static uint16_t fb[SIGNET_UI_WIDTH * SIGNET_UI_HEIGHT];
    signet_ui_core_t core;
    signet_ui_core_init(&core, 0x4d495241u);
    TEST_ASSERT(signet_ui_core_apply_state(&core,
                                            signet_ui_builtin_state(SIGNET_STATE_SETUP), 0));
    const int cx = SIGNET_UI_WIDTH / 2, cy = SIGNET_UI_HEIGHT / 2;
    uint32_t max_saturated = 0;
    for (uint32_t now = 33; now <= 5000; now += 33) {
        signet_ui_core_step(&core, now);
        render_frame(&core, fb);
        uint32_t saturated = 0;
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                if (fb[(cy + dy) * SIGNET_UI_WIDTH + (cx + dx)] == 0xFFFF)
                    saturated++;
            }
        }
        if (saturated > max_saturated) max_saturated = saturated;
    }
    /* Additive overdraw from many particles collapsing onto the centre
     * used to turn the old centre gap into a solid white 3x3 box. */
    TEST_ASSERT(max_saturated <= 2);
}

int main(void)
{
    puts("test_ui_core");
    RUN_TEST(test_frame_render_is_bounded_and_deterministic);
    RUN_TEST(test_strip_clips_particles_and_fills_background);
    RUN_TEST(test_online_declares_flow_and_builtin_states_are_static);
    RUN_TEST(test_online_particle_colors_flow_deterministically);
    RUN_TEST(test_online_background_remains_static);
    RUN_TEST(test_static_state_particles_do_not_flow);
    RUN_TEST(test_particle_count_update_preserves_prefix_and_transition);
    RUN_TEST(test_progress_particle_update_is_continuous_and_settles);
    RUN_TEST(test_beacon_fills_center_without_shrinking_extent);
    RUN_TEST(test_beacon_center_does_not_saturate_into_block);
    RUN_TEST(test_glyph_sampling_bounded_deterministic);
    puts("OK");
    return 0;
}
