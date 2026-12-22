#include "deck_present.h"

#include <string.h>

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

// 5-6-5 blend of two pixels in panel byte order: a in 0..32 is the weight of b.
static inline uint16_t blend565(uint16_t pa, uint16_t pb, uint32_t a) {
    uint32_t ca = (uint16_t)((pa >> 8) | (pa << 8)), cb = (uint16_t)((pb >> 8) | (pb << 8));
    ca = (ca | ca << 16) & 0x07E0F81Fu;
    cb = (cb | cb << 16) & 0x07E0F81Fu;
    uint32_t r = (ca * (32 - a) + cb * a) >> 5;
    r &= 0x07E0F81Fu;
    uint16_t out = (uint16_t)(r | r >> 16);
    return (uint16_t)((out >> 8) | (out << 8));
}

// The RGB boards call this from the panel's interrupt, which must not wait for code to come from flash.
#ifdef ESP_PLATFORM
#include <esp_attr.h>
#define COMPOSE_ATTR IRAM_ATTR
#else
#define COMPOSE_ATTR
#endif

COMPOSE_ATTR void deck_pres_compose(const deck_pres_frame_t *f, uint16_t *dst, int32_t y0, int32_t rows) {
    int32_t w = f->w, h = f->h;
    for (int32_t r = 0; r < rows; r++) {
        int32_t y = y0 + r;
        uint16_t *d = dst + (size_t)r * w;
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
                for (int32_t x = xa; x < xb; x++, s++) d[x] = blend565(d[x], *s, a);
            } else {
                memcpy(d + xa, s, (size_t)(xb - xa) * 2u);
            }
        }
    }
}

COMPOSE_ATTR int deck_pres_pieces(const deck_pres_frame_t *f, int32_t y, deck_pres_piece_t out[DECK_PRES_PIECES]) {
    int32_t w = f->w, a[2] = {w, w}, b[2] = {w, w};  // [a, b) = where the picture shows in this row
    const uint16_t *row[2] = {0, 0};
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
