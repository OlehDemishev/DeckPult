// Optional page presenter (boards with a PSRAM frame buffer and a TE line): a task of the display driver that shows
// page pictures moving (slide, zoom, fade, rubber band) without LVGL, strip by strip straight from PSRAM into the SPI
// DMA buffers, once per panel refresh. deck_ui.c gets it from the hw layer through deck_ui_set_presenter(); without it
// (simulator, boards without PSRAM) the LVGL overlay path is used.
//
// Ownership: after start() until finish() the presenter owns the panel; LVGL keeps drawing, but only into the frame
// buffer. finish() sends the whole frame buffer, so what LVGL drew meanwhile appears at once. All calls are made by
// the LVGL (loop) task; the presenter task only reads what these calls publish.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck_present.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { DECK_PRES_PHASE_DRAG = 0, DECK_PRES_PHASE_SETTLE = 1, DECK_PRES_PHASE_HOLD = 2 } deck_pres_phase_t;

typedef struct deck_presenter_ops {
    int pic_slots;          // pictures the presenter can keep (>= 3)
    int32_t panel_w, panel_h;
    // True when LVGL has drawn everything it knows about and the frame buffer shows the screen.
    bool (*screen_clean)(void);
    // Stores a piece of a page picture. `pixels` = w x h RGB565 in LVGL's layout (the turned screen, bytes not swapped),
    // `area` where it lies on the turned screen. Modifies `pixels` (byte swap). Not while the slot is being presented.
    void (*pic_put)(int slot, const lv_area_t *area, uint8_t *pixels, int32_t stride_px);
    // Copies piece `piece` of `pieces` of the frame buffer (= the screen as it is shown) into the slot.
    void (*pic_from_screen)(int slot, int piece, int pieces);
    // Takes the panel. `view->off` is the first offset; view->has_new = false until set_view() gives a new picture.
    void (*start)(int old_slot, const deck_pres_view_t *view);
    // Drag: newest view; new_slot = -1 for none.
    void (*set_view)(const deck_pres_view_t *view, int new_slot);
    // From the offset last given to `x1`, starting with speed v0 (px/s along the offset axis), on the presenter's clock.
    void (*settle)(int32_t x1, int32_t v0, uint32_t min_ms, uint32_t max_ms);
    // Makes a running settle end within about 60 ms, continuing from where it is (no jump).
    void (*settle_fast)(void);
    // Starts a new drag from the picture `old_slot` while the presenter still owns the panel (phase HOLD): the first
    // frame is identical to the last one, so a swipe right after a swipe does not wait for LVGL.
    void (*rebase)(int old_slot, const deck_pres_view_t *view);
    // Phase, and the offset the presenter shows now.
    deck_pres_phase_t (*state)(int32_t *off, int32_t *vel);
    // Gives the panel back: sends the frame buffer whole. Safe to call when not started.
    void (*finish)(void);
} deck_presenter_ops_t;

#ifdef __cplusplus
}
#endif
