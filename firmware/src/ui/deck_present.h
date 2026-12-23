// Geometry and row composition of the page presenter (pure C, no LVGL, no ESP-IDF).
//
// Page pictures are stored in PANEL orientation (physical width x height, row-major RGB565, bytes already swapped for the
// panel). A slide, zoom or fade is then one translation per picture (plus an opacity), however the deck is turned.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// GROW: the new picture (with `shrink`, the old one) lies over the other one in a window that grows from `from` (off = 0) to the whole screen
// (off = DECK_PRES_GROW_END) and shrinks back; `horiz` does not matter.
typedef enum { DECK_PRES_SLIDE, DECK_PRES_ZOOM, DECK_PRES_FADE, DECK_PRES_GROW } deck_pres_mode_t;
#define DECK_PRES_GROW_END 4096
#define DECK_PRES_RADIUS_MAX 80

typedef struct {
    int32_t x, y, w, h, radius;  // a tile on the logical screen
} deck_pres_from_t;

// What to show. Offsets are in the LOGICAL (turned) screen: `horiz` = the axis of the drag, `off` = signed finger
// offset along it, `dim` = logical size along it.
typedef struct {
    deck_pres_mode_t mode;
    bool horiz;
    int32_t off;
    bool has_new;  // false: rubber band (the old picture moves with resistance, background shows)
    int turns;     // 0..3 = lv_display_rotation_t
    deck_pres_from_t from;  // GROW only
    bool shrink;            // GROW only: the old page is the one in the window, on its way back into the tile
} deck_pres_view_t;

typedef struct {
    int32_t w, h;              // panel size
    const uint16_t *src[2];    // pictures; src[1] is drawn above src[0]; NULL = absent
    int32_t tx[2], ty[2];      // where each picture's top left lies on the panel
    uint8_t alpha1;            // opacity of src[1] (255 = opaque)
    uint16_t bg;               // background, already in panel byte order
    bool native;               // the pixels are not swapped (matters for blending only)
    // window: src[1] shows only in this part of the panel, squeezed into it (step = source pixels per pixel, 16.16)
    bool window;
    int32_t wx, wy, ww, wh, step_x, step_y;
    uint8_t dim;     // how dark the old page has become: 0 = as it is, 32 = black
    int32_t radius;
    uint8_t inset[DECK_PRES_RADIUS_MAX];  // how much the round corner takes off the row, from the top or bottom edge
} deck_pres_frame_t;

// Fills tx/ty/alpha1 (and src[] from old_pic/new_pic) for `view`. `w`,`h` = panel size.
void deck_pres_layout(deck_pres_frame_t *f, const deck_pres_view_t *view, int32_t w, int32_t h, const uint16_t *old_pic,
                      const uint16_t *new_pic, uint16_t bg);
// Translation of a logical vector to the panel (rotation only).
void deck_pres_turn_vec(int turns, int32_t tx, int32_t ty, int32_t *px, int32_t *py);
// The window without squeezing: it uncovers the picture where it lies. For panels that can only copy rows.
void deck_pres_window_plain(deck_pres_frame_t *f);
// Writes panel rows [y0, y0 + rows) of the composed frame into `dst` (rows * w pixels, packed).
void deck_pres_compose(const deck_pres_frame_t *f, uint16_t *dst, int32_t y0, int32_t rows);

// The same row as pieces to copy from left to right, for a copy without the CPU. `src` NULL = background. Pictures are
// taken as opaque. Returns the number of pieces.
typedef struct {
    const uint16_t *src;
    int32_t px;
} deck_pres_piece_t;
#define DECK_PRES_PIECES 5
int deck_pres_pieces(const deck_pres_frame_t *f, int32_t y, deck_pres_piece_t out[DECK_PRES_PIECES]);
// Offset of the rubber band for a drag of `off` over `dim` (resistance, at most dim / 5).
int32_t deck_pres_rubber(int32_t off, int32_t dim);

#ifdef __cplusplus
}
#endif
