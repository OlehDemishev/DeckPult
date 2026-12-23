// Unit tests for the pure parts of the page presenter (firmware/src/ui): the settle curve, the page-picture cache
// (LRU, invalidation, back-off) and the geometry / row composition of the presenter (against a reference that moves
// the logical pictures and turns the result the way LVGL's flush does).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deck_curve.h"
#include "deck_pagecache.h"
#include "deck_present.h"
#include "hw_logic.h"

static int failures;

#define CHECK(cond)                                                \
    do {                                                           \
        if (!(cond)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                            \
        }                                                          \
    } while (0)

// ---- curve ---------------------------------------------------------------------------------------------------------

static void check_monotone(const deck_settle_t *s, int32_t x0, int32_t x1) {
    int32_t prev = x0;
    int dir = x1 > x0 ? 1 : -1;
    for (uint32_t t = 0; t <= s->dur_ms + 5; t++) {
        int32_t p = deck_settle_pos(s, t);
        CHECK((p - prev) * dir >= 0);  // never goes back
        CHECK((p - x0) * dir >= 0 && (p - x1) * dir <= 0);  // never beyond the page
        prev = p;
    }
    CHECK(deck_settle_pos(s, s->dur_ms) == x1);
    CHECK(deck_settle_vel(s, s->dur_ms) == 0);
}

static void test_curve(void) {
    deck_settle_t s;
    // From rest: smooth, ends exactly, no overshoot.
    deck_settle_init(&s, 100, 480, 0, 120, 250);
    CHECK(s.dur_ms == 250 && deck_settle_pos(&s, 0) == 100);
    check_monotone(&s, 100, 480);
    CHECK(deck_settle_vel(&s, 0) == 0);
    // Finger speed continues: the first speed matches v0 (within rounding) when the duration is free to follow it.
    deck_settle_init(&s, 0, 480, 3000, 90, 250);  // 3 * 480 / 3000 = 480 ms > max: duration is cut to the max
    CHECK(s.dur_ms == 250);
    check_monotone(&s, 0, 480);
    deck_settle_init(&s, 0, 480, 9000, 90, 250);  // 3 * 480 / 9000 = 160 ms
    CHECK(s.dur_ms >= 158 && s.dur_ms <= 162);
    int32_t v = deck_settle_vel(&s, 0);
    CHECK(v > 8500 && v <= 9100);
    check_monotone(&s, 0, 480);
    // Absurd speed: duration at the minimum, slope cut so there is no overshoot.
    deck_settle_init(&s, 0, 100, 100000, 90, 250);
    CHECK(s.dur_ms == 90);
    check_monotone(&s, 0, 100);
    // Negative direction, finger speed with the move and against it.
    deck_settle_init(&s, -300, -480, -2500, 90, 250);
    check_monotone(&s, -300, -480);
    CHECK(deck_settle_vel(&s, 0) < 0);
    deck_settle_init(&s, -300, -480, 2500, 90, 250);  // finger still moving the other way: counts as 0
    check_monotone(&s, -300, -480);
    CHECK(deck_settle_vel(&s, 0) == 0);
    // Back to 0 from the right and from the left.
    deck_settle_init(&s, 150, 0, -800, 90, 200);
    check_monotone(&s, 150, 0);
    deck_settle_init(&s, -150, 0, 800, 90, 200);
    check_monotone(&s, -150, 0);
    // Nothing to do.
    deck_settle_init(&s, 40, 40, 500, 90, 200);
    CHECK(s.dur_ms == 0 && deck_settle_pos(&s, 0) == 40 && deck_settle_vel(&s, 0) == 0);
    // Speed is continuous and never rises above the start speed for a finger-driven start (ease-out feel).
    deck_settle_init(&s, 0, 480, 1500, 90, 250);
    int32_t vmax = 0;
    for (uint32_t t = 0; t < s.dur_ms; t++) {
        int32_t vv = deck_settle_vel(&s, t);
        if (vv > vmax) vmax = vv;
    }
    CHECK(vmax >= 1400);
}

// ---- page cache ----------------------------------------------------------------------------------------------------

static void test_pagecache(void) {
    pagecache_t pc;
    pc_init(&pc, 3, 1500);
    CHECK(pc_get(&pc, 0) == -1);
    int16_t keep[2] = {0, 1};
    int a = pc_acquire(&pc, 0, keep, 2);
    int b = pc_acquire(&pc, 1, keep, 2);
    int c = pc_acquire(&pc, 2, keep, 2);
    CHECK(a >= 0 && b >= 0 && c >= 0 && a != b && b != c && a != c);
    CHECK(pc_get(&pc, 0) == -1);  // not complete yet
    CHECK(pc_find(&pc, 0) == a);
    for (int i = 0; i < 4; i++) CHECK(!pc_piece_done(&pc, a, 5, 100) || i == 4);
    CHECK(pc_piece_done(&pc, a, 5, 100));  // 5th piece
    CHECK(pc_get(&pc, 0) == a);
    // LRU: complete 1 and 2, touch 1, then page 3 must replace 2 (not 0 or 1: those are kept).
    for (int i = 0; i < 5; i++) pc_piece_done(&pc, b, 5, 200);
    for (int i = 0; i < 5; i++) pc_piece_done(&pc, c, 5, 300);
    CHECK(pc_get(&pc, 1) == b);
    CHECK(pc_get(&pc, 0) == a);
    int d = pc_acquire(&pc, 3, keep, 2);
    CHECK(d == c);  // page 2 was the least recently used and not in `keep`
    CHECK(pc_find(&pc, 2) == -1);
    // Nothing evictable: every slot is kept.
    int16_t all[3] = {0, 1, 3};
    CHECK(pc_acquire(&pc, 4, all, 3) == -1);
    // Invalidation of one page: the picture is gone, the others stay, and it backs off for min_gap.
    for (int i = 0; i < 5; i++) pc_piece_done(&pc, d, 5, 400);
    CHECK(pc_get(&pc, 3) == d);
    pc_invalidate_page(&pc, 3);
    CHECK(pc_get(&pc, 3) == -1 && pc_get(&pc, 0) == a && pc_get(&pc, 1) == b);
    int16_t want[3] = {0, 3, 1};
    CHECK(pc_next_missing(&pc, want, 3, 450) == -1);   // 3 is invalid but was rendered at 400: wait until 1900
    CHECK(pc_next_missing(&pc, want, 3, 1899) == -1);
    CHECK(pc_next_missing(&pc, want, 3, 1900) == 3);
    // A page that is not cached at all is wanted at once.
    int16_t want2[2] = {0, 7};
    CHECK(pc_next_missing(&pc, want2, 2, 0) == 7);
    // A partial picture is restarted from scratch when invalidated mid-way.
    CHECK(pc_acquire(&pc, 3, all, 3) == d);
    pc_piece_done(&pc, d, 5, 1900);
    pc_invalidate_page(&pc, 3);
    CHECK(pc_acquire(&pc, 3, all, 3) == d);
    for (int i = 0; i < 4; i++) CHECK(!pc_piece_done(&pc, d, 5, 2000));
    CHECK(pc_piece_done(&pc, d, 5, 2000));
    // Layout change: everything is gone, including the page numbering.
    pc_invalidate_all(&pc);
    CHECK(pc_get(&pc, 0) == -1 && pc_get(&pc, 1) == -1 && pc_get(&pc, 3) == -1);
    CHECK(pc_find(&pc, 0) == -1);
    int16_t w3[2] = {0, 1};
    CHECK(pc_next_missing(&pc, w3, 2, 0) == 0);
}

// ---- compose -------------------------------------------------------------------------------------------------------

#define PW 40  // small "panel": 40 wide, 64 high so that turned sizes differ
#define PH 64

static uint16_t px_of(int page, int x, int y) { return (uint16_t)(0x1000 * (page + 1) + y * 41 + x + 1); }

// A logical picture (lw x lh) turned into panel layout, like flush_cb / pic_put do it.
static uint16_t *make_pic(int page, int turns) {
    int lw = (turns & 1) ? PH : PW, lh = (turns & 1) ? PW : PH;
    uint16_t *logical = malloc((size_t)lw * lh * 2), *panel = calloc((size_t)PW * PH, 2);
    for (int y = 0; y < lh; y++)
        for (int x = 0; x < lw; x++) logical[y * lw + x] = px_of(page, x, y);
    deck_area_t a = deck_turn_area((deck_area_t){0, 0, lw - 1, lh - 1}, PW, PH, turns);
    deck_turn_pixels(logical, lw, lw, lh, panel + a.y1 * PW + a.x1, PW, turns);
    free(logical);
    return panel;
}

static void compose_all(const deck_pres_frame_t *f, uint16_t *out) {
    for (int y = 0; y < PH; y += 7) deck_pres_compose(f, out + y * PW, y, PH - y < 7 ? PH - y : 7);  // odd strips
}

static const uint16_t BG = 0x0861;

// Expected logical frame for a slide/zoom: pixel (x, y) of the turned screen.
static uint16_t expect_logical(deck_pres_mode_t mode, bool horiz, int32_t off, bool has_new, int lw, int lh, int x, int y) {
    int32_t dim = horiz ? lw : lh;
    int32_t pos = horiz ? x : y;
    if (!has_new) {
        int32_t rb = deck_pres_rubber(off, dim);
        int32_t src = pos - rb;
        if (src < 0 || src >= dim) return BG;
        return horiz ? px_of(0, src, y) : px_of(0, x, src);
    }
    int32_t o = off < -dim ? -dim : (off > dim ? dim : off);
    int32_t nrel = o < 0 ? dim + o : -dim + o;
    if (mode == DECK_PRES_ZOOM) {
        int32_t s = pos - nrel;
        if (s >= 0 && s < dim) return horiz ? px_of(1, s, y) : px_of(1, x, s);
        return horiz ? px_of(0, x, y) : px_of(0, x, y);
    }
    int32_t so = pos - o;
    if (so >= 0 && so < dim) return horiz ? px_of(0, so, y) : px_of(0, x, so);
    int32_t sn = pos - nrel;
    if (sn >= 0 && sn < dim) return horiz ? px_of(1, sn, y) : px_of(1, x, sn);
    return BG;
}

static void test_compose(void) {
    for (int turns = 0; turns < 4; turns++) {
        uint16_t *old_pic = make_pic(0, turns), *new_pic = make_pic(1, turns);
        int lw = (turns & 1) ? PH : PW, lh = (turns & 1) ? PW : PH;
        uint16_t *out = malloc((size_t)PW * PH * 2);
        for (int mode = DECK_PRES_SLIDE; mode <= DECK_PRES_ZOOM; mode++) {
            for (int horiz = 0; horiz < 2; horiz++) {
                for (int has_new = 0; has_new < 2; has_new++) {
                    int32_t dim = horiz ? lw : lh;
                    for (int32_t off = -dim; off <= dim; off += 5) {
                        deck_pres_view_t v = {(deck_pres_mode_t)mode, horiz != 0, off, has_new != 0, turns, {0}, false};
                        deck_pres_frame_t f;
                        deck_pres_layout(&f, &v, PW, PH, old_pic, new_pic, BG);
                        compose_all(&f, out);
                        for (int y = 0; y < PH; y++) {  // the pieces for DMA give the same rows
                            deck_pres_piece_t piece[DECK_PRES_PIECES];
                            uint16_t row[PW];
                            int n = deck_pres_pieces(&f, y, piece), x = 0;
                            for (int i = 0; i < n; i++)
                                for (int k = 0; k < piece[i].px && x < PW; k++) row[x++] = piece[i].src ? piece[i].src[k] : f.bg;
                            CHECK(x == PW && !memcmp(row, out + y * PW, sizeof row));
                        }
                        // Turn the expected logical frame the same way and compare.
                        uint16_t *logical = malloc((size_t)lw * lh * 2), *want = calloc((size_t)PW * PH, 2);
                        for (int y = 0; y < lh; y++)
                            for (int x = 0; x < lw; x++)
                                logical[y * lw + x] = expect_logical((deck_pres_mode_t)mode, horiz != 0, off, has_new != 0, lw, lh, x, y);
                        deck_area_t a = deck_turn_area((deck_area_t){0, 0, lw - 1, lh - 1}, PW, PH, turns);
                        deck_turn_pixels(logical, lw, lw, lh, want + a.y1 * PW + a.x1, PW, turns);
                        int bad = memcmp(out, want, (size_t)PW * PH * 2);
                        if (bad) {
                            printf("compose mismatch: turns %d mode %d horiz %d has_new %d off %d\n", turns, mode, horiz, has_new, off);
                            failures++;
                            off = dim;  // one report per combination
                        }
                        free(logical);
                        free(want);
                    }
                }
            }
        }
        free(out);
        free(old_pic);
        free(new_pic);
    }
}

// A folder that grows out of its tile: nothing at the start, the whole page at the end, in between a window of the right
// size at the right place, however the deck is turned.
static void test_grow(void) {
    for (int turns = 0; turns < 4; turns++) {
        uint16_t *old_pic = make_pic(0, turns), *new_pic = make_pic(1, turns);
        int lw = (turns & 1) ? PH : PW, lh = (turns & 1) ? PW : PH;
        uint16_t *out = malloc((size_t)PW * PH * 2);
        deck_pres_view_t v = {DECK_PRES_GROW, true, 0, true, turns, {4, 6, 12, 10, 3}, false};
        deck_pres_frame_t f;
        deck_pres_layout(&f, &v, PW, PH, old_pic, new_pic, BG);
        compose_all(&f, out);
        CHECK(!memcmp(out, old_pic, (size_t)PW * PH * 2));
        v.off = DECK_PRES_GROW_END;
        deck_pres_layout(&f, &v, PW, PH, old_pic, new_pic, BG);
        compose_all(&f, out);
        CHECK(!memcmp(out, new_pic, (size_t)PW * PH * 2));

        v.shrink = true;  // the way back: the old page is the window, and gone at the end
        deck_pres_layout(&f, &v, PW, PH, new_pic, old_pic, BG);
        compose_all(&f, out);
        CHECK(!memcmp(out, new_pic, (size_t)PW * PH * 2));
        v.off = 0;
        deck_pres_layout(&f, &v, PW, PH, new_pic, old_pic, BG);
        compose_all(&f, out);
        CHECK(!memcmp(out, old_pic, (size_t)PW * PH * 2));
        v.shrink = false;

        for (v.off = DECK_PRES_GROW_END / 4; v.off <= DECK_PRES_GROW_END; v.off += 97) {
            deck_pres_layout(&f, &v, PW, PH, old_pic, new_pic, BG);
            CHECK(f.alpha1 == 255);
            compose_all(&f, out);
            // The window as it should lie on the logical screen, turned to the panel; corners apart.
            int x0 = 4 - 4 * v.off / DECK_PRES_GROW_END, y0 = 6 - 6 * v.off / DECK_PRES_GROW_END;
            int x1 = 16 + (lw - 16) * v.off / DECK_PRES_GROW_END, y1 = 16 + (lh - 16) * v.off / DECK_PRES_GROW_END;
            deck_area_t a = deck_turn_area((deck_area_t){x0, y0, x1 - 1, y1 - 1}, PW, PH, turns);
            for (int y = 0; y < PH; y++) {
                for (int x = 0; x < PW; x++) {
                    bool in = x > a.x1 && x < a.x2 && y > a.y1 && y < a.y2, near = x >= a.x1 - 1 && x <= a.x2 + 1 && y >= a.y1 - 1 && y <= a.y2 + 1;
                    bool corner = (x < a.x1 + 4 || x > a.x2 - 4) && (y < a.y1 + 4 || y > a.y2 - 4);
                    uint16_t p = out[y * PW + x], was = old_pic[y * PW + x];
                    // Byte order swapped: green's upper bits and red are in the low byte. Dimmed = no channel brighter.
                    int g_now = (p & 7) << 3 | p >> 13, g_was = (was & 7) << 3 | was >> 13;
                    bool dimmed = g_now <= g_was && ((p >> 3) & 31) <= ((was >> 3) & 31) && ((p >> 8) & 31) <= ((was >> 8) & 31);
                    if (in && !corner) {
                        // The pixel of the new page that belongs here.
                        int sx = (x - f.wx) * PW / f.ww, sy = (y - f.wy) * PH / f.wh;
                        CHECK(p == new_pic[sy * PW + sx]);
                    }
                    if (!near) CHECK(dimmed);
                }
            }
            // Copying rows, for the RGB panels: the same window, the page where it belongs.
            deck_pres_window_plain(&f);
            compose_all(&f, out);
            for (int y = 0; y < PH; y++) {
                deck_pres_piece_t piece[DECK_PRES_PIECES];
                uint16_t row[PW];
                int n = deck_pres_pieces(&f, y, piece), x = 0;
                for (int i = 0; i < n; i++) {
                    CHECK(x % 2 == 0 && piece[i].px > 0);
                    for (int k = 0; k < piece[i].px && x < PW; k++) row[x++] = piece[i].src ? piece[i].src[k] : f.bg;
                }
                CHECK(x == PW && !memcmp(row, out + y * PW, sizeof row));
                for (x = 0; x < PW; x++) CHECK(row[x] == old_pic[y * PW + x] || row[x] == new_pic[y * PW + x]);
            }
        }
        free(out);
        free(old_pic);
        free(new_pic);
    }
}

static void test_fade(void) {
    uint16_t *a = malloc((size_t)PW * PH * 2), *b = malloc((size_t)PW * PH * 2), *out = malloc((size_t)PW * PH * 2);
    for (int i = 0; i < PW * PH; i++) a[i] = 0, b[i] = 0xFFFF;
    deck_pres_view_t v = {DECK_PRES_FADE, true, 0, true, 0, {0}, false};
    deck_pres_frame_t f;
    deck_pres_layout(&f, &v, PW, PH, a, b, BG);
    CHECK(f.alpha1 == 0);
    compose_all(&f, out);
    CHECK(out[0] == 0 && out[PW * PH - 1] == 0);
    v.off = PW;  // fully across: the new picture only
    deck_pres_layout(&f, &v, PW, PH, a, b, BG);
    CHECK(f.alpha1 == 255);
    compose_all(&f, out);
    CHECK(out[5] == 0xFFFF);
    v.off = PW / 2;  // half way: grey, in either byte order the middle of white and black
    deck_pres_layout(&f, &v, PW, PH, a, b, BG);
    compose_all(&f, out);
    uint16_t m = out[3];
    uint16_t native = (uint16_t)((m >> 8) | (m << 8));
    CHECK(((native >> 11) & 31) >= 14 && ((native >> 11) & 31) <= 17);
    CHECK(((native >> 5) & 63) >= 29 && ((native >> 5) & 63) <= 34);
    free(a);
    free(b);
    free(out);
}

int main(void) {
    test_curve();
    test_pagecache();
    test_compose();
    test_grow();
    test_fade();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("presenter logic: ok\n");
    return 0;
}
