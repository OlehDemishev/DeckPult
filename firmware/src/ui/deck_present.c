#include "deck_present.h"

#include "deck_theme.h"

#include <string.h>

#if defined(ESP_PLATFORM) && !defined(__clang__)
#pragma GCC optimize("O2")  // the loops over the pixels of a frame; the rest of the firmware is built for size
#endif

static int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

int32_t deck_pres_rubber(int32_t off, int32_t dim) {
    int32_t max_rb = dim / 5;
    return clampi(off / 3, -max_rb, max_rb);
}

void deck_pres_turn_vec(int turns, int32_t tx, int32_t ty, int32_t *px, int32_t *py) {
    switch (turns & 3) {  // derived from deck_turn_area() of hw_logic.c
        case 1: *px = ty, *py = -tx; break;
        case 2: *px = -tx, *py = -ty; break;
        case 3: *px = -ty, *py = tx; break;
        default: *px = tx, *py = ty; break;
    }
}

static int32_t lerp(int32_t a, int32_t b, int32_t p) { return a + (b - a) * p / DECK_PRES_GROW_END; }

// The rows' insets of a round corner: r - sqrt(r^2 - (r - y - 1/2)^2), found by walking along the circle.
static void set_corners(deck_pres_frame_t *f, int32_t radius) {
    int32_t max = (f->ww < f->wh ? f->ww : f->wh) / 2;
    radius = clampi(radius, 0, max < DECK_PRES_RADIUS_MAX ? max : DECK_PRES_RADIUS_MAX);
    f->radius = radius;
    int32_t in = radius;
    for (int32_t y = 0; y < radius; y++) {
        int32_t dy = 2 * (radius - y) - 1;  // in half pixels, like dx below
        while (in > 0) {
            int32_t dx = 2 * (radius - in) + 1;
            if (dx * dx + dy * dy > 4 * radius * radius) break;
            in--;
        }
        f->inset[y] = (uint8_t)in;
    }
}

static void layout_window(deck_pres_frame_t *f, const deck_pres_view_t *v) {
    int32_t w = f->w, h = f->h, p = clampi(v->off, 0, DECK_PRES_GROW_END);
    int32_t x = v->from.x, y = v->from.y, rw = v->from.w, rh = v->from.h;  // turned to the panel:
    switch (v->turns & 3) {
        case 1: x = v->from.y, y = h - v->from.x - v->from.w, rw = v->from.h, rh = v->from.w; break;
        case 2: x = w - v->from.x - v->from.w, y = h - v->from.y - v->from.h; break;
        case 3: x = w - v->from.y - v->from.h, y = v->from.x, rw = v->from.h, rh = v->from.w; break;
        default: break;
    }
    int32_t x1 = clampi(lerp(x + rw, w, p), 1, w), y1 = clampi(lerp(y + rh, h, p), 1, h);
    f->window = true;
    f->wx = clampi(lerp(x, 0, p), 0, x1 - 1);
    f->wy = clampi(lerp(y, 0, p), 0, y1 - 1);
    f->ww = x1 - f->wx;
    f->wh = y1 - f->wy;
    f->step_x = (((int32_t)w << 16) + f->ww - 1) / f->ww;  // rounded up: gives exactly x * w / ww
    f->step_y = (((int32_t)h << 16) + f->wh - 1) / f->wh;
    // Round for most of the way, or the window looks like a cut-out; the screen's own corners are square.
    set_corners(f, v->from.radius * clampi((DECK_PRES_GROW_END - p) * 4, 0, DECK_PRES_GROW_END) / DECK_PRES_GROW_END);
    f->dim = (uint8_t)(p * (deck_theme->light ? 8 : 20) / DECK_PRES_GROW_END);  // sets the window off from the page behind it
    f->alpha1 = (uint8_t)clampi(p * 255 * 4 / DECK_PRES_GROW_END, 0, 255);  // there after a quarter of the way
}

void deck_pres_window_plain(deck_pres_frame_t *f) {
    if (!f->window) return;
    // Whole words, see display_rgb.cpp.
    f->ww = (f->ww + (f->wx & 1) + 1) & ~1;
    f->wx &= ~1;
    if (f->wx + f->ww > f->w) f->ww = f->w - f->wx;
    for (int32_t y = 0; y < f->radius; y++) f->inset[y] &= (uint8_t)~1;
    f->step_x = f->step_y = 1 << 16;
    f->dim = 0;
}

void deck_pres_layout(deck_pres_frame_t *f, const deck_pres_view_t *v, int32_t w, int32_t h, const uint16_t *old_pic,
                      const uint16_t *new_pic, uint16_t bg) {
    memset(f, 0, sizeof(*f));
    f->w = w;
    f->h = h;
    f->bg = bg;
    f->alpha1 = 255;
    bool turned = (v->turns & 1) != 0;
    int32_t lw = turned ? h : w, lh = turned ? w : h;  // logical size
    int32_t dim = v->horiz ? lw : lh;
    int32_t ox = 0, oy = 0, nx = 0, ny = 0;  // logical translations of old / new
    f->src[0] = old_pic;
    f->src[1] = (v->has_new && new_pic) ? new_pic : NULL;
    if (f->src[1] && v->mode == DECK_PRES_GROW) {
        if (v->shrink) f->src[0] = new_pic, f->src[1] = old_pic;
        layout_window(f, v);
        if (v->off <= 0) f->src[1] = NULL;
        return;
    }
    if (f->src[1]) {
        int32_t off = clampi(v->off, -dim, dim);
        int32_t mag = off < 0 ? -off : off;
        int32_t nrel = off < 0 ? dim + off : -dim + off;  // new picture's position along the axis
        switch (v->mode) {
            case DECK_PRES_FADE: f->alpha1 = (uint8_t)clampi((mag * 255) / (dim ? dim : 1), 0, 255); break;
            case DECK_PRES_ZOOM:  // new page covers the old one, which stays
                if (v->horiz) nx = nrel; else ny = nrel;
                break;
            default:
                if (v->horiz) ox = off, nx = nrel; else oy = off, ny = nrel;
                break;
        }
    } else {
        int32_t rb = deck_pres_rubber(v->off, dim);
        if (v->horiz) ox = rb; else oy = rb;
    }
    deck_pres_turn_vec(v->turns, ox, oy, &f->tx[0], &f->ty[0]);
    deck_pres_turn_vec(v->turns, nx, ny, &f->tx[1], &f->ty[1]);
}

// 5-6-5 blend of two pixels in panel byte order (or not swapped, `native`): a in 0..32 is the weight of b.
static inline uint16_t blend565(uint16_t pa, uint16_t pb, uint32_t a, bool native) {
    uint32_t ca = native ? pa : (uint16_t)((pa >> 8) | (pa << 8)), cb = native ? pb : (uint16_t)((pb >> 8) | (pb << 8));
    ca = (ca | ca << 16) & 0x07E0F81Fu;
    cb = (cb | cb << 16) & 0x07E0F81Fu;
    uint32_t r = (ca * (32 - a) + cb * a) >> 5;
    r &= 0x07E0F81Fu;
    uint16_t out = (uint16_t)(r | r >> 16);
    return native ? out : (uint16_t)((out >> 8) | (out << 8));
}

// The RGB boards call this from the panel's interrupt, which must not wait for code to come from flash.
#ifdef ESP_PLATFORM
#include <esp_attr.h>
#define COMPOSE_ATTR IRAM_ATTR
#else
#define COMPOSE_ATTR
#endif

// Part [*a, *b) of row y inside the window, and the row of the picture that shows there. False = none.
static inline __attribute__((always_inline)) bool window_row(const deck_pres_frame_t *f, int32_t y, int32_t *a, int32_t *b, int32_t *sy) {
    int32_t r = y - f->wy;
    if (r < 0 || r >= f->wh) return false;
    int32_t edge = r < f->wh - 1 - r ? r : f->wh - 1 - r;
    int32_t in = edge < f->radius ? f->inset[edge] : 0;
    *a = f->wx + in;
    *b = f->wx + f->ww - in;
    *sy = f->step_y == 1 << 16 ? y : (int32_t)(((int64_t)r * f->step_y) >> 16);
    return *a < *b;
}

COMPOSE_ATTR static void compose_window_row(const deck_pres_frame_t *f, uint16_t *d, int32_t y) {
    int32_t a, b, sy;
    if (!f->src[1] || !window_row(f, y, &a, &b, &sy)) return;
    const uint16_t *s = f->src[1] + (size_t)sy * f->w;
    if (f->step_x == 1 << 16 && f->alpha1 == 255) {
        memcpy(d + a, s + a, (size_t)(b - a) * 2u);
        return;
    }
    uint32_t sx = f->step_x == 1 << 16 ? (uint32_t)a << 16 : (uint32_t)(a - f->wx) * (uint32_t)f->step_x;
    if (f->alpha1 == 255) {
        for (int32_t x = a; x < b; x++, sx += (uint32_t)f->step_x) d[x] = s[sx >> 16];
    } else {
        uint32_t al = ((uint32_t)f->alpha1 * 32u + 127u) / 255u;
        uint32_t last = UINT32_MAX;  // most neighbours are alike: no need to blend the same two colours again
        uint16_t out = 0;
        for (int32_t x = a; x < b; x++, sx += (uint32_t)f->step_x) {
            uint32_t both = (uint32_t)d[x] << 16 | s[sx >> 16];
            if (both != last || both == UINT32_MAX) last = both, out = blend565(d[x], (uint16_t)both, al, f->native);
            d[x] = out;
        }
    }
}

static inline __attribute__((always_inline)) void darken(uint16_t *d, const uint16_t *s, int32_t n, uint32_t dim, bool native) {
    uint16_t last = 0, out = 0;  // black stays black
    for (int32_t x = 0; x < n; x++) {
        if (s[x] != last) last = s[x], out = blend565(last, 0, dim, native);
        d[x] = out;
    }
}

// The old page behind the window, darker the larger the window is; what the window hides anyway is left out.
COMPOSE_ATTR static void old_page_row(const deck_pres_frame_t *f, uint16_t *d, int32_t y) {
    const uint16_t *s = f->src[0] + (size_t)y * f->w;
    if (!f->dim) {
        memcpy(d, s, (size_t)f->w * 2u);
        return;
    }
    int32_t a = f->w, b = f->w, sy;
    if (!f->src[1] || f->alpha1 != 255 || !window_row(f, y, &a, &b, &sy)) a = b = f->w;
    darken(d, s, a, f->dim, f->native);
    darken(d + b, s + b, f->w - b, f->dim, f->native);
}

COMPOSE_ATTR void deck_pres_compose(const deck_pres_frame_t *f, uint16_t *dst, int32_t y0, int32_t rows) {
    int32_t w = f->w, h = f->h;
    for (int32_t r = 0; r < rows; r++) {
        int32_t y = y0 + r;
        uint16_t *d = dst + (size_t)r * w;
        if (f->window) {  // the old page stays where it is
            if (f->src[0]) old_page_row(f, d, y);
            else for (int32_t x = 0; x < w; x++) d[x] = f->bg;
            compose_window_row(f, d, y);
            continue;
        }
        // Background only where no opaque picture comes: [ca, cb) is covered without a gap.
        int32_t ca = 0, cb = 0;
        for (int l = 0; l < 2; l++) {
            if (!f->src[l] || (l == 1 && f->alpha1 != 255)) continue;
            int32_t sy = y - f->ty[l];
            if (sy < 0 || sy >= h) continue;
            int32_t a = clampi(f->tx[l], 0, w), b = clampi(w + f->tx[l], 0, w);
            if (a >= b) continue;
            if (ca == cb) {
                ca = a, cb = b;
            } else if (a <= cb && b >= ca) {
                ca = a < ca ? a : ca, cb = b > cb ? b : cb;
            }
        }
        for (int32_t x = 0; x < ca; x++) d[x] = f->bg;
        for (int32_t x = cb; x < w; x++) d[x] = f->bg;
        for (int l = 0; l < 2; l++) {
            if (!f->src[l]) continue;
            int32_t sy = y - f->ty[l];
            if (sy < 0 || sy >= h) continue;
            int32_t xa = f->tx[l] > 0 ? f->tx[l] : 0;
            int32_t xb = f->tx[l] < 0 ? w + f->tx[l] : w;
            if (xb > w) xb = w;
            if (xa >= xb) continue;
            const uint16_t *s = f->src[l] + (size_t)sy * w + (xa - f->tx[l]);
            if (l == 1 && f->alpha1 != 255) {
                uint32_t a = ((uint32_t)f->alpha1 * 32u + 127u) / 255u;
                for (int32_t x = xa; x < xb; x++, s++) d[x] = blend565(d[x], *s, a, f->native);
            } else {
                memcpy(d + xa, s, (size_t)(xb - xa) * 2u);
            }
        }
    }
}

COMPOSE_ATTR int deck_pres_pieces(const deck_pres_frame_t *f, int32_t y, deck_pres_piece_t out[DECK_PRES_PIECES]) {
    int32_t w = f->w, a[2] = {w, w}, b[2] = {w, w};  // [a, b) = where the picture shows in this row
    const uint16_t *row[2] = {0, 0};
    if (f->window) {
        int32_t sy, wa, wb;
        if (f->src[0]) a[0] = 0, row[0] = f->src[0] + (size_t)y * w;
        if (f->src[1] && window_row(f, y, &wa, &wb, &sy)) a[1] = wa, b[1] = wb, row[1] = f->src[1] + (size_t)sy * w;
    } else
    for (int l = 0; l < 2; l++) {
        int32_t sy = y - f->ty[l], tx = f->tx[l];
        if (!f->src[l] || sy < 0 || sy >= f->h || tx >= w || tx <= -w) continue;
        a[l] = tx > 0 ? tx : 0;
        b[l] = tx < 0 ? w + tx : w;
        row[l] = f->src[l] + (size_t)sy * w - tx;
    }
    int n = 0;
    for (int32_t x = 0; x < w && n < DECK_PRES_PIECES; n++) {
        int32_t end;
        int l = -1;
        if (x >= a[1] && x < b[1]) {  // the new page lies on top
            l = 1;
            end = b[1];
        } else {
            end = x < a[1] ? a[1] : w;
            if (x >= a[0] && x < b[0]) {
                l = 0;
                if (b[0] < end) end = b[0];
            } else if (x < a[0] && a[0] < end) {
                end = a[0];
            }
        }
        out[n].src = l < 0 ? 0 : row[l] + x;
        out[n].px = end - x;
        x = end;
    }
    return n;
}
