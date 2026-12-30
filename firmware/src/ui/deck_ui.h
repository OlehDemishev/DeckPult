// Deck UI: draws the deck core's current page with LVGL and turns touches into presses. Plain LVGL, no Arduino: the
// simulator compiles this same file.
//
// Page modes: GRID (cols x rows, tiles of 1 or 2 cells per axis), RING (round screens; more tiles than fit are split
// into ring pages, a tap on the centre shows the next one), CAROUSEL (one tile per view, swipe sideways) and
// SINGLE_WIDGET (the first tile fills the screen). PAGE_MODE_UNSPECIFIED picks one by screen class (docs/BOARDS.md).
// Settings: brightness and sleep_after_s (screen off; the first touch only wakes it and is not passed on).
// Status icons, the pairing code and the "no computer" hint are link_ui.c's; deck_ui_build() initialises it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck/deck_core.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t width;
    int32_t height;
    bool round;
    deck_screen_class_t screen_class;
    bool usb_hid;          // board can act as a USB keyboard (capabilities.usb_hid)
    const char *app_name;  // from i18n/en.json "app.name"
} deck_ui_config_t;

// Backlight 0..100 %. The UI calls it when brightness changes and on sleep / wake.
typedef void (*deck_ui_backlight_cb)(uint8_t percent);

// Builds the UI for `deck` on `screen`. Call once; the deck's `changed` sink must forward to deck_ui_changed().
void deck_ui_build(lv_obj_t *screen, const deck_ui_config_t *cfg, deck_t *deck, deck_ui_backlight_cb backlight);
void deck_ui_changed(deck_change_t what, const char *key_id);
// Optional page presenter of the display driver (ui/deck_presenter.h); NULL (the default) = LVGL overlay animations.
// Call before deck_ui_build().
struct deck_presenter_ops;
void deck_ui_set_presenter(const struct deck_presenter_ops *ops);

// For scripted taps (simulator): centre of the tile `key_id` on screen, if it is shown.
bool deck_ui_tile_center(const char *key_id, int32_t *x, int32_t *y);
// The same for the side strips: "volume", "mute", "top" (home or play/pause), "middle" (lock or next), "theme" (dark or light), "off".
bool deck_ui_side_center(const char *name, int32_t *x, int32_t *y);
// The panel that lies over the page: "weather", "pages", "question" or "". And the button of `page_id` on the pages panel.
const char *deck_ui_panel(void);
bool deck_ui_panel_center(const char *page_id, int32_t *x, int32_t *y);
// A key of the host's question (D-071): "first", "second", "open", "next" or "back". deck_ui_panel() is "question" then.
bool deck_ui_question_center(const char *key, int32_t *x, int32_t *y);
// The computers with an app on this deck (link_manager_hosts). From two on, the status bar names the active one and the
// pages panel has a key for each; a tap calls `choose` with its place in the list. Call on every change.
#define DECK_UI_COMPUTERS 3
void deck_ui_set_computers(const char *const *names, int count, int active);
void deck_ui_on_choose_computer(void (*choose)(int index));
bool deck_ui_computer_center(int index, int32_t *x, int32_t *y);  // its key on the pages panel
bool deck_ui_sleeping(void);
// Turns a sleeping screen on (pairing code). No-op when awake, apart from restarting the sleep countdown.
void deck_ui_wake(void);

// ---- Geometry of what is shown, for the simulator's --geometry (tests/ui-geometry, the editor's preview tests).
// Screen coordinates; a carousel's cards as laid out before any swipe.
typedef struct {
    int32_t x, y, w, h;
} deck_ui_rect_t;

typedef struct {
    deck_ui_rect_t rect;
    bool circle;                // ring tiles and the single widget on a round screen
    bool icon, label;           // which parts are visible (value text and progress are live values only)
    deck_ui_rect_t icon_rect;   // valid if icon
    deck_ui_rect_t label_rect;  // valid if label
    uint8_t label_lines;        // 1 or 2
} deck_ui_tile_geometry_t;

// Tile `index` of the current page; false if it is not shown (outside the grid, on another ring page).
bool deck_ui_tile_geometry(uint16_t index, deck_ui_tile_geometry_t *out);
// Ring mode: number of ring pages, and showing one of them (rebuilds now). 1 in other modes.
uint16_t deck_ui_ring_pages(void);
void deck_ui_show_ring_page(uint16_t ring_page);
// The status bar (page name left, link icons right); false if the page has none (round screens).
bool deck_ui_status_bar(deck_ui_rect_t *bar, deck_ui_rect_t *title, deck_ui_rect_t *icons);
// Ring mode: the centre area (page name, link icons, ring page dots).
bool deck_ui_ring_centre(deck_ui_rect_t *centre);

// Built-in icon ids ("sym:play", ...) -> LVGL symbol, or NULL. Uploaded icons ("i-...") come from the deck's store.
const char *deck_ui_symbol(const char *icon_id);

#ifdef __cplusplus
}
#endif
