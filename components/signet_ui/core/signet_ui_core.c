#include "signet_ui_core.h"

#include <stddef.h>
#include <string.h>

#define FX_ONE 65536

/* Quarter-wave sine table, Q15. Linear interpolation keeps this cheap on the
 * ESP32-S3 and entirely deterministic on the host. */
static const int16_t sin_q15_tab[17] = {
    0, 3212, 6393, 9512, 12540, 15447, 18205, 20788, 23170,
    25330, 27245, 28898, 30274, 31357, 32138, 32610, 32767
};

static int32_t sin_q15(uint32_t phase)
{
    uint32_t quad = (phase >> 14) & 3u;
    uint32_t p = phase & 0x3FFFu;
    if (quad & 1u) p = 0x4000u - p;
    uint32_t idx = p >> 10;
    uint32_t frac = p & 0x3FFu;
    if (idx >= 16u)
        return (quad & 2u) ? -32767 : 32767;
    int32_t a = sin_q15_tab[idx];
    int32_t b = sin_q15_tab[idx + 1];
    int32_t v = a + (((b - a) * (int32_t)frac) >> 10);
    return (quad & 2u) ? -v : v;
}

static int32_t cos_q15(uint32_t phase)
{
    return sin_q15(phase + 16384u);
}

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static int32_t clamp_pos(int32_t v)
{
    const int32_t lo = 4 << 16;
    const int32_t hi = (SIGNET_UI_HEIGHT - 4) << 16;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint16_t blend565(uint16_t a, uint16_t b, uint32_t t)
{
    if (t >= FX_ONE) return b;
    uint32_t ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
    uint32_t br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
    uint32_t r = ar + (((int32_t)br - (int32_t)ar) * (int32_t)t >> 16);
    uint32_t g = ag + (((int32_t)bg - (int32_t)ag) * (int32_t)t >> 16);
    uint32_t bl = ab + (((int32_t)bb - (int32_t)ab) * (int32_t)t >> 16);
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

static void add_pixel(uint16_t *pixels, int strip_y0, int x, int y, uint16_t color, int weight)
{
    if (x < 0 || x >= SIGNET_UI_WIDTH || y < strip_y0 || y >= strip_y0 + SIGNET_UI_STRIP_H) return;
    uint16_t *dst = &pixels[(y - strip_y0) * SIGNET_UI_WIDTH + x];
    uint32_t sr = (color >> 11) & 0x1F, sg = (color >> 5) & 0x3F, sb = color & 0x1F;
    uint32_t dr = (*dst >> 11) & 0x1F, dg = (*dst >> 5) & 0x3F, db = *dst & 0x1F;
    uint32_t r = dr + (((sr * (uint32_t)weight) >> 8) * 31u) / 31u;
    uint32_t g = dg + (((sg * (uint32_t)weight) >> 8) * 63u) / 63u;
    uint32_t b = db + (((sb * (uint32_t)weight) >> 8) * 31u) / 31u;
    if (r > 31) r = 31;
    if (g > 63) g = 63;
    if (b > 31) b = 31;
    *dst = (uint16_t)((r << 11) | (g << 5) | b);
}

size_t signet_glyph_sample(const uint8_t glyph[SIGNET_GLYPH_BYTES], signet_point_t *out, size_t max_points)
{
    if (!glyph || !out || max_points == 0) return 0;
    if (max_points > SIGNET_UI_MAX_GLYPH_POINTS) max_points = SIGNET_UI_MAX_GLYPH_POINTS;
    size_t n = 0;
    for (size_t bit = 0; bit < 32u * 32u; bit++) {
        if (glyph[bit >> 3] & (1u << (bit & 7u))) n++;
    }
    if (n == 0) return 0;
    size_t wanted = n < max_points ? n : max_points;
    size_t rank = 0;
    size_t out_i = 0;
    size_t target = ((2 * out_i + 1) * n) / (2 * wanted);
    for (size_t bit = 0; bit < 32u * 32u && out_i < wanted; bit++) {
        if (!(glyph[bit >> 3] & (1u << (bit & 7u)))) continue;
        if (rank == target) {
            out[out_i].x = (int16_t)(bit % 32u);
            out[out_i].y = (int16_t)(bit / 32u);
            out_i++;
            if (out_i < wanted)
                target = ((2 * out_i + 1) * n) / (2 * wanted);
        }
        rank++;
    }
    return out_i;
}

static void init_particles(signet_ui_core_t *core, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        signet_particle_t *p = &core->p[i];
        uint32_t h = hash32(core->seed ^ (i * 2654435761u + 0x9e3779b9u));
        uint32_t ang = h & 0xFFFFu;
        int32_t rad = 24 + (int32_t)((h >> 16) % 64);
        p->x = p->ox = p->tx = (SIGNET_UI_WIDTH / 2) * FX_ONE + (int32_t)(((int64_t)rad * FX_ONE * cos_q15(ang)) >> 15);
        p->y = p->oy = p->ty = (SIGNET_UI_HEIGHT / 2) * FX_ONE + (int32_t)(((int64_t)rad * FX_ONE * sin_q15(ang)) >> 15);
        p->x = clamp_pos(p->x);
        p->y = clamp_pos(p->y);
        p->vx = p->vy = 0;
        p->phase = (h >> 8) & 0xFFFFu;
        p->size = 1;
        p->flags = (uint8_t)(i & 1u);
        p->color = p->from_color = p->target_color = 0x07FF;
    }
}

void signet_ui_core_init(signet_ui_core_t *core, uint32_t seed)
{
    if (!core) return;
    memset(core, 0, sizeof(*core));
    core->seed = seed;
    core->particle_count = SIGNET_UI_MAX_PARTICLES;
    init_particles(core, core->particle_count);
}

static int half_plane(int32_t dx, int32_t dy)
{
    return (dy > 0 || (dy == 0 && dx >= 0)) ? 0 : 1;
}

/* Stable radial ordering around the display centre: particles keep their
 * angular neighbours while morphing into a glyph. */
static void sort_by_angle(signet_ui_core_t *core)
{
    uint32_t n = core->particle_count;
    for (uint32_t i = 0; i < n; i++) core->order[i] = (uint16_t)i;
    for (uint32_t i = 1; i < n; i++) {
        uint16_t key = core->order[i];
        int32_t kdx = core->p[key].x - (SIGNET_UI_WIDTH / 2) * FX_ONE;
        int32_t kdy = core->p[key].y - (SIGNET_UI_HEIGHT / 2) * FX_ONE;
        int kh = half_plane(kdx, kdy);
        uint32_t j = i;
        while (j > 0) {
            uint16_t prev = core->order[j - 1];
            int32_t pdx = core->p[prev].x - (SIGNET_UI_WIDTH / 2) * FX_ONE;
            int32_t pdy = core->p[prev].y - (SIGNET_UI_HEIGHT / 2) * FX_ONE;
            int ph = half_plane(pdx, pdy);
            if (ph < kh) break;
            if (ph == kh) {
                int64_t cross = (int64_t)pdx * kdy - (int64_t)pdy * kdx;
                if (cross <= 0) break;
            }
            core->order[j] = prev;
            j--;
        }
        core->order[j] = key;
    }
}

bool signet_ui_core_apply_state(signet_ui_core_t *core, const signet_ui_state_desc_t *desc, uint32_t now_ms)
{
    if (!core || !desc) return false;
    if (core->has_state && core->state_id == desc->id &&
        now_ms < core->transition_end_ms)
        return false;
    uint32_t count = desc->particle_count;
    if (count == 0 || count > SIGNET_UI_MAX_PARTICLES) count = SIGNET_UI_MAX_PARTICLES;
    if (count < core->particle_count) core->particle_count = (uint16_t)count;
    else if (count > core->particle_count) {
        uint32_t old = core->particle_count;
        init_particles(core, core->particle_count); /* keep prefix stable */
        (void)old;
        core->particle_count = (uint16_t)count;
        for (uint32_t i = 0; i < count; i++) {
            if (i >= old) {
                uint32_t h = hash32(core->seed ^ (i * 2654435761u + 0x9e3779b9u));
                uint32_t ang = h & 0xFFFFu;
                int32_t rad = 24 + (int32_t)((h >> 16) % 64);
                signet_particle_t *p = &core->p[i];
                p->x = p->ox = (SIGNET_UI_WIDTH / 2) * FX_ONE + (int32_t)(((int64_t)rad * FX_ONE * cos_q15(ang)) >> 15);
                p->y = p->oy = (SIGNET_UI_HEIGHT / 2) * FX_ONE + (int32_t)(((int64_t)rad * FX_ONE * sin_q15(ang)) >> 15);
                p->color = p->from_color = 0x07FF;
                p->target_color = 0x07FF;
            }
        }
    }
    core->desc = *desc;
    core->state_id = desc->id;
    core->glyph_n = 0;
    if (desc->glyph)
        core->glyph_n = (uint16_t)signet_glyph_sample(desc->glyph, core->glyph_pts, SIGNET_UI_MAX_GLYPH_POINTS);
    core->slot_count = core->glyph_n;
    for (uint32_t i = 0; i < core->glyph_n; i++) {
        int32_t gx = core->glyph_pts[i].x;
        int32_t gy = core->glyph_pts[i].y;
        core->slots[i].x = (int16_t)((SIGNET_UI_WIDTH / 2) + ((gx * 5 + 2) - 80));
        core->slots[i].y = (int16_t)((SIGNET_UI_HEIGHT / 2) + ((gy * 5 + 2) - 80));
    }
    /* Snapshot the visible state so an interrupted transition starts exactly
     * where the previous frame left the particles. */
    for (uint32_t i = 0; i < core->particle_count; i++) {
        signet_particle_t *p = &core->p[i];
        p->ox = p->x;
        p->oy = p->y;
        p->from_color = p->color;
        p->target_color = desc->palette[i % 3];
        p->phase = (p->phase & 0xFFu) | ((uint32_t)(i * 977u) << 8);
    }
    core->transition_ms = desc->transition_ms;
    core->transition_start_ms = now_ms;
    core->transition_end_ms = now_ms + desc->transition_ms;
    core->now_ms = now_ms;
    core->has_state = true;
    sort_by_angle(core);
    return true;
}

static void motion_target(const signet_ui_core_t *core, uint32_t i, uint32_t now, int32_t *tx, int32_t *ty)
{
    const int cx = SIGNET_UI_WIDTH / 2;
    const int cy = SIGNET_UI_HEIGHT / 2;
    const signet_particle_t *p = &core->p[i];
    int32_t x, y;
    switch (core->desc.motion) {
    case SIGNET_MOTION_GLYPH:
        if (core->slot_count > 0) {
            uint32_t slot = core->order[i % core->particle_count] % core->slot_count;
            int32_t b = (int32_t)(sin_q15(p->phase + now * 2u) >> 16);
            x = core->slots[slot].x + b;
            y = core->slots[slot].y + (int32_t)(sin_q15(p->phase * 3u + now * 2u) >> 16);
        } else {
            uint32_t a = (uint32_t)(p->phase * 256u) + now * 18u + i * 257u;
            int32_t rad = 34 + (int32_t)(i % 5) * 9;
            x = cx + (int32_t)(((int64_t)rad * cos_q15(a)) >> 15);
            y = cy + (int32_t)(((int64_t)rad * sin_q15(a)) >> 15);
        }
        break;
    case SIGNET_MOTION_PULSE: {
        uint32_t period = 1800u;
        uint32_t t = (now + (uint32_t)(i % 9) * 90u) % period;
        int32_t rad = 12 + (int32_t)((t * 110u) / period) + (int32_t)((i % 3) * 3);
        uint32_t a = (uint32_t)(p->phase * 256u) + (uint32_t)i * 3271u;
        x = cx + (int32_t)(((int64_t)rad * cos_q15(a)) >> 15);
        y = cy + (int32_t)(((int64_t)rad * sin_q15(a)) >> 15);
        break;
    }
    case SIGNET_MOTION_RING: {
        uint32_t a = (uint32_t)i * 65536u / core->particle_count + now * 6u;
        int32_t rad = 74 + (int32_t)(sin_q15(now * 2u + (uint32_t)i * 512u) >> 14);
        x = cx + (int32_t)(((int64_t)rad * cos_q15(a)) >> 15);
        y = cy + (int32_t)(((int64_t)rad * sin_q15(a)) >> 15);
        break;
    }
    case SIGNET_MOTION_BEACON: {
        uint32_t period = 1500u;
        uint32_t t = (now + (uint32_t)i * 131u) % period;
        int32_t rad = 8 + (int32_t)((t * 105u) / period);
        uint32_t a = (uint32_t)i * 65536u / core->particle_count + t * 3u;
        x = cx + (int32_t)(((int64_t)rad * cos_q15(a)) >> 15);
        y = cy + (int32_t)(((int64_t)rad * sin_q15(a)) >> 15);
        break;
    }
    case SIGNET_MOTION_SWARM:
    default: {
        uint32_t base = (uint32_t)(p->phase & 0xFFu) * 256u;
        int32_t orbit = 26 + (int32_t)((p->flags ? 1 : -1) * ((i % 7) * 6));
        int32_t rad = orbit + (int32_t)(sin_q15(base * 3u + now * 2u) >> 16);
        uint32_t a = base + now * (p->flags ? 9u : 7u);
        x = cx + (int32_t)(((int64_t)rad * cos_q15(a)) >> 15);
        y = cy + (int32_t)(((int64_t)rad * sin_q15(a)) >> 15);
        break;
    }
    }
    x = (x - cx) * 3 / 4 + cx;
    y = (y - cy) * 3 / 4 + cy;
    *tx = clamp_pos(x << 16);
    *ty = clamp_pos(y << 16);
}

void signet_ui_core_step(signet_ui_core_t *core, uint32_t now_ms)
{
    if (!core || !core->has_state) return;
    core->now_ms = now_ms;
    uint32_t ease = 65536u;
    if (core->transition_end_ms > core->transition_start_ms && now_ms < core->transition_end_ms) {
        uint32_t elapsed = now_ms > core->transition_start_ms ? now_ms - core->transition_start_ms : 0;
        ease = signet_ui_smoothstep_q16(elapsed, core->transition_ms);
    }
    for (uint32_t i = 0; i < core->particle_count; i++) {
        signet_particle_t *p = &core->p[i];
        int32_t tx, ty;
        motion_target(core, i, now_ms, &tx, &ty);
        p->tx = tx;
        p->ty = ty;
        int32_t oldx = p->x, oldy = p->y;
        p->x = p->ox + (int32_t)(((int64_t)(tx - p->ox) * (int32_t)ease) >> 16);
        p->y = p->oy + (int32_t)(((int64_t)(ty - p->oy) * (int32_t)ease) >> 16);
        p->x = clamp_pos(p->x);
        p->y = clamp_pos(p->y);
        p->vx = p->x - oldx;
        p->vy = p->y - oldy;
        p->color = blend565(p->from_color, p->target_color, ease);
    }
}

void signet_ui_core_render_strip(const signet_ui_core_t *core, int y0, uint16_t *pixels)
{
    if (!pixels || y0 < 0 || y0 + SIGNET_UI_STRIP_H > SIGNET_UI_HEIGHT) return;
    uint16_t bg = core && core->has_state ? core->desc.bg : 0x0841;
    uint32_t br = (bg >> 11) & 0x1F, bgc = (bg >> 5) & 0x3F, bb = bg & 0x1F;
    const int cx = SIGNET_UI_WIDTH / 2, cy = SIGNET_UI_HEIGHT / 2;
    for (int y = 0; y < SIGNET_UI_STRIP_H; y++) {
        int dy = y0 + y - cy;
        for (int x = 0; x < SIGNET_UI_WIDTH; x++) {
            int dx = x - cx;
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
            pixels[y * SIGNET_UI_WIDTH + x] = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
    if (!core || !core->has_state) return;
    for (uint32_t i = 0; i < core->particle_count; i++) {
        const signet_particle_t *p = &core->p[i];
        int px = p->x >> 16;
        int py = p->y >> 16;
        int tx = px - (p->vx >> 17);
        int ty = py - (p->vy >> 17);
        if (tx >= 0 && tx < SIGNET_UI_WIDTH && ty >= y0 - 1 && ty < y0 + SIGNET_UI_STRIP_H + 1)
            add_pixel(pixels, y0, tx, ty, p->color, 55);
        if (py < y0 - 1 || py > y0 + SIGNET_UI_STRIP_H) continue;
        if (px < -1 || px > SIGNET_UI_WIDTH) continue;
        add_pixel(pixels, y0, px, py, p->color, 230);
        add_pixel(pixels, y0, px - 1, py, p->color, 100);
        add_pixel(pixels, y0, px + 1, py, p->color, 100);
        add_pixel(pixels, y0, px, py - 1, p->color, 100);
        add_pixel(pixels, y0, px, py + 1, p->color, 100);
        add_pixel(pixels, y0, px - 1, py - 1, p->color, 45);
        add_pixel(pixels, y0, px + 1, py - 1, p->color, 45);
        add_pixel(pixels, y0, px - 1, py + 1, p->color, 45);
        add_pixel(pixels, y0, px + 1, py + 1, p->color, 45);
    }
}

const signet_particle_t *signet_ui_core_particles(const signet_ui_core_t *core, size_t *count)
{
    if (count) *count = core ? core->particle_count : 0;
    return core ? core->p : NULL;
}
