#include "deck_wallpaper.h"

#include "deck_theme.h"

#include <stdlib.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

typedef enum { WP_ORBS, WP_RINGS, WP_RIBBONS, WP_HORIZON } wp_kind_t;

typedef struct {
    const char *id;
    wp_kind_t kind;
    uint32_t bg;
    uint32_t c1;
    uint32_t c2;
    uint32_t c3;
} wp_def_t;

// 24 curated dark-studio abstract wallpapers across 4 families (kept in sync with editor/src/lib/wallpapers.ts).
static const wp_def_t k_wallpapers[] = {
    // 1. Orbs (luminous soft spheres)
    {"wp:aurora", WP_ORBS, 0x07131A, 0x00D4FF, 0x10B981, 0x3B82F6},
    {"wp:nebula", WP_ORBS, 0x0D0818, 0x8B5CF6, 0xEC4899, 0x6366F1},
    {"wp:ember", WP_ORBS, 0x140B09, 0xF59E0B, 0xEF4444, 0xFBBF24},
    {"wp:ocean", WP_ORBS, 0x06101E, 0x38BDF8, 0x2563EB, 0x14B8A6},
    {"wp:sakura", WP_ORBS, 0x140B14, 0xF472B6, 0xFB923C, 0xC084FC},
    {"wp:emerald", WP_ORBS, 0x061410, 0x34D399, 0x059669, 0x84CC16},
    // 2. Rings (concentric radar arcs)
    {"wp:cobalt_rings", WP_RINGS, 0x09111E, 0x3B82F6, 0x60A5FA, 0x1D4ED8},
    {"wp:cyber_rings", WP_RINGS, 0x0D0A16, 0x22D3EE, 0xF43F5E, 0x8B5CF6},
    {"wp:gold_rings", WP_RINGS, 0x11100C, 0xEAB308, 0xD97706, 0xFEF08A},
    {"wp:mint_rings", WP_RINGS, 0x091313, 0x2DD4BF, 0x06B6D4, 0x34D399},
    {"wp:crimson_rings", WP_RINGS, 0x140A0C, 0xF43F5E, 0xFB7185, 0xE11D48},
    {"wp:mono_rings", WP_RINGS, 0x0C0E12, 0x94A3B8, 0xCBD5E1, 0x475569},
    // 3. Ribbons (architectural bands)
    {"wp:prism", WP_RIBBONS, 0x0B0D14, 0x3B82F6, 0xA855F7, 0xF97316},
    {"wp:sunset", WP_RIBBONS, 0x160C12, 0xFB7185, 0xF59E0B, 0x8B5CF6},
    {"wp:glacier", WP_RIBBONS, 0x081219, 0x7DD3FC, 0x22D3EE, 0x3B82F6},
    {"wp:matrix", WP_RIBBONS, 0x07110C, 0x22C55E, 0x10B981, 0xA3E635},
    {"wp:copper", WP_RIBBONS, 0x140E0B, 0xEA580C, 0xFBBF24, 0xA8A29E},
    {"wp:indigo", WP_RIBBONS, 0x0B0E1E, 0x6366F1, 0x818CF8, 0x38BDF8},
    // 4. Horizon (layered atmospheric waves)
    {"wp:midnight", WP_HORIZON, 0x080D18, 0x1D4ED8, 0x0EA5E9, 0x38BDF8},
    {"wp:dusk", WP_HORIZON, 0x120D1A, 0x9333EA, 0xEC4899, 0xF472B6},
    {"wp:solar", WP_HORIZON, 0x140D08, 0xF97316, 0xFACC15, 0xFB923C},
    {"wp:lagoon", WP_HORIZON, 0x071417, 0x14B8A6, 0x38BDF8, 0x2DD4BF},
    {"wp:velvet", WP_HORIZON, 0x160A10, 0xE11D48, 0xA855F7, 0xFB7185},
    {"wp:graphite", WP_HORIZON, 0x0E1014, 0x475569, 0x94A3B8, 0xCBD5E1},
};

// ---- Flat RGB565 cache (PSRAM on S3 boards, heap in desktop simulator) --------------------------------------------

static uint16_t *s_wp_buf;
static lv_image_dsc_t s_wp_dsc;

void deck_wallpaper_free(void) {
    free(s_wp_buf);
    s_wp_buf = NULL;
    memset(&s_wp_dsc, 0, sizeof(s_wp_dsc));
}

const lv_image_dsc_t *deck_wallpaper_image(void) { return s_wp_buf ? &s_wp_dsc : NULL; }

static uint16_t *alloc_wp_buf(size_t bytes) {
#if defined(ESP_PLATFORM)
    // Only cache in PSRAM: never take 300 KB out of internal RAM (ESP32-C3 has no PSRAM and falls back cleanly).
    return (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return (uint16_t *)malloc(bytes);
#endif
}

static int32_t isqrt64(int64_t n) {
    if (n <= 0) return 0;
    uint64_t x = (uint64_t)n;
    uint64_t res = 0;
    uint64_t bit = (uint64_t)1 << 62;
    while (bit > x) bit >>= 2;
    while (bit != 0) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (int32_t)res;
}

static inline void blend_span(uint8_t *row, int32_t w, int32_t x0, int32_t x1, uint32_t color, uint8_t opa) {
    if (x1 < 0 || x0 >= w || opa == 0) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= w) x1 = w - 1;
    uint32_t sr = (color >> 16) & 0xFF, sg = (color >> 8) & 0xFF, sb = color & 0xFF;
    uint32_t inv = 255u - opa;
    uint8_t *p = row + (size_t)x0 * 3;
    for (int32_t x = x0; x <= x1; x++, p += 3) {
        p[0] = (uint8_t)((p[0] * inv + sr * opa + 127u) / 255u);
        p[1] = (uint8_t)((p[1] * inv + sg * opa + 127u) / 255u);
        p[2] = (uint8_t)((p[2] * inv + sb * opa + 127u) / 255u);
    }
}

static void row_circle(uint8_t *row, int32_t w, int32_t y, int32_t cx, int32_t cy, int32_t d, uint32_t color,
                       uint8_t opa) {
    int32_t r = d / 2;
    int32_t dy = y - cy;
    if (r <= 0 || dy < -r || dy > r) return;
    int32_t span = isqrt64((int64_t)r * r - (int64_t)dy * dy);
    blend_span(row, w, cx - span, cx + span, color, opa);
}

static void row_orb(uint8_t *row, int32_t w, int32_t y, int32_t cx, int32_t cy, int32_t d, uint32_t color,
                    uint8_t opa) {
    row_circle(row, w, y, cx, cy, d, color, (uint8_t)(opa / 2));
    row_circle(row, w, y, cx, cy, d * 62 / 100, color, opa);
}

static void row_ring(uint8_t *row, int32_t w, int32_t y, int32_t cx, int32_t cy, int32_t d, int32_t bw, uint32_t color,
                     uint8_t opa) {
    int32_t ro = d / 2;
    int32_t ri = ro - bw;
    int32_t dy = y - cy;
    if (ro <= 0 || dy < -ro || dy > ro) return;
    int32_t xo = isqrt64((int64_t)ro * ro - (int64_t)dy * dy);
    if (ri <= 0 || dy <= -ri || dy >= ri) {
        blend_span(row, w, cx - xo, cx + xo, color, opa);
    } else {
        int32_t xi = isqrt64((int64_t)ri * ri - (int64_t)dy * dy);
        blend_span(row, w, cx - xo, cx - xi, color, opa);
        blend_span(row, w, cx + xi, cx + xo, color, opa);
    }
}

static void row_round_rect(uint8_t *row, int32_t w, int32_t y, int32_t rx, int32_t ry, int32_t rw, int32_t rh,
                           int32_t rad, uint32_t color, uint8_t opa) {
    if (y < ry || y >= ry + rh || rw <= 0 || rh <= 0) return;
    if (rad > rh / 2) rad = rh / 2;
    if (rad > rw / 2) rad = rw / 2;
    int32_t inset = 0;
    if (y < ry + rad) {
        int32_t dy = (ry + rad) - y;
        inset = rad - isqrt64((int64_t)rad * rad - (int64_t)dy * dy);
    } else if (y >= ry + rh - rad) {
        int32_t dy = y - (ry + rh - rad - 1);
        inset = rad - isqrt64((int64_t)rad * rad - (int64_t)dy * dy);
    }
    blend_span(row, w, rx + inset, rx + rw - 1 - inset, color, opa);
}

static bool build_cached_image(lv_obj_t *layer, const wp_def_t *wp, int32_t w, int32_t h) {
    if (w <= 0 || h <= 0 || w > 1280) return false;
    size_t bytes = (size_t)w * (size_t)h * 2u;
    uint16_t *buf = alloc_wp_buf(bytes);
    if (!buf) return false;
    uint8_t *row = (uint8_t *)malloc((size_t)w * 3u);
    if (!row) {
        free(buf);
        return false;
    }

    lv_display_t *disp = lv_display_get_default();
    lv_color_format_t cf = disp ? lv_display_get_color_format(disp) : LV_COLOR_FORMAT_RGB565;
    bool swap = (cf == LV_COLOR_FORMAT_RGB565_SWAPPED);

    uint8_t bgr = (uint8_t)((wp->bg >> 16) & 0xFF);
    uint8_t bgg = (uint8_t)((wp->bg >> 8) & 0xFF);
    uint8_t bgb = (uint8_t)(wp->bg & 0xFF);
    int32_t side = LV_MAX(w, h);

    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            row[x * 3] = bgr;
            row[x * 3 + 1] = bgg;
            row[x * 3 + 2] = bgb;
        }
        switch (wp->kind) {
            case WP_ORBS:
                row_orb(row, w, y, w * 18 / 100, h * 22 / 100, side * 78 / 100, wp->c1, LV_OPA_30);
                row_orb(row, w, y, w * 84 / 100, h * 78 / 100, side * 82 / 100, wp->c2, LV_OPA_30);
                row_orb(row, w, y, w * 78 / 100, h * 18 / 100, side * 46 / 100, wp->c3, LV_OPA_20);
                break;
            case WP_RINGS: {
                int32_t cx = w * 76 / 100, cy = h * 26 / 100;
                int32_t bw = LV_MAX(2, LV_MIN(w, h) / 140);
                static const int32_t pcts[4] = {34, 58, 84, 114};
                static const uint8_t opas[4] = {LV_OPA_40, LV_OPA_30, LV_OPA_20, LV_OPA_20};
                row_orb(row, w, y, cx, cy, side * 66 / 100, wp->c3, LV_OPA_20);
                row_orb(row, w, y, w * 18 / 100, h * 85 / 100, side * 58 / 100, wp->c1, LV_OPA_20);
                for (int i = 0; i < 4; i++) {
                    row_ring(row, w, y, cx, cy, side * pcts[i] / 100, bw, i % 2 ? wp->c2 : wp->c1, opas[i]);
                }
                break;
            }
            case WP_RIBBONS: {
                int32_t bw = w * 68 / 100;
                int32_t bh = LV_MAX(22, h * 15 / 100);
                int32_t r = bh / 2;
                int32_t lh = LV_MAX(2, h / 160);
                row_round_rect(row, w, y, -bw * 18 / 100, h * 12 / 100, bw, bh, r, wp->c1, LV_OPA_30);
                row_round_rect(row, w, y, w - bw * 82 / 100, h * 36 / 100, bw, bh * 125 / 100, r, wp->c2, LV_OPA_30);
                row_round_rect(row, w, y, w * 8 / 100, h * 68 / 100, bw * 105 / 100, bh, r, wp->c3, LV_OPA_20);
                row_round_rect(row, w, y, w * 14 / 100, h * 55 / 100, w * 72 / 100, lh, lh / 2, wp->c1, LV_OPA_40);
                break;
            }
            case WP_HORIZON: {
                int32_t d1 = side * 165 / 100;
                int32_t d2 = side * 150 / 100;
                row_orb(row, w, y, w * 50 / 100, h * 18 / 100, side * 72 / 100, wp->c3, LV_OPA_20);
                row_circle(row, w, y, w * 32 / 100, h * 46 / 100 + d1 / 2, d1, wp->c1, LV_OPA_30);
                row_circle(row, w, y, w * 76 / 100, h * 58 / 100 + d2 / 2, d2, wp->c2, LV_OPA_30);
                break;
            }
        }
        uint16_t *dst = buf + (size_t)y * (size_t)w;
        const uint8_t *p = row;
        for (int32_t x = 0; x < w; x++, p += 3) {
            uint16_t px = (uint16_t)(((p[0] & 0xF8u) << 8) | ((p[1] & 0xFCu) << 3) | (p[2] >> 3));
            dst[x] = swap ? (uint16_t)((px >> 8) | (px << 8)) : px;
        }
    }
    free(row);

    s_wp_buf = buf;
    memset(&s_wp_dsc, 0, sizeof(s_wp_dsc));
    s_wp_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_wp_dsc.header.cf = swap ? LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565;
    s_wp_dsc.header.w = (uint32_t)w;
    s_wp_dsc.header.h = (uint32_t)h;
    s_wp_dsc.header.stride = (uint32_t)w * 2u;
    s_wp_dsc.data_size = (uint32_t)bytes;
    s_wp_dsc.data = (const uint8_t *)s_wp_buf;

    lv_obj_t *img = lv_image_create(layer);
    lv_obj_remove_style_all(img);
    lv_obj_set_clickable(img, false);
    lv_obj_set_pos(img, 0, 0);
    lv_obj_set_size(img, w, h);
    lv_image_set_src(img, &s_wp_dsc);
    return true;
}

// ---- Vector fallback for boards without PSRAM (ESP32-C3) ----------------------------------------------------------

static lv_obj_t *shape(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, radius, 0);
    return o;
}

static void add_orb(lv_obj_t *parent, int32_t cx, int32_t cy, int32_t d, uint32_t color, lv_opa_t opa) {
    lv_obj_t *outer = shape(parent, cx - d / 2, cy - d / 2, d, d, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_color(outer, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(outer, (lv_opa_t)(opa / 2), 0);

    int32_t d2 = d * 62 / 100;
    lv_obj_t *inner = shape(parent, cx - d2 / 2, cy - d2 / 2, d2, d2, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_color(inner, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(inner, opa, 0);
}

static void draw_orbs(lv_obj_t *layer, const wp_def_t *wp, int32_t w, int32_t h) {
    int32_t side = LV_MAX(w, h);
    add_orb(layer, w * 18 / 100, h * 22 / 100, side * 78 / 100, wp->c1, LV_OPA_30);
    add_orb(layer, w * 84 / 100, h * 78 / 100, side * 82 / 100, wp->c2, LV_OPA_30);
    add_orb(layer, w * 78 / 100, h * 18 / 100, side * 46 / 100, wp->c3, LV_OPA_20);
}

static void draw_rings(lv_obj_t *layer, const wp_def_t *wp, int32_t w, int32_t h) {
    int32_t side = LV_MAX(w, h);
    int32_t cx = w * 76 / 100, cy = h * 26 / 100;
    add_orb(layer, cx, cy, side * 66 / 100, wp->c3, LV_OPA_20);
    add_orb(layer, w * 18 / 100, h * 85 / 100, side * 58 / 100, wp->c1, LV_OPA_20);

    static const int32_t pcts[4] = {34, 58, 84, 114};
    static const lv_opa_t opas[4] = {LV_OPA_40, LV_OPA_30, LV_OPA_20, LV_OPA_20};
    int32_t bw = LV_MAX(2, LV_MIN(w, h) / 140);
    for (int i = 0; i < 4; i++) {
        int32_t d = side * pcts[i] / 100;
        lv_obj_t *ring = shape(layer, cx - d / 2, cy - d / 2, d, d, LV_RADIUS_CIRCLE);
        lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(ring, bw, 0);
        lv_obj_set_style_border_color(ring, lv_color_hex(i % 2 ? wp->c2 : wp->c1), 0);
        lv_obj_set_style_border_opa(ring, opas[i], 0);
    }
}

static void draw_ribbons(lv_obj_t *layer, const wp_def_t *wp, int32_t w, int32_t h) {
    int32_t bw = w * 68 / 100;
    int32_t bh = LV_MAX(22, h * 15 / 100);
    int32_t r = bh / 2;

    lv_obj_t *r1 = shape(layer, -bw * 18 / 100, h * 12 / 100, bw, bh, r);
    lv_obj_set_style_bg_color(r1, lv_color_hex(wp->c1), 0);
    lv_obj_set_style_bg_opa(r1, LV_OPA_30, 0);

    lv_obj_t *r2 = shape(layer, w - bw * 82 / 100, h * 36 / 100, bw, bh * 125 / 100, r);
    lv_obj_set_style_bg_color(r2, lv_color_hex(wp->c2), 0);
    lv_obj_set_style_bg_opa(r2, LV_OPA_30, 0);

    lv_obj_t *r3 = shape(layer, w * 8 / 100, h * 68 / 100, bw * 105 / 100, bh, r);
    lv_obj_set_style_bg_color(r3, lv_color_hex(wp->c3), 0);
    lv_obj_set_style_bg_opa(r3, LV_OPA_20, 0);

    int32_t lh = LV_MAX(2, h / 160);
    lv_obj_t *line = shape(layer, w * 14 / 100, h * 55 / 100, w * 72 / 100, lh, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_color(line, lv_color_hex(wp->c1), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_40, 0);
}

static void draw_horizon(lv_obj_t *layer, const wp_def_t *wp, int32_t w, int32_t h) {
    int32_t side = LV_MAX(w, h);
    add_orb(layer, w * 50 / 100, h * 18 / 100, side * 72 / 100, wp->c3, LV_OPA_20);

    int32_t d1 = side * 165 / 100;
    lv_obj_t *w1 = shape(layer, w * 32 / 100 - d1 / 2, h * 46 / 100, d1, d1, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_color(w1, lv_color_hex(wp->c1), 0);
    lv_obj_set_style_bg_opa(w1, LV_OPA_30, 0);

    int32_t d2 = side * 150 / 100;
    lv_obj_t *w2 = shape(layer, w * 76 / 100 - d2 / 2, h * 58 / 100, d2, d2, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_color(w2, lv_color_hex(wp->c2), 0);
    lv_obj_set_style_bg_opa(w2, LV_OPA_30, 0);
}

bool deck_wallpaper_build(lv_obj_t *layer, const char *id, int32_t w, int32_t h) {
    lv_obj_clean(layer);
    deck_wallpaper_free();
    if (!id || !id[0]) return false;
    const wp_def_t *wp = NULL;
    for (size_t i = 0; i < sizeof(k_wallpapers) / sizeof(k_wallpapers[0]); i++) {
        if (strcmp(k_wallpapers[i].id, id) == 0) {
            wp = &k_wallpapers[i];
            break;
        }
    }
    if (!wp) return false;
    wp_def_t bright;
    if (deck_theme->light) {  // the same shapes on a light ground
        bright = *wp;
        bright.bg = deck_theme->bg;
        wp = &bright;
    }
    if (build_cached_image(layer, wp, w, h)) {
        lv_obj_set_style_bg_opa(layer, LV_OPA_TRANSP, 0);
        return true;
    }
    lv_obj_set_style_bg_color(layer, lv_color_hex(wp->bg), 0);
    lv_obj_set_style_bg_opa(layer, LV_OPA_COVER, 0);
    switch (wp->kind) {
        case WP_ORBS: draw_orbs(layer, wp, w, h); break;
        case WP_RINGS: draw_rings(layer, wp, w, h); break;
        case WP_RIBBONS: draw_ribbons(layer, wp, w, h); break;
        case WP_HORIZON: draw_horizon(layer, wp, w, h); break;
    }
    return true;
}
