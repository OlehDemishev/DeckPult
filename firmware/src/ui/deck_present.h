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

typedef enum { DECK_PRES_SLIDE, DECK_PRES_ZOOM, DECK_PRES_FADE } deck_pres_mode_t;

// What to show. Offsets are in the LOGICAL (turned) screen: `horiz` = the axis of the drag, `off` = signed finger
// offset along it, `dim` = logical size along it.
typedef struct {
    deck_pres_mode_t mode;
    bool horiz;
    int32_t off;
    bool has_new;  // false: rubber band (the old picture moves with resistance, background shows)
    int turns;     // 0..3 = lv_display_rotation_t
} deck_pres_view_t;

typedef struct {
    int32_t w, h;              // panel size
    const uint16_t *src[2];    // pictures; src[1] is drawn above src[0]; NULL = absent
    int32_t tx[2], ty[2];      // where each picture's top left lies on the panel
    uint8_t alpha1;            // opacity of src[1] (255 = opaque)
    uint16_t bg;               // background, already in panel byte order
} deck_pres_frame_t;

// Fills tx/ty/alpha1 (and src[] from old_pic/new_pic) for `view`. `w`,`h` = panel size.
void deck_pres_layout(deck_pres_frame_t *f, const deck_pres_view_t *view, int32_t w, int32_t h, const uint16_t *old_pic,
                      const uint16_t *new_pic, uint16_t bg);
// Translation of a logical vector to the panel (rotation only).
void deck_pres_turn_vec(int turns, int32_t tx, int32_t ty, int32_t *px, int32_t *py);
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
