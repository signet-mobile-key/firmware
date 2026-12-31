#include "signet_ui_core.h"

#include <stddef.h>
#include <string.h>

#define FX_ONE 65536
#define COLOR_FLOW_PERIOD_MS 4000u
#define COUNT_LAYOUT_MS 300u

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

/* Floor(sqrt(v)) using only integer arithmetic; keeps the BEACON radial
 * mapping deterministic and avoids pulling in floating-point helpers. */
static uint32_t isqrt_u32(uint32_t v)
{
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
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

/* Deterministic cyclic palette flow for FLOW states. A 16-bit phase advances
 * once every COLOR_FLOW_PERIOD_MS and is offset spatially by particle position
 * and index so the cloud shows several palette positions at once. */
static uint16_t flow_color(const signet_ui_core_t *core, uint32_t index, uint32_t now_ms)
{
    const signet_particle_t *p = &core->p[index];
    uint32_t time_phase =
        (uint32_t)(((uint64_t)(now_ms % COLOR_FLOW_PERIOD_MS) << 16) / COLOR_FLOW_PERIOD_MS);
    uint32_t spatial = ((uint32_t)p->x >> 8) +
                       ((((uint32_t)p->y >> 8) * 3u) & 0xFFFFu) +
                       index * 977u;
    uint32_t phase = (time_phase + spatial) & 0xFFFFu;
    uint32_t scaled = phase * 3u;
    uint32_t seg = scaled >> 16;
    uint32_t local = scaled & 0xFFFFu;
    /* Quarter-wave sine gives each palette segment a smooth ease in/out. */
    uint32_t mix = (uint32_t)sin_q15(local >> 2) << 1;
    if (mix > FX_ONE) mix = FX_ONE;
    uint32_t next = seg + 1u;
    if (next >= 3u) next = 0;
    return blend565(core->desc.palette[seg], core->desc.palette[next], mix);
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

static void init_particle(signet_ui_core_t *core, uint32_t i)
{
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

static void init_particles(signet_ui_core_t *core, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) init_particle(core, i);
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

static void motion_target(const signet_ui_core_t *core, uint32_t i, uint32_t now,
                          int32_t *tx, int32_t *ty);

static bool same_state_except_particle_count(const signet_ui_state_desc_t *a,
                                             const signet_ui_state_desc_t *b)
{
    return a->id == b->id && a->glyph == b->glyph && a->bg == b->bg &&
           a->motion == b->motion && a->transition_ms == b->transition_ms &&
           a->color_mode == b->color_mode &&
           a->palette[0] == b->palette[0] &&
           a->palette[1] == b->palette[1] &&
           a->palette[2] == b->palette[2] &&
           strncmp(a->name, b->name, sizeof(a->name)) == 0;
}

static void update_particle_count(signet_ui_core_t *core,
                                  const signet_ui_state_desc_t *desc,
                                  uint32_t count, uint32_t now_ms)
{
    uint32_t old = core->particle_count;
    uint32_t keep = count < old ? count : old;
    /* Snapshot the visible prefix so the ring can redistribute smoothly
     * instead of snapping every particle to its new angular target. */
    for (uint32_t i = 0; i < keep; i++) {
        signet_particle_t *p = &core->p[i];
        p->ox = p->x;
        p->oy = p->y;
        p->from_color = p->color;
    }
    core->particle_count = (uint16_t)count;
    core->desc = *desc;
    core->now_ms = now_ms;
    if (count > old) {
        for (uint32_t i = old; i < count; i++) {
            init_particle(core, i);
            signet_particle_t *p = &core->p[i];
            p->phase = (p->phase & 0xFFu) | ((uint32_t)(i * 977u) << 8);
            p->from_color = desc->bg;
            p->color = desc->bg;
            p->target_color = desc->palette[i % 3];
            p->vx = p->vy = 0;
        }
    }
    sort_by_angle(core);
    if (count > old) {
        /* New particles enter at their target slot and fade up from the
         * background over the layout transition. */
        for (uint32_t i = old; i < count; i++) {
            signet_particle_t *p = &core->p[i];
            int32_t tx, ty;
            motion_target(core, i, now_ms, &tx, &ty);
            p->x = p->ox = p->tx = tx;
            p->y = p->oy = p->ty = ty;
        }
    }
    uint32_t end = now_ms + COUNT_LAYOUT_MS;
    if (core->transition_start_ms < core->transition_end_ms &&
        core->transition_end_ms > end)
        end = core->transition_end_ms;
    core->layout_start_ms = now_ms;
    core->layout_end_ms = end;
    core->layout_ms = end - now_ms;
}

bool signet_ui_core_apply_state(signet_ui_core_t *core, const signet_ui_state_desc_t *desc, uint32_t now_ms)
{
    if (!core || !desc) return false;
    uint32_t count = desc->particle_count;
    if (count == 0 || count > SIGNET_UI_MAX_PARTICLES) count = SIGNET_UI_MAX_PARTICLES;
    if (core->has_state && core->state_id == desc->id &&
        same_state_except_particle_count(&core->desc, desc)) {
        if (count == core->particle_count) return false;
        update_particle_count(core, desc, count, now_ms);
        return true;
    }
    if (core->has_state && core->state_id == desc->id &&
        now_ms < core->transition_end_ms)
        return false;
    if (count < core->particle_count) core->particle_count = (uint16_t)count;
    else if (count > core->particle_count) {
        uint32_t old = core->particle_count;
        for (uint32_t i = old; i < count; i++) init_particle(core, i);
        core->particle_count = (uint16_t)count;
    }
    core->desc = *desc;
    core->state_id = desc->id;
    core->layout_start_ms = 0;
    core->layout_end_ms = 0;
    core->layout_ms = 0;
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
        /* Blend linear and square-root radial progress. Pure linear puts
         * many particles inside the first pixel at the centre and additive
         * overdraw saturates it into a box; pure sqrt leaves the centre
         * under-covered. This curve keeps a particle near the centre while
         * spreading the inner particles over subpixel Q16 positions. */
        uint32_t u_q16 = (uint32_t)(((uint64_t)t << 16) / period);
        uint32_t sqrt_q16 = isqrt_u32((uint32_t)(((uint64_t)t << 32) / period));
        uint32_t mix_q16 = (2u * u_q16 + sqrt_q16) / 3u;
        int32_t rad_q16 = (int32_t)(mix_q16 * 113u);
        uint32_t a = (uint32_t)i * 65536u / core->particle_count + t * 3u;
        int64_t x_q16 = ((int64_t)cx << 16) +
                        (((int64_t)rad_q16 * cos_q15(a)) >> 15);
        int64_t y_q16 = ((int64_t)cy << 16) +
                        (((int64_t)rad_q16 * sin_q15(a)) >> 15);
        int64_t cx_q16 = (int64_t)cx << 16;
        int64_t cy_q16 = (int64_t)cy << 16;
        x_q16 = ((x_q16 - cx_q16) * 3) / 4 + cx_q16;
        y_q16 = ((y_q16 - cy_q16) * 3) / 4 + cy_q16;
        *tx = clamp_pos((int32_t)x_q16);
        *ty = clamp_pos((int32_t)y_q16);
        return;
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
    if (core->layout_end_ms > core->layout_start_ms && now_ms < core->layout_end_ms) {
        uint32_t elapsed = now_ms > core->layout_start_ms ? now_ms - core->layout_start_ms : 0;
        ease = signet_ui_smoothstep_q16(elapsed, core->layout_ms);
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
        uint16_t target = p->target_color;
        if (core->desc.color_mode == SIGNET_UI_COLOR_FLOW) {
            target = flow_color(core, i, now_ms);
            p->target_color = target;
        }
        p->color = blend565(p->from_color, target, ease);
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
