#include "deck/deck_calendar.h"
#include "deck_ui.h"

#include <src/core/lv_obj_event_private.h>  // lv_hit_test_info_t: public in name only

#include <math.h>
#include <pb_decode.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deck/deck_alloc.h"
#include "deck_curve.h"
#include "deck_pagecache.h"
#include "deck_presenter.h"
#include "deck_strings.h"  // generated from i18n/en.json (scripts/gen_strings.py)
#include "deck_theme.h"
#include "deck_wallpaper.h"
#include "fonts/deck_fonts.h"
#include "hw/log.h"
#include "link_ui.h"
#include "perf/perf.h"

#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

// The colours of the deck's UI are here, in deck_theme.c (dark and light) and in tile_colors() below.
#define COLOR_BG lv_color_hex(deck_theme->bg)
#define COLOR_TILE (deck_theme->tile)
#define COLOR_TEXT (deck_theme->text)
#define COLOR_TEXT_LIGHT 0xFFFFFF  // on a filled tile
#define COLOR_TEXT_DARK 0x000000
#define COLOR_MUTED lv_color_hex(deck_theme->muted)

// Colours of tiles without a colour of their own, by tile index.
static const uint32_t k_accents[] = {0x0A84FF, 0x40C8E0, 0xFF9F0A, 0xFF375F, 0xBF5AF2};
#define ACCENT_COUNT (sizeof(k_accents) / sizeof(k_accents[0]))

// ---- Fonts and sizes per screen class --------------------------------------------------------------------------------
// The firmware compiles one class (board_profile.py defines DECK_UI_ONLY_<CLASS>), so only its fonts are linked; the
// simulator renders every class. Text fonts (deck_font_*) cover DE and UK letters; icon and status fonts (deck_icon_*)
// hold the symbols only.
#if defined(DECK_UI_ONLY_SMALL)
#define UI_SMALL 1
#elif defined(DECK_UI_ONLY_MEDIUM)
#define UI_MEDIUM 1
#elif defined(DECK_UI_ONLY_LARGE)
#define UI_LARGE 1
#else
#define UI_SMALL 1
#define UI_MEDIUM 1
#define UI_LARGE 1
#endif

typedef struct {
    const lv_font_t *icon;    // tile symbols
    const lv_font_t *text;    // tile labels
    const lv_font_t *title;   // page name, value text
    const lv_font_t *number;  // large values made of digits (deck_num_*)
    const lv_font_t *status;  // status bar symbols
    int32_t pad;              // outer margin
    int32_t gap;              // space between tiles
    int32_t bar_h;            // status bar height
    int32_t outline;          // width of the outline around the current page in the overview
} metrics_t;

static metrics_t metrics_for(deck_screen_class_t screen_class) {
    (void)screen_class;
#ifdef UI_LARGE
    if (screen_class == DECK_SCREEN_LARGE)
        return (metrics_t){&deck_icon_56, &deck_font_20, &deck_font_28, &deck_num_80, &deck_icon_22, 20, 16, 56, 4};
#endif
#ifdef UI_MEDIUM
    if (screen_class == DECK_SCREEN_MEDIUM)
        return (metrics_t){&deck_icon_34, &deck_font_13, &deck_font_20, &deck_num_40, &deck_icon_16, 12, 10, 40, 3};
#endif
#ifdef UI_SMALL
    return (metrics_t){&deck_icon_24, &deck_font_16, &deck_font_16, &deck_num_40, &deck_icon_16, 8, 6, 32, 2};
#elif defined(UI_MEDIUM)
    return (metrics_t){&deck_icon_34, &deck_font_13, &deck_font_20, &deck_num_40, &deck_icon_16, 12, 10, 40, 3};
#else
    return (metrics_t){&deck_icon_56, &deck_font_20, &deck_font_28, &deck_num_80, &deck_icon_22, 20, 16, 56, 4};
#endif
}

// ---- Built-in icons ---------------------------------------------------------------------------------------------------

static const struct {
    const char *id;
    const char *symbol;
} k_symbols[] = {
    {"audio", LV_SYMBOL_AUDIO},       {"bell", LV_SYMBOL_BELL},           {"bluetooth", LV_SYMBOL_BLUETOOTH},
    {"call", LV_SYMBOL_CALL},         {"charge", LV_SYMBOL_CHARGE},       {"close", LV_SYMBOL_CLOSE},
    {"copy", LV_SYMBOL_COPY},         {"cut", LV_SYMBOL_CUT},             {"directory", LV_SYMBOL_DIRECTORY},
    {"down", LV_SYMBOL_DOWN},         {"download", LV_SYMBOL_DOWNLOAD},   {"edit", LV_SYMBOL_EDIT},
    {"eject", LV_SYMBOL_EJECT},       {"envelope", LV_SYMBOL_ENVELOPE},   {"eye_close", LV_SYMBOL_EYE_CLOSE},
    {"eye_open", LV_SYMBOL_EYE_OPEN}, {"file", LV_SYMBOL_FILE},           {"gps", LV_SYMBOL_GPS},
    {"home", LV_SYMBOL_HOME},         {"image", LV_SYMBOL_IMAGE},         {"keyboard", LV_SYMBOL_KEYBOARD},
    {"left", LV_SYMBOL_LEFT},         {"list", LV_SYMBOL_LIST},           {"loop", LV_SYMBOL_LOOP},
    {"minus", LV_SYMBOL_MINUS},       {"mute", LV_SYMBOL_MUTE},           {"next", LV_SYMBOL_NEXT},
    {"ok", LV_SYMBOL_OK},             {"paste", LV_SYMBOL_PASTE},         {"pause", LV_SYMBOL_PAUSE},
    {"play", LV_SYMBOL_PLAY},         {"plus", LV_SYMBOL_PLUS},           {"power", LV_SYMBOL_POWER},
    {"prev", LV_SYMBOL_PREV},         {"refresh", LV_SYMBOL_REFRESH},     {"right", LV_SYMBOL_RIGHT},
    {"save", LV_SYMBOL_SAVE},         {"settings", LV_SYMBOL_SETTINGS},   {"shuffle", LV_SYMBOL_SHUFFLE},
    {"stop", LV_SYMBOL_STOP},         {"trash", LV_SYMBOL_TRASH},         {"up", LV_SYMBOL_UP},
    {"upload", LV_SYMBOL_UPLOAD},     {"usb", LV_SYMBOL_USB},             {"video", LV_SYMBOL_VIDEO},
    {"volume_max", LV_SYMBOL_VOLUME_MAX}, {"volume_mid", LV_SYMBOL_VOLUME_MID}, {"warning", LV_SYMBOL_WARNING},
    {"wifi", LV_SYMBOL_WIFI},
    // Not LVGL's (firmware/scripts/gen-fonts.sh): U+F030, U+F0EB, U+F130, U+F131
    {"camera", "\xEF\x80\xB0"},      {"lightbulb", "\xEF\x83\xAB"},
    {"microphone", "\xEF\x84\xB0"},  {"microphone_off", "\xEF\x84\xB1"},
};

const char *deck_ui_symbol(const char *icon_id) {
    if (strncmp(icon_id, "sym:", 4) != 0) return NULL;
    for (size_t i = 0; i < sizeof(k_symbols) / sizeof(k_symbols[0]); i++)
        if (strcmp(icon_id + 4, k_symbols[i].id) == 0) return k_symbols[i].symbol;
    return NULL;
}

// ---- Uploaded icons -------------------------------------------------------------------------------------------------
// An icon file (docs/EDITOR.md) is converted once to RGB565A8 at the size it is shown: LVGL 9.6 draws that format
// straight from memory, while an indexed (I8) image would be decoded to ARGB8888 (4 bytes a pixel) at every draw
// (lv_bin_decoder.c, decode_indexed). Converted images are shared by the tiles of a page and freed when the page
// changes. An icon that is not stored is remembered as missing (no pixels) until DECK_CHANGED_ICON says it arrived.

#if !defined(ESP_PLATFORM) || defined(BOARD_HAS_PSRAM)
#define ICON_CACHE 48  // kept across page switches so swiping never re-reads LittleFS
#else
#define ICON_CACHE 24  // ESP32-C3 (no PSRAM)
#endif
#define ICON_HEADER 12    // DPI1 header bytes

typedef struct {
    char id[24];               // "" = free entry
    uint16_t native_w, native_h;  // 0 = not stored (missing)
    lv_image_dsc_t dsc;        // dsc.data == NULL: size known, no image at this entry
} icon_entry_t;

static icon_entry_t s_icons[ICON_CACHE];
static deck_t *s_icon_deck;

static bool is_uploaded_icon(const char *id) { return strncmp(id, "i-", 2) == 0; }

static void icons_free(void) {
    for (size_t i = 0; i < ICON_CACHE; i++) {
        if (s_icons[i].dsc.data) {
            lv_image_cache_drop(&s_icons[i].dsc);
            free((void *)s_icons[i].dsc.data);
        }
    }
    memset(s_icons, 0, sizeof(s_icons));
}

static void icons_forget(const char *id) {
    for (size_t i = 0; i < ICON_CACHE; i++) {
        if (strcmp(s_icons[i].id, id) != 0) continue;
        if (s_icons[i].dsc.data) return;  // images in use stay (an icon never changes); only "missing" is forgotten
        memset(&s_icons[i], 0, sizeof(s_icons[i]));
    }
}

static size_t icons_used_count(void) {
    size_t n = 0;
    for (size_t i = 0; i < ICON_CACHE; i++)
        if (s_icons[i].id[0]) n++;
    return n;
}

static icon_entry_t *icon_slot(void) {
    for (size_t i = 0; i < ICON_CACHE; i++)
        if (!s_icons[i].id[0]) return &s_icons[i];
    deck_log("ui: too many icons on this page; some are not shown");
    return NULL;
}

// The icon's own size from its header; false if it is not stored (or no entry is free).
static bool icon_native(const char *id, uint16_t *w, uint16_t *h) {
    for (size_t i = 0; i < ICON_CACHE; i++) {
        if (strcmp(s_icons[i].id, id) == 0) {
            *w = s_icons[i].native_w;
            *h = s_icons[i].native_h;
            return *w != 0;
        }
    }
    icon_entry_t *e = icon_slot();
    if (!e) return false;
    snprintf(e->id, sizeof(e->id), "%s", id);
    deckpult_v0_IconRequest req = deckpult_v0_IconRequest_init_zero;
    snprintf(req.icon_id, sizeof(req.icon_id), "%s", id);
    deckpult_v0_Error error;
    uint8_t head[ICON_HEADER];
    size_t n = 0;
    uint32_t total = 0;
    if (deck_read_icon(s_icon_deck, &req, head, sizeof(head), &n, &total, &error) && n == sizeof(head)) {
        e->native_w = (uint16_t)(head[4] | head[5] << 8);
        e->native_h = (uint16_t)(head[6] | head[7] << 8);
    }
    *w = e->native_w;
    *h = e->native_h;
    return *w != 0;
}

// Box filter over the source pixels each target pixel covers (only ever scaling down). Colours are weighted by alpha,
// so transparent pixels do not darken the edges.
static void icon_convert(const uint8_t *file, uint16_t nw, uint16_t nh, uint16_t tw, uint16_t th, uint8_t *out) {
    uint16_t colors = (uint16_t)(file[8] | file[9] << 8);
    const uint8_t *pal = file + ICON_HEADER;  // B, G, R, A
    const uint8_t *idx = pal + 4u * colors;
    uint16_t *rgb = (uint16_t *)out;
    uint8_t *alpha = out + (size_t)tw * th * 2;  // RGB565A8: the colour plane, then the alpha plane
    for (uint16_t ty = 0; ty < th; ty++) {
        uint32_t y0 = (uint32_t)ty * nh / th, y1 = (uint32_t)(ty + 1) * nh / th;
        if (y1 <= y0) y1 = y0 + 1;
        for (uint16_t tx = 0; tx < tw; tx++) {
            uint32_t x0 = (uint32_t)tx * nw / tw, x1 = (uint32_t)(tx + 1) * nw / tw;
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t r = 0, g = 0, b = 0, a = 0, count = 0;
            for (uint32_t y = y0; y < y1; y++) {
                for (uint32_t x = x0; x < x1; x++) {
                    const uint8_t *c = pal + 4u * idx[y * nw + x];
                    b += (uint32_t)c[0] * c[3];
                    g += (uint32_t)c[1] * c[3];
                    r += (uint32_t)c[2] * c[3];
                    a += c[3];
                    count++;
                }
            }
            lv_color_t px = a ? lv_color_make((uint8_t)(r / a), (uint8_t)(g / a), (uint8_t)(b / a)) : lv_color_black();
            rgb[(size_t)ty * tw + tx] = lv_color_to_u16(px);
            alpha[(size_t)ty * tw + tx] = (uint8_t)(a / count);
        }
    }
}

// The icon as an image of at most max_w x max_h (its own size if that fits); NULL if it is not stored, the room is
// too small or memory is short (the tile then shows its label, as while the icon is missing).
static const lv_image_dsc_t *icon_image(const char *id, int32_t max_w, int32_t max_h) {
    uint16_t nw, nh;
    if (max_w < 1 || max_h < 1 || !icon_native(id, &nw, &nh)) return NULL;
    uint16_t tw = nw, th = nh;
    if (tw > max_w || th > max_h) {  // scale down, keeping the aspect ratio
        if ((int64_t)max_w * nh <= (int64_t)max_h * nw) {
            tw = (uint16_t)max_w;
            th = (uint16_t)LV_MAX(1, (int32_t)nh * max_w / nw);
        } else {
            th = (uint16_t)max_h;
            tw = (uint16_t)LV_MAX(1, (int32_t)nw * max_h / nh);
        }
    }
    for (size_t i = 0; i < ICON_CACHE; i++) {
        const icon_entry_t *e = &s_icons[i];
        if (e->dsc.data && strcmp(e->id, id) == 0 && e->dsc.header.w == tw && e->dsc.header.h == th) return &e->dsc;
    }
    icon_entry_t *e = NULL;
    for (size_t i = 0; i < ICON_CACHE && !e; i++)  // the size-only entry of this icon, else a free one
        if (!s_icons[i].dsc.data && strcmp(s_icons[i].id, id) == 0) e = &s_icons[i];
    if (!e && !(e = icon_slot())) return NULL;
    uint8_t *file = NULL, *pixels = NULL;
    size_t len = 0;
    if (!deck_icon_file(s_icon_deck, id, &file, &len)) return NULL;
    if ((uint16_t)(file[4] | file[5] << 8) == nw && (uint16_t)(file[6] | file[7] << 8) == nh)
        pixels = deck_big_alloc((size_t)tw * th * 3);
    if (pixels) icon_convert(file, nw, nh, tw, th, pixels);
    free(file);
    if (!pixels) {
        deck_log("ui: no memory for icon %s (%ux%u); not shown", id, (unsigned)tw, (unsigned)th);
        return NULL;
    }
    snprintf(e->id, sizeof(e->id), "%s", id);
    e->native_w = nw;
    e->native_h = nh;
    memset(&e->dsc, 0, sizeof(e->dsc));
    e->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    e->dsc.header.cf = LV_COLOR_FORMAT_RGB565A8;
    e->dsc.header.w = tw;
    e->dsc.header.h = th;
    e->dsc.header.stride = (uint32_t)tw * 2;  // the alpha plane's stride is half of it (lv_draw_sw_img.c)
    e->dsc.data_size = (uint32_t)tw * th * 3;
    e->dsc.data = pixels;
    return &e->dsc;
}

// ---- State --------------------------------------------------------------------------------------------------------

typedef enum { SHAPE_RECT, SHAPE_CIRCLE } tile_shape_t;

static struct {
    lv_obj_t *screen;
    deck_ui_config_t cfg;
    deck_t *deck;
    deck_ui_backlight_cb backlight;
    metrics_t m;
    lv_obj_t *wallpaper_layer;       // sits at index 0 behind page_root; stays still across page transitions
    char built_wallpaper[DECK_ID_SIZE];
    int32_t built_wp_w, built_wp_h;
    bool has_wallpaper;
    bool fade_anim_active;           // true while an inline fade animation needs restoring on settle
    lv_obj_t *trans_overlay;         // 60 FPS snapshot cross-slide/fade overlay (PSRAM boards)
    lv_obj_t *trans_old_img;
    lv_obj_t *trans_new_img;
    deck_trans_dir_t trans_dir;
    deckpult_v0_PageTransition trans_mode;
    bool trans_committing;           // true when trans_overlay finishes onto the new page (flips s_snap_cur)
    bool suppress_next_anim;         // interactive commit already animates trans_overlay: rebuild silently beneath
    lv_timer_t *snap_timer;          // captures steady page into PSRAM while idle (0 ms cost on next swipe)
    lv_obj_t *page_root;             // everything of the current page; deleted on rebuild
    lv_obj_t *tiles[64];     // tile objects by tile index (NULL = not shown)
    uint16_t ring_page;      // ring mode: which part of an overfull ring is shown
    uint16_t ring_pages;     // ring mode: how many parts there are (1 in other modes)
    lv_obj_t *bar, *bar_title, *bar_icons;  // status bar of the current page (NULL if it has none)
    lv_obj_t *bar_clock;     // the time at its right end (NULL until the host told one)
    int32_t bar_clock_w;     // the room it takes there, the gap before it included
    int32_t clock_base;      // seconds since midnight as the host told them, -1 = never
    uint32_t clock_tick;     // when it told them
    int32_t clock_minute;    // the minute that is drawn
    lv_obj_t *saver;         // the time on the sleeping screen; NULL = the screen is off
    lv_obj_t *link_icons;    // of the current page, in the status bar or in the middle of a ring
    struct {                 // side strips of the current page (NULL = not shown)
        lv_obj_t *track, *fill, *mute, *top, *middle, *theme, *off;
        bool pressed, sliding;  // finger on the volume track; it moved up or down: volume, not a page swipe
        int32_t from, sent;     // volume in percent at touch-down, and the one the computer was last told
        uint32_t sent_ms;
    } side;
    lv_obj_t *ring_centre;   // ring mode: page name, icons and dots in the middle
    bool deferred;           // carousel: horizontal drags scroll the strip; taps fire on short click
    bool swipe_tracking;     // finger is down and being watched for a directional swipe
    bool swipe_fired;        // current touch turned into a drag/swipe (or carousel scroll): suppress tile tap
    bool long_fired;         // tile long-press already sent DOWN + LONG
    bool drag_active;        // interactive 1-to-1 drag is currently following the finger
    bool drag_horiz;         // locked drag axis (true = horizontal, false = vertical)
    bool enc_active;         // touching a virtual encoder tile (drags emit EncoderEvent, tap switches layer)
    bool enc_moved;          // the finger left the spot: no tap any more
    bool enc_horiz;          // the drag's direction, decided when it left the spot
    lv_point_t enc_start;
    int32_t enc_steps;       // steps of this drag sent so far
    int32_t enc_from;        // level the drag started from in percent; -1 = the tile shows no level
    lv_obj_t *enc_obj;       // dial that shows the finger's level instead of the computer's, during a drag and just after
    int32_t enc_level;
    lv_timer_t *enc_timer;
    lv_point_t swipe_start;  // touch-down coordinates in logical (rotated) screen pixels
    lv_point_t drag_origin;  // coordinates where interactive drag locked in
    int32_t drag_offset;     // signed finger offset along the locked axis (px)
    int32_t drag_last_pos;
    uint32_t drag_last_ms;
    int32_t drag_vel;        // smoothed finger velocity along the locked axis (px/s)
    deckpult_v0_SwipeDirection drag_dir;
    deckpult_v0_SwipeAction drag_action;
    int32_t drag_target_page;  // target page index (>= 0) or -1 for rubber-band / HID / none
    bool rebuild_pending;
    int32_t panel;             // PANEL_WEATHER or PANEL_PAGES lies over the current page; 0 = none
    deck_trans_dir_t panel_dir;  // how the page comes back after a tap on the panel
    bool panel_change;         // the rebuild asked for is the panel's own, not another page
    struct {                   // pages panel: what the pages of the layout are called, read once per layout
        char name[48], icon[24];
    } *pages;
    uint16_t pages_count;
    char pages_layout[40];
    uint32_t pages_rev;
    int32_t pages_current;     // the page that panel's picture marks as the current one
    lv_obj_t *page_buttons[DECK_MAX_PAGES];
    lv_obj_t *computer_keys[DECK_UI_COMPUTERS];  // on the pages panel
    lv_obj_t *question_keys[6];  // by QuestionAction, NULL = not shown
    uint32_t question_ms;        // when the question on screen last changed: its keys start to work a moment later
    // Page presenter (deck_presenter.h): pictures of pages in PSRAM, moved by a task of the display driver
    const deck_presenter_ops_t *pres;  // NULL = LVGL overlay path
    pagecache_t pc;
    bool pres_on;                 // the presenter owns the panel (drag or settle)
    bool pres_committing;         // the settle ends on another page
    bool drag_down;            // a vertical drag began downwards
    deckpult_v0_SwipeDirection pres_pending_dir;  // page switch decided by the swipe, applied once the settle is over
    int pres_old_slot, pres_new_slot;
    int32_t pres_new_page;        // page whose picture sits in pres_new_slot
    // A folder grows out of its tile and shrinks back into it.
    uint32_t pic_late[PC_MAX_PAGES];  // when the picture became out of date and waits for a new one; 0 = it is right
    bool grow, grow_open;         // the page change being shown is one of those; opening or closing
    deck_pres_from_t grow_from;   // the tile
    bool grow_wait;               // the presenter holds the old page until LVGL has drawn the new one
    uint32_t grow_wait_ms;
    bool grow_early;              // it already moves, the new page is built when it is over (rebuild_pending is set)
    struct {                      // the folder opened last: closing it can start before its tile is built again
        int32_t folder, page, tile;
        deck_pres_from_t from;
    } grow_last;
    int32_t grow_shot;            // page whose picture was taken in passing, with the key still pressed; -1 = none
    uint8_t *grow_px;             // composed frame of the overlay path
    size_t grow_cap;
    lv_draw_buf_t grow_buf;
    deck_settle_t grow_curve;
    uint32_t pres_hold_ms;        // when the settle ended and we started waiting for LVGL
    bool pres_hold_wait;
    deck_pres_mode_t pres_mode;
    lv_timer_t *pres_timer;
    lv_timer_t *prep_timer;
    lv_obj_t *pres_block;         // transparent, on the top layer: takes touches while the presenter owns the panel
    int32_t built_page_idx, prev_page_idx;
    // picture preparation (one piece per timer pass)
    struct {
        int32_t page;             // -1 = nothing in progress
        int slot, kind, step, pieces;
        lv_obj_t *scr, *clip, *wrap;
        deckpult_v0_Page *preview;
    } prep;
    lv_draw_buf_t band;
    uint8_t *band_px;
    size_t band_cap;
    bool sleeping;
    lv_obj_t *blocker;                 // catches the waking touch while the screen is off
    int32_t moving_picture;            // page whose picture was taken while something moved on it, -1 = none
    char built_page_id[DECK_ID_SIZE];  // page shown; another page starts at ring page 0
    char built_layout_id[40];          // layout whose icons are cached in s_icons[]
    uint32_t built_layout_rev;
} ui;

// ---- Panels (D-052) -------------------------------------------------------------------------------------------------
// A swipe down opens the weather, a swipe up all pages, unless the page binds that direction itself. For the swipe and
// picture code below a panel is one more page, with an index no layout page can have.
// The host's question (D-071) is the third one; no swipe opens or closes it.
enum { PANEL_QUESTION = PC_MAX_PAGES - 3, PANEL_WEATHER = PC_MAX_PAGES - 2, PANEL_PAGES = PC_MAX_PAGES - 1 };
_Static_assert(DECK_MAX_PAGES <= PC_MAX_PAGES - 3, "panel indexes collide with pages");

static bool is_panel(int32_t index) { return index >= PANEL_QUESTION && index <= PANEL_PAGES; }
static uint16_t shown_index(void) { return ui.panel ? (uint16_t)ui.panel : deck_current_page_index(ui.deck); }

static void panel_set(int32_t panel, deck_trans_dir_t dir) {
    ui.panel = panel;
    ui.panel_dir = dir;
    ui.panel_change = true;
    deck_ui_changed(DECK_CHANGED_PAGE, NULL);
}

// deck_swipe_preview() and deck_swipe(), with the panels.
static deckpult_v0_SwipeAction swipe_preview(deckpult_v0_SwipeDirection dir, int32_t *target) {
    const deckpult_v0_SwipeDirection up = deckpult_v0_SwipeDirection_SWIPE_DIRECTION_UP,
                                     down = deckpult_v0_SwipeDirection_SWIPE_DIRECTION_DOWN;
    *target = -1;
    if (ui.panel == PANEL_QUESTION) return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
    if (ui.panel) {  // closes the way it came; the other directions do nothing
        if (dir != (ui.panel == PANEL_WEATHER ? up : down)) return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
        *target = deck_current_page_index(ui.deck);
        return deckpult_v0_SwipeAction_SWIPE_ACTION_BACK;
    }
    if ((dir == up || dir == down) && !deck_swipe_bound(ui.deck, dir)) {
        if (dir == up && deck_manifest(ui.deck)->page_count < 2) return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
        *target = dir == down ? PANEL_WEATHER : PANEL_PAGES;
        return deckpult_v0_SwipeAction_SWIPE_ACTION_OPEN_PAGE;
    }
    return deck_swipe_preview(ui.deck, dir, target);
}

static bool swipe_commit(deckpult_v0_SwipeDirection dir) {
    int32_t target;
    swipe_preview(dir, &target);
    if (!ui.panel && !is_panel(target)) return deck_swipe(ui.deck, dir);
    if (target < 0) return false;
    panel_set(is_panel(target) ? target : 0, DECK_TRANS_NONE);
    return true;
}

static const deck_presenter_ops_t *s_pres_ops;  // set before deck_ui_build(); survives its memset
#define PRES_OPS (ui.pres)

#define MAX_TILES (sizeof(ui.tiles) / sizeof(ui.tiles[0]))

// A bare container: no theme style, not scrollable, not clickable (touches go to what is under it).
static lv_obj_t *plain_obj(lv_obj_t *parent) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

// Text that stays readable on any tile colour (perceived brightness, ITU-R BT.601 weights).
static bool is_light(uint32_t rgb) {
    uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    return r * 299 + g * 587 + b * 114 > 150 * 1000;
}

// Corners grow with the tile up to a limit, so that large tiles match the ones beside them.
#define TILE_RADIUS(side) LV_MIN((side) * 27 / 100, LV_MIN(ui.cfg.width, ui.cfg.height) / 12)

static uint32_t mix(uint32_t a, uint32_t b, uint32_t percent_a) {
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8)
        out |= ((((a >> shift) & 0xFF) * percent_a + ((b >> shift) & 0xFF) * (100 - percent_a)) / 100) << shift;
    return out;
}

// A tile at rest shows its colour as a dark tint with the icon in the colour itself. It is filled with the colour while
// it is on, and when the computer sent the colour: that is a signal, not decoration.
typedef struct {
    uint32_t bg, text, accent;
} tile_colors_t;

static tile_colors_t tile_colors(uint32_t color, bool filled) {
    if (filled) {
        uint32_t text = is_light(color) ? COLOR_TEXT_DARK : COLOR_TEXT_LIGHT;
        return (tile_colors_t){color, text, text};
    }
    uint32_t accent = color;  // a dark colour would not show on its own dark tint, nor a light one on a light tint
    for (int i = 0; i < 4; i++) {
        uint32_t r = accent >> 16 & 0xFF, g = accent >> 8 & 0xFF, b = accent & 0xFF;
        uint32_t brightness = (r * 299 + g * 587 + b * 114) / 1000;
        if (deck_theme->light ? brightness <= 150 : brightness >= 90) break;
        accent = deck_theme->light ? mix(accent, 0x000000, 85) : mix(accent, 0xFFFFFF, 75);
    }
    return (tile_colors_t){mix(color, deck_theme->tint_base, 20), COLOR_TEXT, accent};
}

static uint32_t pressed_color(uint32_t bg) { return is_light(bg) ? mix(bg, 0x000000, 85) : mix(bg, 0xFFFFFF, 88); }

// A card or a side key under the finger.
static lv_color_t pressed_card(uint32_t bg) {
    return is_light(bg) ? lv_color_hex(pressed_color(bg)) : lv_color_lighten(lv_color_hex(bg), LV_OPA_20);
}

// ---- Motion ---------------------------------------------------------------------------------------------------------
// A key shrinks under the finger and springs back. Only its background is drawn smaller (transform_width/height): that
// redraws the key alone, needs no layer buffer and so runs on every board.

enum { PRESS_DOWN_MS = 70, PRESS_UP_MS = 260, RING_MS = 350 };

static void pic_drop(int32_t page);
static void pic_drop_all(void);
static void rebuild_async(void *arg);
static lv_obj_t *line_of(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color, int32_t w);
static void schedule_snap_capture(void);

// A picture for page swipes taken while something moved shows it half-way: take another one.
static void motion_done(lv_anim_t *a) {
    (void)a;
    if (ui.moving_picture >= 0) pic_drop(ui.moving_picture);
    ui.moving_picture = -1;
    if (!ui.pres && !ui.trans_overlay) schedule_snap_capture();
}

static void press_exec(void *obj, int32_t v) {
    lv_obj_set_style_transform_width((lv_obj_t *)obj, -v, 0);
    lv_obj_set_style_transform_height((lv_obj_t *)obj, -v, 0);
}

static void press_show(lv_obj_t *obj, bool down) {
    int32_t from = -lv_obj_get_style_transform_width(obj, 0);
    int32_t to = down ? LV_MAX(2, LV_MIN(lv_obj_get_width(obj), lv_obj_get_height(obj)) / 22) : 0;
    if (from == to) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, press_exec);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, down ? PRESS_DOWN_MS : PRESS_UP_MS);
    lv_anim_set_path_cb(&a, down ? lv_anim_path_ease_out : lv_anim_path_overshoot);
    lv_anim_set_completed_cb(&a, motion_done);
    lv_anim_start(&a);  // replaces a running one, from where it is
}

static void press_event(lv_event_t *e) { press_show(lv_event_get_target_obj(e), lv_event_get_code(e) == LV_EVENT_PRESSED); }

static void press_feel(lv_obj_t *obj) {
    lv_obj_add_event_cb(obj, press_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(obj, press_event, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(obj, press_event, LV_EVENT_PRESS_LOST, NULL);
}

// ---- Tiles --------------------------------------------------------------------------------------------------------
// A tile object has these children, created once and updated in place by tile_refresh() (so a TileUpdate never
// deletes a tile under the finger): icon (built-in symbol), image (uploaded icon), value text, label, progress (a bar
// along the bottom of rectangular tiles with the fill as its child, an arc around circular ones). Symbol and image
// take the same place; at most one of them is shown. Rectangular tiles have a ring as well: it shows the level instead of
// the bar where there is room for it (not on dials: their bar is what the finger moves).
enum { PART_ICON, PART_IMAGE, PART_VALUE, PART_LABEL, PART_PROGRESS, PART_RING, PART_MONTH };  // the last one only where it is needed

static void pic_drop_shown(void);

static const deckpult_v0_Tile *tile_of(lv_obj_t *obj) {
    uintptr_t index = (uintptr_t)lv_obj_get_user_data(obj);
    const deckpult_v0_Page *page = deck_current_page(ui.deck);
    return index < page->tiles_count ? &page->tiles[index] : NULL;
}

static void set_visible(lv_obj_t *obj, bool visible) { lv_obj_set_hidden(obj, !visible); }

static int32_t level_percent(float progress) {
    return progress < 0 ? 0 : (int32_t)lroundf((progress > 1 ? 1 : progress) * 100);
}

static void level_show(lv_obj_t *tile, int32_t percent) {
    lv_obj_t *progress = lv_obj_get_child(tile, PART_PROGRESS);
    if (lv_obj_get_style_radius(tile, 0) == LV_RADIUS_CIRCLE) lv_arc_set_value(progress, percent);
    else lv_obj_set_width(lv_obj_get_child(progress, 0), lv_pct(percent));
}

// The level the finger has set, before the computer has answered.
static void dial_show(lv_obj_t *tile) {
    level_show(tile, ui.enc_level);
    lv_label_set_text_fmt(lv_obj_get_child(tile, PART_VALUE), "%d%%", (int)ui.enc_level);
}

static lv_opa_t tile_opa(bool own_bg) { return !own_bg && ui.has_wallpaper ? LV_OPA_80 : LV_OPA_COVER; }

// The largest font a value fits in: big digits if it has nothing else, else the title font.
static const lv_font_t *value_font(const char *value, int32_t w, int32_t h) {
    for (const char *p = value; *p; p++) {
        if (strncmp(p, "\xC2\xB0", 2) == 0) p++;  // the degree sign
        else if (*p != ' ' && *p != '%' && (*p < '+' || *p > ':')) return ui.m.title;
    }
    lv_point_t size;
    lv_text_get_size(&size, value, ui.m.number, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x <= w && lv_font_get_line_height(ui.m.number) <= h ? ui.m.number : ui.m.title;
}

static void ring_exec(void *arc, int32_t v) { lv_arc_set_value((lv_obj_t *)arc, v); }

static void ring_to(lv_obj_t *arc, int32_t percent, bool animate) {
    if (!animate) {
        lv_anim_delete(arc, ring_exec);
        lv_arc_set_value(arc, percent);
        return;
    }
    if (lv_arc_get_value(arc) == percent) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, arc);
    lv_anim_set_exec_cb(&a, ring_exec);
    lv_anim_set_values(&a, lv_arc_get_value(arc), percent);
    lv_anim_set_duration(&a, RING_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, motion_done);
    lv_anim_start(&a);
}

// The level as a ring around its number, the label below. False = no room: the caller shows the bar.
static bool tile_ring(lv_obj_t *obj, const deck_tile_view_t *v, const deckpult_v0_Tile *t, tile_colors_t c) {
    lv_obj_t *ring = lv_obj_get_child(obj, PART_RING), *value = lv_obj_get_child(obj, PART_VALUE);
    lv_obj_t *name = lv_obj_get_child(obj, PART_LABEL);
    bool was = !lv_obj_is_hidden(ring);
    int32_t w = lv_obj_get_style_width(obj, 0), h = lv_obj_get_style_height(obj, 0), side = LV_MIN(w, h);
    int32_t line_h = lv_font_get_line_height(ui.m.text), pad = side / 12;
    bool has_label = v->label[0] != 0;
    int32_t d = LV_MIN(w - 2 * pad, h - 2 * pad - (has_label ? line_h : 0)), stroke = LV_CLAMP(4, d / 8, 24);
    bool show = v->progress >= 0 && t->kind != deckpult_v0_TileKind_TILE_KIND_ENCODER && d >= 2 * line_h;
    char text[12] = "";
    const lv_font_t *font = ui.m.title;
    if (show) {  // the ring says that it is a percentage
        size_t n = strlen(v->value_text);
        if (n && v->value_text[n - 1] == '%') n--;
        show = n < sizeof(text);
        if (show) memcpy(text, v->value_text, n);
    }
    if (show) {
        int32_t inner = d - 2 * stroke - 4;
        const lv_font_t *fonts[] = {value_font(text, inner * 3 / 4, inner), ui.m.title, ui.m.text};
        show = false;
        for (size_t i = 0; i < 3 && !show; i++) {
            lv_point_t size;
            lv_text_get_size(&size, text, fonts[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            if (size.x <= inner && size.y <= inner) font = fonts[i], show = true;
        }
    }
    set_visible(ring, show);
    lv_obj_set_ignore_layout(value, show);
    lv_obj_set_ignore_layout(name, show);
    if (!show) return false;
    set_visible(lv_obj_get_child(obj, PART_ICON), false);
    set_visible(lv_obj_get_child(obj, PART_IMAGE), false);
    set_visible(lv_obj_get_child(obj, PART_PROGRESS), false);
    int32_t top = (h - d - (has_label ? line_h : 0)) / 2 - pad;  // from the content area
    lv_obj_set_size(ring, d, d);
    lv_obj_align(ring, LV_ALIGN_TOP_MID, 0, top);
    lv_obj_set_style_arc_width(ring, stroke, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, stroke, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring, lv_color_hex(mix(c.accent, c.bg, 28)), LV_PART_MAIN);
    lv_obj_set_style_arc_color(ring, lv_color_hex(c.accent), LV_PART_INDICATOR);
    bool shown = lv_obj_get_user_data(ring) != NULL;  // a tile that has just been built shows its level at once
    lv_obj_set_user_data(ring, ring);
    ring_to(ring, level_percent(v->progress), was && shown);
    set_visible(value, text[0] != 0);
    lv_label_set_text(value, text);
    lv_obj_set_style_text_font(value, font, 0);
    lv_obj_set_style_text_color(value, lv_color_hex(c.text), 0);
    lv_obj_align_to(value, ring, LV_ALIGN_CENTER, 0, 0);
    set_visible(name, has_label);
    lv_label_set_text(name, v->label);
    lv_obj_set_style_text_color(name, lv_color_hex(c.text), 0);
    lv_obj_set_height(name, line_h);
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, top + d);
    return true;
}

// ---- Calendar (D-057) ---------------------------------------------------------------------------------------------------
// A tile whose text is "month:<today>/<first weekday>" shows that month. One object draws it all: a label for each day
// would cost some 50 objects on every page picture.
typedef struct {
    deck_calendar_day_t today;
    int32_t year, month;  // shown
    bool full;            // the tile fills the page: arrows lead to the other months
} month_t;

static int32_t month_head_h(const month_t *m, int32_t h) { return m->full ? h / 7 : lv_font_get_line_height(ui.m.text) + 2; }

static void month_text(lv_layer_t *layer, const char *text, const lv_font_t *font, lv_color_t color, int32_t x, int32_t y, int32_t w,
                       int32_t h, lv_text_align_t align) {
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.font = font;
    dsc.color = color;
    dsc.align = align;
    dsc.text = text;
    dsc.text_local = 1;
    int32_t lh = lv_font_get_line_height(font), top = y + (h - lh) / 2;
    lv_area_t a = {x, top, x + w - 1, top + lh - 1};
    lv_draw_label(layer, &dsc, &a);
}

static void month_draw(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target_obj(e);
    const month_t *m = (const month_t *)lv_obj_get_user_data(obj);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c;
    lv_obj_get_coords(obj, &c);
    int32_t w = lv_area_get_width(&c), h = lv_area_get_height(&c), head = month_head_h(m, h);
    int32_t days = deck_calendar_days(m->year, m->month);
    int32_t lead = (deck_calendar_wday(m->year, m->month, 1) - m->today.first_wday + 7) % 7;
    int32_t weeks = LV_MAX(5, (lead + days + 6) / 7);
    int32_t row = (h - head) / (weeks + 1), cell = w / 7, x0 = c.x1 + (w - 7 * cell) / 2;
    const lv_font_t *font = m->full && lv_font_get_line_height(ui.m.title) <= row ? ui.m.title : ui.m.text;
    lv_color_t ink = lv_color_hex(COLOR_TEXT), red = lv_color_hex(deck_theme->red);
    bool now = m->year == m->today.year && m->month == m->today.month;

    char name[24], text[40];
    deck_calendar_name(m->month <= 6 ? DECK_STR_CALENDAR_MONTHS_1 : DECK_STR_CALENDAR_MONTHS_2, (m->month - 1) % 6, name, sizeof(name));
    if (m->full) {
        snprintf(text, sizeof(text), "%s %d", name, (int)m->year);
        month_text(layer, text, ui.m.title, now ? red : ink, c.x1, c.y1, w, head, LV_TEXT_ALIGN_CENTER);
        month_text(layer, LV_SYMBOL_LEFT, ui.m.icon, COLOR_MUTED, x0, c.y1, cell, head, LV_TEXT_ALIGN_CENTER);
        month_text(layer, LV_SYMBOL_RIGHT, ui.m.icon, COLOR_MUTED, x0 + 6 * cell, c.y1, cell, head, LV_TEXT_ALIGN_CENTER);
    } else {
        month_text(layer, name, ui.m.text, red, x0 + cell / 5, c.y1, w, head, LV_TEXT_ALIGN_LEFT);
    }
    for (int32_t i = 0; i < 7; i++) {
        deck_calendar_name(DECK_STR_CALENDAR_WEEKDAYS, (i + m->today.first_wday) % 7, name, sizeof(name));
        month_text(layer, name, ui.m.text, COLOR_MUTED, x0 + i * cell, c.y1 + head, cell, row, LV_TEXT_ALIGN_CENTER);
    }
    for (int32_t d = 1; d <= days; d++) {
        int32_t at = lead + d - 1, x = x0 + at % 7 * cell, y = c.y1 + head + (at / 7 + 1) * row;
        int32_t wday = (at + m->today.first_wday) % 7;
        bool today = now && d == m->today.day;
        if (today) {
            int32_t s = LV_MIN(LV_MIN(cell, row + 4), lv_font_get_line_height(font) * 3 / 2);
            lv_draw_rect_dsc_t dot;
            lv_draw_rect_dsc_init(&dot);
            dot.radius = LV_RADIUS_CIRCLE;
            dot.bg_color = red;
            lv_area_t a = {x + (cell - s) / 2, y + (row - s) / 2, 0, 0};
            a.x2 = a.x1 + s - 1, a.y2 = a.y1 + s - 1;
            lv_draw_rect(layer, &dot, &a);
        }
        snprintf(text, sizeof(text), "%d", (int)d);
        month_text(layer, text, font, today ? lv_color_hex(COLOR_TEXT_LIGHT) : wday >= 5 ? COLOR_MUTED : ink, x, y, cell, row, LV_TEXT_ALIGN_CENTER);
    }
}

static void month_delete(lv_event_t *e) { free(lv_obj_get_user_data(lv_event_get_target_obj(e))); }

// Shows the month instead of the tile's other parts. False = no room (or no memory).
static bool month_show(lv_obj_t *obj, const deck_calendar_day_t *day) {
    int32_t w = lv_obj_get_style_width(obj, 0), h = lv_obj_get_style_height(obj, 0), lh = lv_font_get_line_height(ui.m.text);
    if (lv_obj_get_style_radius(obj, 0) == LV_RADIUS_CIRCLE || w < 9 * lh || h < 9 * lh) return false;
    lv_obj_t *o = lv_obj_get_child(obj, PART_MONTH);
    if (!o) {
        month_t *m = (month_t *)calloc(1, sizeof(*m));
        if (!m) return false;
        o = plain_obj(obj);
        lv_obj_set_ignore_layout(o, true);
        lv_obj_set_clickable(o, false);
        lv_obj_set_user_data(o, m);
        lv_obj_add_event_cb(o, month_draw, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_add_event_cb(o, month_delete, LV_EVENT_DELETE, NULL);
        m->full = w > ui.cfg.width * 3 / 4;
        int32_t in = m->full ? LV_MIN(w, h) / 20 : LV_MIN(w, h) / 24;
        lv_obj_set_size(o, w - 2 * in, h - 2 * in);
        lv_obj_set_pos(o, in - lv_obj_get_style_pad_left(obj, 0), in - lv_obj_get_style_pad_top(obj, 0));
    }
    month_t *m = (month_t *)lv_obj_get_user_data(o);
    if (memcmp(&m->today, day, sizeof(*day)) != 0) {
        m->today = *day;
        m->year = day->year;
        m->month = day->month;
        lv_obj_invalidate(o);
    }
    for (int i = 0; i < PART_MONTH; i++) set_visible(lv_obj_get_child(obj, i), false);
    set_visible(o, true);
    return true;
}

// A tap on the calendar's own page: the arrows, and the name between them for the way back to this month. True = done.
static bool month_tap(lv_obj_t *obj) {
    lv_obj_t *o = lv_obj_get_child(obj, PART_MONTH);
    lv_indev_t *in = lv_indev_active();
    if (!o || lv_obj_is_hidden(o) || !in) return false;
    month_t *m = (month_t *)lv_obj_get_user_data(o);
    lv_point_t p;
    lv_area_t c;
    lv_indev_get_point(in, &p);
    lv_obj_get_coords(o, &c);
    int32_t w = lv_area_get_width(&c);
    if (!m->full || p.y > c.y1 + month_head_h(m, lv_area_get_height(&c)) * 5 / 4) return false;
    if (p.x < c.x1 + w / 3) deck_calendar_shift(&m->year, &m->month, -1);
    else if (p.x > c.x1 + w * 2 / 3) deck_calendar_shift(&m->year, &m->month, 1);
    else m->year = m->today.year, m->month = m->today.month;
    lv_obj_invalidate(o);
    pic_drop_shown();
    return true;
}

static void tile_refresh_with(lv_obj_t *obj, const deckpult_v0_Tile *t, uint16_t page_index, uintptr_t index) {
    if (!t) return;
    deck_tile_view_t v = deck_tile_view_for_page(ui.deck, page_index, t);
    bool own_bg = v.bg_color != 0;
    uint32_t color = own_bg ? v.bg_color : k_accents[index % ACCENT_COUNT];
    bool widget = t->kind == deckpult_v0_TileKind_TILE_KIND_WIDGET;
    tile_colors_t c = tile_colors(color, v.on || (own_bg && v.live_color));
    bool neutral = widget && !own_bg && v.progress < 0;
    deck_calendar_day_t day;
    bool calendar = deck_calendar_parse(v.value_text, &day);
    if (calendar && !own_bg) neutral = true;
    if (neutral) c.bg = COLOR_TILE;  // a clock or a text: neutral
    lv_color_t text = lv_color_hex(c.text), accent = lv_color_hex(c.accent);
    bool circle = lv_obj_get_style_radius(obj, 0) == LV_RADIUS_CIRCLE;

    lv_obj_set_style_bg_color(obj, lv_color_hex(c.bg), 0);
    lv_obj_set_style_bg_opa(obj, tile_opa(own_bg), 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(pressed_color(c.bg)), LV_STATE_PRESSED);

    lv_obj_t *icon = lv_obj_get_child(obj, PART_ICON);
    lv_obj_t *image = lv_obj_get_child(obj, PART_IMAGE);
    lv_obj_t *value = lv_obj_get_child(obj, PART_VALUE);
    lv_obj_t *name = lv_obj_get_child(obj, PART_LABEL);
    lv_obj_t *progress = lv_obj_get_child(obj, PART_PROGRESS);

    char day_text[4], day_name[24];
    if (calendar) {
        if (month_show(obj, &day)) return;
        snprintf(day_text, sizeof(day_text), "%d", (int)day.day);  // a small tile: only the day
        deck_calendar_name(day.month <= 6 ? DECK_STR_CALENDAR_MONTHS_1 : DECK_STR_CALENDAR_MONTHS_2, (day.month - 1) % 6, day_name,
                           sizeof(day_name));
        v.value_text = day_text;
        v.label = day_name;
        v.icon_id = "";
    }
    if (lv_obj_get_child(obj, PART_MONTH)) set_visible(lv_obj_get_child(obj, PART_MONTH), false);
    if (!circle && tile_ring(obj, &v, t, c)) return;
    const char *symbol = deck_ui_symbol(v.icon_id);
    // An uploaded icon that is stored counts like a symbol; a missing one like no icon (the label shows meanwhile).
    uint16_t native_w = 0, native_h = 0;
    bool uploaded = !symbol && is_uploaded_icon(v.icon_id) && icon_native(v.icon_id, &native_w, &native_h);
    const char *value_str = v.value_text;
    char enc_layer_buf[8] = "", in_ring[8] = "";
    if (!value_str[0] && t->kind == deckpult_v0_TileKind_TILE_KIND_ENCODER) {
        snprintf(enc_layer_buf, sizeof(enc_layer_buf), "L%u", (unsigned)(v.encoder_layer + 1));
        value_str = enc_layer_buf;
    }
    bool has_icon = symbol || uploaded;
    bool has_value = value_str[0] != 0;
    bool has_label = v.label[0] != 0;
    bool has_progress = v.progress >= 0;
    bool show_icon, show_value, show_label;
    int32_t line_h = lv_font_get_line_height(ui.m.text), label_lines = 1;
    int32_t w = lv_obj_get_style_width(obj, 0), h = lv_obj_get_style_height(obj, 0);
    int32_t symbol_h = lv_font_get_line_height(ui.m.icon);
    int32_t image_w = 0, image_h = 0;  // room for an uploaded icon
    if (circle && w < ui.cfg.width / 2) {  // a ring button has room for one thing: value, else icon, else the label
        show_value = has_value;
        show_icon = !has_value && has_icon;
        show_label = !has_value && !has_icon && has_label;
        image_w = image_h = w * 7 / 10;  // the inscribed square
        size_t n = strlen(value_str);
        if (has_progress && n > 1 && n < sizeof(in_ring) && value_str[n - 1] == '%') {  // the rim says it is a percentage
            memcpy(in_ring, value_str, n - 1);
            value_str = in_ring;
        }
        lv_point_t size;
        lv_text_get_size(&size, value_str, ui.m.title, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_obj_set_style_text_font(value, size.x <= image_w ? ui.m.title : &deck_font_13, 0);
    } else {
        // What fits, in this order of priority: value, label, icon; then a second label line if there is room.
        int32_t gap = lv_obj_get_style_pad_row(obj, 0);
        // A big circle (single widget on a round screen) uses its inscribed square; its progress is the rim.
        int32_t room = circle ? h * 7 / 10 : h - 2 * lv_obj_get_style_pad_top(obj, 0);
        int32_t text_w = circle ? w * 7 / 10 : w - 2 * lv_obj_get_style_pad_left(obj, 0);
        if (!circle) {  // the bar has the bottom of the tile for itself
            int32_t pad = lv_obj_get_style_pad_top(obj, 0);
            int32_t bar = has_progress ? lv_obj_get_style_height(progress, 0) + gap : 0;
            room -= bar;
            lv_obj_set_style_pad_bottom(obj, pad + bar, 0);
            lv_obj_align(progress, LV_ALIGN_BOTTOM_MID, 0, bar);
        }
        const lv_font_t *font =
            value_font(value_str, text_w, room - (has_label ? line_h + gap : 0) - (has_icon ? symbol_h + gap : 0));
        lv_obj_set_style_text_font(value, font, 0);
        int32_t value_h = lv_font_get_line_height(font) + gap;
        show_value = has_value && value_h - gap <= room;
        if (show_value) room -= value_h;
        show_label = has_label && line_h <= room;
        if (show_label) room -= line_h + gap;
        // An uploaded icon needs the room a symbol needs, unless it is smaller itself; it then grows up to its size.
        int32_t need = uploaded ? LV_MIN(symbol_h, native_h) : symbol_h;
        show_icon = has_icon && need <= room;
        if (show_icon) {
            image_w = text_w;
            image_h = uploaded ? LV_MIN(room, (int32_t)native_h) : 0;
            room -= (uploaded ? image_h : symbol_h) + gap;
        }
        lv_point_t size;
        lv_text_get_size(&size, v.label, ui.m.text, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (show_label && size.x > text_w && room >= line_h)
            label_lines = 2;
    }
    const lv_image_dsc_t *picture = show_icon && uploaded ? icon_image(v.icon_id, image_w, image_h) : NULL;
    if (show_icon && uploaded && !picture) {  // no memory, or no room after all: as if the icon were missing
        show_icon = false;
        if (circle && w < ui.cfg.width / 2) show_label = !has_value && has_label;
    }
    if (lv_image_get_src(image) != picture) lv_image_set_src(image, picture);
    set_visible(image, show_icon && picture);
    show_icon = show_icon && !picture;  // from here on: the symbol
    set_visible(icon, show_icon);
    set_visible(value, show_value);
    set_visible(name, show_label);
    if (symbol) lv_label_set_text(icon, symbol);
    lv_obj_set_style_text_color(icon, accent, 0);
    lv_label_set_text(value, value_str);
    lv_obj_set_style_text_color(value, text, 0);
    lv_label_set_text(name, v.label);
    // Under the time or another text of a neutral widget the label is a caption, as on a watch.
    lv_obj_set_style_text_color(name, neutral && show_value ? lv_color_hex(deck_theme->caption) : text, 0);
    lv_obj_set_height(name, label_lines * line_h);

    set_visible(progress, has_progress);
    if (circle) {
        lv_obj_set_style_arc_color(progress, accent, LV_PART_INDICATOR);
    } else {
        lv_obj_set_style_bg_color(progress, accent, 0);
        lv_obj_set_style_bg_color(lv_obj_get_child(progress, 0), accent, 0);
    }
    level_show(obj, level_percent(v.progress));
    if (obj == ui.enc_obj) dial_show(obj);  // under the finger: it shows the finger's level
}

static void tile_refresh(lv_obj_t *obj) {
    tile_refresh_with(obj, tile_of(obj), shown_index(), (uintptr_t)lv_obj_get_user_data(obj));
}

static void dial_hold_end(lv_timer_t *timer) {
    lv_timer_pause(timer);
    const deckpult_v0_Tile *t = ui.enc_obj ? tile_of(ui.enc_obj) : NULL;
    ui.enc_obj = NULL;
    if (t) deck_ui_changed(DECK_CHANGED_TILE, t->key_id);
}

// A dial: a drag along either axis turns it, a tap cycles the layer 0..2. A dial that shows a level is a slider: one step
// is 5 percent, and on a wide tile the end of the bar stays under the finger. The page never moves with it.
static void dial_event(lv_event_t *e, const deckpult_v0_Tile *t) {
    enum { SLOP = 10, STEP_PX = 22, SLIDER_MIN_STEP_PX = 7, STEP_PERCENT = 5, HOLD_MS = 600 };
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (code == LV_EVENT_PRESSED) {
        ui.enc_active = in != NULL;
        ui.enc_moved = false;
        ui.enc_steps = 0;
        if (in) lv_indev_get_point(in, &ui.enc_start);
        return;
    }
    if (!ui.enc_active) return;
    if (code == LV_EVENT_PRESSING && in) {
        lv_point_t p;
        lv_indev_get_point(in, &p);
        int32_t dx = p.x - ui.enc_start.x, dy = p.y - ui.enc_start.y;
        if (!ui.enc_moved) {
            if (LV_ABS(dx) < SLOP && LV_ABS(dy) < SLOP) return;
            ui.enc_moved = true;
            ui.enc_horiz = LV_ABS(dx) >= LV_ABS(dy);
            ui.enc_start = p;  // from here on, so the level does not jump by the slop
            dx = dy = 0;
            lv_obj_remove_state(obj, LV_STATE_PRESSED);
            float now = deck_tile_view(ui.deck, t).progress;
            if (ui.enc_obj != obj) ui.enc_level = level_percent(now);  // else a second drag goes on from the first
            ui.enc_from = now >= 0 ? ui.enc_level : -1;
            ui.enc_obj = now >= 0 ? obj : NULL;
            if (ui.enc_timer) lv_timer_pause(ui.enc_timer);
        }
        bool slider = ui.enc_from >= 0;
        int32_t step_px = slider ? LV_MAX(SLIDER_MIN_STEP_PX, lv_obj_get_width(obj) * STEP_PERCENT / 100) : STEP_PX;
        int32_t steps = (ui.enc_horiz ? dx : -dy) / step_px;
        if (slider) {  // nothing to turn beyond the ends
            steps = LV_CLAMP(-((ui.enc_from + STEP_PERCENT - 1) / STEP_PERCENT), steps,
                             (100 - ui.enc_from + STEP_PERCENT - 1) / STEP_PERCENT);
        }
        if (steps == ui.enc_steps) return;
        deck_encoder(ui.deck, t->key_id, steps - ui.enc_steps, false);
        ui.enc_steps = steps;
        if (slider) {
            ui.enc_level = LV_CLAMP(0, ui.enc_from + steps * STEP_PERCENT, 100);
            dial_show(obj);
        }
        return;
    }
    if (code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
    ui.enc_active = false;
    if (!ui.enc_moved) {
        if (code == LV_EVENT_RELEASED) deck_encoder(ui.deck, t->key_id, 0, true);
        return;
    }
    if (!ui.enc_obj) return;
    // The computer's answers to the last steps are still on their way; until then the older ones would pull the level back.
    if (!ui.enc_timer) ui.enc_timer = lv_timer_create(dial_hold_end, HOLD_MS, NULL);
    lv_timer_reset(ui.enc_timer);
    lv_timer_resume(ui.enc_timer);
}

// Forward declarations for interactive drag (implemented below with the snapshot compositor).
static void carousel_scrolled(lv_event_t *e);
static void swipe_begin(void);
static void swipe_update(lv_obj_t *target);
static void swipe_end(bool cancelled);

static void pres_finish_now(void);

static void page_swipe_event(lv_event_t *e) {
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED:
            // A folder is still opening or closing: the finger ends that and gets its tile now.
            if (ui.pres_on && ui.pres_mode == DECK_PRES_GROW &&
                (ui.grow_early || (!ui.rebuild_pending && ui.pres->screen_clean()))) {
                pres_finish_now();
                lv_indev_reset(lv_indev_active(), NULL);  // looks again for what is under the finger
                break;
            }
            swipe_begin();
            break;
        case LV_EVENT_PRESSING: swipe_update(NULL); break;
        case LV_EVENT_RELEASED: {
            bool tap = ui.swipe_tracking && !ui.swipe_fired;
            swipe_end(false);
            if (tap && ui.panel && ui.panel != PANEL_QUESTION) panel_set(0, ui.panel == PANEL_WEATHER ? DECK_TRANS_UP : DECK_TRANS_DOWN);
            break;
        }
        case LV_EVENT_PRESS_LOST: swipe_end(true); break;
        default: break;
    }
}

static void tile_event(lv_event_t *e) {
    const deckpult_v0_Tile *t = tile_of(lv_event_get_target_obj(e));
    if (!t) return;
    const char *key = t->key_id;
    if (t->kind == deckpult_v0_TileKind_TILE_KIND_ENCODER) {
        dial_event(e, t);
        return;
    }
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED:
            swipe_begin();
            break;
        case LV_EVENT_PRESSING:
            swipe_update(lv_event_get_target_obj(e));
            break;
        case LV_EVENT_LONG_PRESSED:
            if (!ui.swipe_fired) {
                ui.long_fired = true;
                if (!deck_pressing(ui.deck)) deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_DOWN);
                deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_LONG);
            }
            break;
        case LV_EVENT_SHORT_CLICKED:  // carousel: tap fires only if LVGL did not scroll the strip
            if (ui.deferred && !ui.swipe_fired && !ui.long_fired) {
                deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_DOWN);
                deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_UP);
            }
            break;
        case LV_EVENT_RELEASED:
            if (ui.drag_active) {
                swipe_end(false);
            } else if (!ui.swipe_fired && !ui.long_fired && month_tap(lv_event_get_target_obj(e))) {
                // another month, not a press of the tile
            } else if (!ui.deferred && !ui.swipe_fired && !ui.long_fired) {
                deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_DOWN);
                deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_UP);
            } else if (ui.long_fired) {
                deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_UP);
            }
            ui.swipe_tracking = false;
            ui.long_fired = false;
            break;
        case LV_EVENT_PRESS_LOST:
            if (ui.drag_active) swipe_end(true);
            if (ui.long_fired) deck_press_cancel(ui.deck);
            ui.swipe_tracking = false;
            ui.long_fired = false;
            break;
        default: break;
    }
}

// A full circle that starts at 12 o'clock, has round ends and takes no touches.
static lv_obj_t *arc_obj(lv_obj_t *parent) {
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_set_ignore_layout(arc, true);
    lv_obj_set_clickable(arc, false);
    lv_obj_set_style_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_rotation(arc, 270);
    return arc;
}


static lv_obj_t *tile_create_in(lv_obj_t *parent, const deckpult_v0_Page *page, uint16_t page_index, uint16_t index,
                                int32_t w, int32_t h, tile_shape_t shape, const lv_font_t *icon_font, bool live) {
    lv_obj_t *t = plain_obj(parent);
    lv_obj_set_size(t, w, h);
    lv_obj_set_user_data(t, (void *)(uintptr_t)index);
    int32_t side = LV_MIN(w, h);
    lv_obj_set_style_radius(t, shape == SHAPE_CIRCLE ? LV_RADIUS_CIRCLE : TILE_RADIUS(side), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    int32_t pad = shape == SHAPE_CIRCLE ? side * 3 / 20 : side / 12;  // circle: content stays in the inscribed square
    lv_obj_set_style_pad_all(t, pad, 0);
    if (shape != SHAPE_CIRCLE) lv_obj_set_style_pad_hor(t, side / 20, 0);  // labels need the width
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(t, pad / 2, 0);
    if (live) {
        lv_obj_set_clickable(t, true);
        press_feel(t);
        lv_obj_add_event_cb(t, tile_event, LV_EVENT_ALL, NULL);
    }

    label(t, "", icon_font, lv_color_white());
    lv_obj_t *image = lv_image_create(t);
    lv_obj_set_hidden(image, true);
    label(t, "", ui.m.title, lv_color_white());
    lv_obj_t *name = label(t, "", ui.m.text, lv_color_white());
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(name, lv_pct(100));
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);

    if (shape == SHAPE_CIRCLE) {  // progress ring just inside the edge
        lv_obj_t *arc = arc_obj(t);
        lv_obj_set_size(arc, w, h);
        lv_obj_set_pos(arc, -pad, -pad);
        lv_obj_set_style_arc_width(arc, LV_MAX(3, side / 14), LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    } else {  // progress bar along the bottom edge, outside the flex flow
        lv_obj_t *track = plain_obj(t);
        lv_obj_set_ignore_layout(track, true);
        bool dial = index < page->tiles_count && page->tiles[index].kind == deckpult_v0_TileKind_TILE_KIND_ENCODER;
        int32_t bar_h = dial ? LV_MAX(8, side / 6) : LV_MAX(4, side / 24);  // a dial's bar is what the finger moves
        lv_obj_set_size(track, w - 2 * LV_MAX(side / 9, bar_h / 2), bar_h);  // clear of the round corners
        lv_obj_set_style_radius(track, bar_h / 2, 0);
        lv_obj_set_style_bg_opa(track, LV_OPA_30, 0);
        lv_obj_t *fill = plain_obj(track);
        lv_obj_set_size(fill, 0, lv_pct(100));
        lv_obj_set_style_radius(fill, bar_h / 2, 0);
        lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);

        lv_obj_t *ring = arc_obj(t);
        lv_obj_set_style_arc_opa(ring, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_hidden(ring, true);
    }

    if (live && index < MAX_TILES) ui.tiles[index] = t;
    if (index < page->tiles_count) tile_refresh_with(t, &page->tiles[index], page_index, index);
    return t;
}

// ---- Status bar (title and link icons, link_ui.c) -----------------------------------------------------------------

static lv_obj_t *status_icons(lv_obj_t *parent, bool live) {
    lv_obj_t *icons = live ? link_ui_status_icons(parent, ui.m.status) : link_ui_status_icons_preview(parent, ui.m.status);
    lv_obj_set_hidden(icons, link_ui_connected());  // they matter while no computer is connected
    if (live) ui.link_icons = icons;
    return icons;
}

static void bar_title_fit(lv_obj_t *name, lv_obj_t *icons, int32_t inset, int32_t clock_w) {
    int32_t taken = lv_obj_is_hidden(icons) ? 0 : lv_obj_get_width(icons);
    lv_obj_set_size(name, ui.cfg.width - 2 * inset - taken - clock_w - ui.m.gap, lv_font_get_line_height(ui.m.title));
}

// ---- The time of day: the host tells it, the deck counts on -------------------------------------------------------

// Seconds since midnight, -1 while unknown.
static int32_t clock_now(void) {
    if (ui.clock_base < 0) return -1;
    return (int32_t)(((uint32_t)ui.clock_base + lv_tick_elaps(ui.clock_tick) / 1000u) % 86400u);
}

static void clock_format(char text[6], int32_t seconds) {
    lv_snprintf(text, 6, "%02d:%02d", (int)(seconds / 3600 % 24), (int)(seconds / 60 % 60));
}

// A link came or went.
static void links_changed(void) {
    if (ui.link_icons) lv_obj_set_hidden(ui.link_icons, link_ui_connected());
    if (ui.bar_title) {
        lv_obj_update_layout(ui.bar_icons);
        bar_title_fit(ui.bar_title, ui.bar_icons, lv_obj_get_style_pad_left(ui.bar, 0), ui.bar_clock_w);
    }
    pic_drop_all();
}

// The computers (D-022) outlive a rebuild of the UI.
static struct {
    char names[DECK_UI_COMPUTERS][64];
    int count, active;
    void (*choose)(int index);
} s_computers;

// Bar across the top: page name left, icons right; both line up with the tiles' outer edges at `inset`. `page` is marked in the dots, -1 = none.
static void status_bar_in(lv_obj_t *parent, const char *title, int32_t inset, int32_t page, bool live) {
    lv_obj_t *bar = plain_obj(parent);
    if (live) ui.bar = bar;
    lv_obj_set_size(bar, ui.cfg.width, ui.m.bar_h);
    lv_obj_set_style_pad_hor(bar, inset, 0);
    lv_obj_t *icons = status_icons(bar, live);
    int32_t computer_w = 0;
    int32_t clock_w = 0, now = clock_now();
    lv_obj_t *clock = NULL;
    if (now >= 0) {
        char text[6];
        clock_format(text, now);
        lv_point_t size;
        lv_text_get_size(&size, "00:00", ui.m.text, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        clock_w = size.x + 2;
        clock = line_of(bar, text, ui.m.text, lv_color_hex(COLOR_TEXT), clock_w);
        lv_obj_align(clock, LV_ALIGN_RIGHT_MID, 0, 0);
        clock_w += ui.m.gap;
    }
    if (live) {
        ui.bar_clock = clock;
        ui.bar_clock_w = clock_w;
    }
    lv_obj_align(icons, LV_ALIGN_RIGHT_MID, -clock_w, 0);
    lv_obj_update_layout(icons);
    if (s_computers.count > 1 && link_ui_connected()) {  // in the place of the link icons, which are hidden now
        const char *text = s_computers.names[s_computers.active];
        lv_point_t size;
        lv_text_get_size(&size, text, ui.m.text, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        computer_w = LV_MIN(size.x + 2, ui.cfg.width / 4);
        lv_obj_align(line_of(bar, text, ui.m.text, lv_color_hex(deck_theme->accent), computer_w), LV_ALIGN_RIGHT_MID, -clock_w, 0);
        computer_w += ui.m.gap;
    }
    lv_obj_t *name = label(bar, title, ui.m.title, lv_color_hex(COLOR_TEXT));
    if (live) {
        ui.bar_icons = icons;
        ui.bar_title = name;
    }
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    bar_title_fit(name, icons, inset, clock_w);
    if (computer_w) lv_obj_set_width(name, ui.cfg.width - 2 * inset - computer_w - clock_w - ui.m.gap);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);

    // Dots in the middle, one per page of the layout, where the name leaves room for them.
    const deck_manifest_t *man = deck_manifest(ui.deck);
    int32_t n = page >= 0 && man ? man->page_count : 0, dot = LV_MAX(4, ui.m.bar_h / 7), step = dot * 9 / 5;
    int32_t dots_w = (n - 1) * step + dot * 5 / 2;
    lv_point_t size;
    lv_text_get_size(&size, title, ui.m.title, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int32_t x = (ui.cfg.width - dots_w) / 2 - inset;
    if (n < 2 || page >= n || size.x + ui.m.gap > x) return;
    if (clock_w && x + dots_w + ui.m.gap > ui.cfg.width - 2 * inset - clock_w - computer_w) return;
    for (int32_t i = 0; i < n; i++) {
        lv_obj_t *o = plain_obj(bar);
        lv_obj_set_size(o, i == page ? dot * 5 / 2 : dot, dot);
        lv_obj_align(o, LV_ALIGN_LEFT_MID, x, 0);
        lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(o, lv_color_hex(i == page ? COLOR_TEXT : deck_theme->dot), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        x += i == page ? step + dot * 3 / 2 : step;
    }
}

// ---- Side strips ----------------------------------------------------------------------------------------------------
// A grid of square tiles leaves room at the sides of a wide screen. Left: volume (drag up or down) and mute. Right: home
// and lock, or play/pause and next while there is music, dark or light colours, and screen off. The grid keeps its size; where the room is
// narrower than SIDE_MIN_W (round screens, many columns, upright decks) there are no strips. Volume, lock and music need
// the computer's app and are hidden without it.

enum { SIDE_MIN_W = 34, SIDE_MAX_W = 72, SIDE_SLOP = 8, SIDE_SEND_MS = 40 };
enum { SIDE_TOP, SIDE_MIDDLE, SIDE_THEME, SIDE_OFF, SIDE_MUTE, SIDE_RIGHT_KEYS = SIDE_OFF + 1 };

static void sleep_now(bool saver);

static int32_t side_percent(void) {
    float v = deck_side(ui.deck)->volume;
    return v < 0 ? 0 : (int32_t)lroundf(v * 100);
}

static void side_button_event(lv_event_t *e) {
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED: swipe_begin(); break;
        case LV_EVENT_PRESSING: swipe_update(lv_event_get_target_obj(e)); break;
        case LV_EVENT_PRESS_LOST: swipe_end(true); break;
        case LV_EVENT_RELEASED: {
            bool swiped = ui.swipe_fired;
            swipe_end(false);
            if (swiped) break;
            bool music = deck_side(ui.deck)->media != DECK_MEDIA_NONE;
            switch ((int)(intptr_t)lv_event_get_user_data(e)) {
                case SIDE_TOP:
                    if (music) deck_side_media(ui.deck, deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE);
                    else if (ui.panel == PANEL_QUESTION) {  // also when the home page is the one below
                        deck_question_press(ui.deck, deckpult_v0_QuestionAction_QUESTION_ACTION_CLOSE);
                        panel_set(0, DECK_TRANS_DOWN);
                        deck_side_home(ui.deck);
                    } else deck_side_home(ui.deck);
                    break;
                case SIDE_MIDDLE:
                    if (music) deck_side_media(ui.deck, deckpult_v0_MediaKey_MEDIA_KEY_NEXT);
                    else deck_side_lock(ui.deck);
                    break;
                case SIDE_THEME: deck_side_light(ui.deck, !deck_settings(ui.deck)->light); break;
                case SIDE_OFF: sleep_now(false); break;
                case SIDE_MUTE: deck_side_mute(ui.deck); break;
            }
            break;
        }
        default: break;
    }
}

static void side_refresh(void);

static const lv_font_t *side_icon_font(lv_obj_t *button) {
    // About half the circle, as on a watch.
#ifndef DECK_UI_ONLY_SMALL  // no strips there, so no need to link the fonts
    if (lv_obj_get_style_width(button, 0) * 6 / 10 >= lv_font_get_line_height(&deck_icon_34)) return &deck_icon_34;
#endif
    return lv_obj_get_style_width(button, 0) * 6 / 10 >= lv_font_get_line_height(&deck_icon_22) ? &deck_icon_22 : ui.m.status;
}

static void side_fill(lv_obj_t *fill, int32_t percent, bool muted) {
    lv_obj_set_height(fill, lv_pct(percent));
    lv_obj_set_style_bg_color(fill, muted ? COLOR_MUTED : lv_color_hex(deck_theme->fill), 0);
}

static void side_track_event(lv_event_t *e) {
    lv_indev_t *in = lv_indev_active();
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        swipe_begin();
        ui.side.pressed = true;
        ui.side.sliding = false;
        ui.side.from = ui.side.sent = side_percent();
        return;
    }
    if (code != LV_EVENT_PRESSING && code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
    if (!ui.side.pressed || !in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    int32_t dx = p.x - ui.swipe_start.x, dy = p.y - ui.swipe_start.y;
    if (!ui.side.sliding && !ui.drag_active && LV_ABS(dy) >= SIDE_SLOP && LV_ABS(dy) > LV_ABS(dx)) {
        ui.side.sliding = true;
        ui.swipe_tracking = false;
        ui.swipe_start.y = p.y;  // from here on, so the level does not jump by the slop
        dy = 0;
    }
    if (ui.side.sliding) {
        int32_t h = LV_MAX(1, lv_obj_get_height(ui.side.track));
        int32_t want = LV_CLAMP(0, ui.side.from - dy * 100 / h, 100);
        bool end = code != LV_EVENT_PRESSING;
        if (want != ui.side.sent && (end || lv_tick_elaps(ui.side.sent_ms) >= SIDE_SEND_MS)) {
            int32_t delta = want - ui.side.sent;
            ui.side.sent = want;
            ui.side.sent_ms = lv_tick_get();
            deck_side_volume(ui.deck, delta);
        }
        side_fill(ui.side.fill, want, false);
        lv_obj_t *number = lv_obj_get_child(ui.side.mute, 0);  // the level as a number, in place of the loudspeaker
        lv_obj_set_style_text_font(number, ui.m.text, 0);
        lv_label_set_text_fmt(number, "%d%%", (int)want);
    } else if (code == LV_EVENT_PRESSING) {
        swipe_update(NULL);
    }
    if (code != LV_EVENT_PRESSING) {
        ui.side.pressed = false;
        if (!ui.side.sliding) swipe_end(code == LV_EVENT_PRESS_LOST);
        if (ui.side.sliding) lv_obj_set_style_text_font(lv_obj_get_child(ui.side.mute, 0), side_icon_font(ui.side.mute), 0);
        ui.side.sliding = false;
        side_refresh();
    }
}

static lv_obj_t *side_box(lv_obj_t *root, int32_t x, int32_t y, int32_t w, int32_t h, int32_t ext) {
    lv_obj_t *o = plain_obj(root);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, w / 2, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(COLOR_TILE), 0);
    lv_obj_set_style_bg_opa(o, ui.has_wallpaper ? LV_OPA_80 : LV_OPA_COVER, 0);
    lv_obj_set_ext_click_area(o, ext);
    return o;
}

// The room above and below the circle belongs to the button, the tiles beside it do not.
static void side_hit_event(lv_event_t *e) {
    lv_hit_test_info_t *info = lv_event_get_hit_test_info(e);
    lv_obj_t *o = lv_event_get_target_obj(e);
    int32_t ext = (int32_t)(intptr_t)lv_obj_get_user_data(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    info->res = info->point->x >= a.x1 - ext && info->point->x <= a.x2 + ext;
}

// `reach`: how far above and below the circle the finger still counts, `ext`: how far beside it.
static lv_obj_t *side_button(lv_obj_t *root, int32_t x, int32_t y, int32_t w, int32_t h, int32_t reach, int32_t ext,
                             int action, bool live) {
    lv_obj_t *o = side_box(root, x, y, w, h, LV_MAX(reach, ext));
    lv_obj_set_user_data(o, (void *)(intptr_t)ext);
    lv_obj_set_adv_hittest(o, true);
    lv_obj_add_event_cb(o, side_hit_event, LV_EVENT_HIT_TEST, NULL);
    lv_obj_set_style_bg_color(o, pressed_card(COLOR_TILE), LV_STATE_PRESSED);
    lv_obj_center(label(o, "", side_icon_font(o), lv_color_hex(COLOR_TEXT)));
    if (live) {
        lv_obj_set_clickable(o, true);
        press_feel(o);
        lv_obj_add_event_cb(o, side_button_event, LV_EVENT_ALL, (void *)(intptr_t)action);
    }
    return o;
}

#define SYMBOL_LOCK "\xEF\x80\xA3"  // U+F023, U+F186 and U+F042: not among LVGL's symbols, but in deck_icon_*
#define SYMBOL_MOON "\xEF\x86\x86"
#define SYMBOL_HALF "\xEF\x81\x82"

static void side_show(lv_obj_t *track, lv_obj_t *fill, lv_obj_t *mute, lv_obj_t *top, lv_obj_t *middle) {
    const deck_side_t *s = deck_side(ui.deck);
    bool volume = s->host && s->volume >= 0, music = s->host && s->media != DECK_MEDIA_NONE;
    lv_obj_set_hidden(track, !volume);
    lv_obj_set_hidden(mute, !volume);
    side_fill(fill, side_percent(), s->muted);
    lv_label_set_text(lv_obj_get_child(mute, 0), s->muted ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);
    lv_label_set_text(lv_obj_get_child(top, 0), !music                            ? LV_SYMBOL_HOME
                                                : s->media == DECK_MEDIA_PLAYING ? LV_SYMBOL_PAUSE
                                                                                 : LV_SYMBOL_PLAY);
    lv_obj_set_hidden(middle, !s->host);
    lv_label_set_text(lv_obj_get_child(middle, 0), music ? LV_SYMBOL_NEXT : SYMBOL_LOCK);
}

static void side_refresh(void) {
    if (!ui.side.track || ui.side.sliding) return;  // under the finger: it shows the finger's level
    side_show(ui.side.track, ui.side.fill, ui.side.mute, ui.side.top, ui.side.middle);
}

// `room` is the width left of the grid (the same on the right); `y`, `h` are the grid's.
static void side_strips_in(lv_obj_t *root, int32_t room, int32_t y, int32_t h, bool live) {
    int32_t gap = ui.m.gap, w = LV_MIN(room - 2 * gap, SIDE_MAX_W);
    if (ui.cfg.round || w < SIDE_MIN_W) return;
    int32_t left = (room - w) / 2, right = ui.cfg.width - left - w, ext = gap / 2;
    // The keys on the right: the first at the top of the grid, the last at its bottom, the others evenly between.
    int32_t d = LV_MIN(w, (h - (SIDE_RIGHT_KEYS - 1) * gap) / SIDE_RIGHT_KEYS), room_y = h - d;
    int32_t reach = (room_y / (SIDE_RIGHT_KEYS - 1) - d) / 2;
    #define KEY_Y(i) (y + room_y * (i) / (SIDE_RIGHT_KEYS - 1))
    lv_obj_t *track = side_box(root, left, y, w, h - w - gap, ext);  // down to the circle below
    lv_obj_set_style_clip_corner(track, true, 0);
    lv_obj_t *fill = plain_obj(track);
    lv_obj_set_width(fill, lv_pct(100));
    lv_obj_align(fill, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    if (live) {
        lv_obj_set_clickable(track, true);
        lv_obj_add_event_cb(track, side_track_event, LV_EVENT_ALL, NULL);
    }
    lv_obj_t *mute = side_button(root, left, y + h - w, w, w, ext, ext, SIDE_MUTE, live);
    lv_obj_t *top = side_button(root, right, KEY_Y(SIDE_TOP), w, d, reach, ext, SIDE_TOP, live);
    lv_obj_t *middle = side_button(root, right, KEY_Y(SIDE_MIDDLE), w, d, reach, ext, SIDE_MIDDLE, live);
    lv_obj_t *theme = side_button(root, right, KEY_Y(SIDE_THEME), w, d, reach, ext, SIDE_THEME, live);
    lv_obj_t *off = side_button(root, right, KEY_Y(SIDE_OFF), w, d, reach, ext, SIDE_OFF, live);
    #undef KEY_Y
    lv_label_set_text(lv_obj_get_child(theme, 0), SYMBOL_HALF);
    lv_label_set_text(lv_obj_get_child(off, 0), SYMBOL_MOON);
    side_show(track, fill, mute, top, middle);
    if (live) {
        ui.side.track = track;
        ui.side.fill = fill;
        ui.side.mute = mute;
        ui.side.top = top;
        ui.side.middle = middle;
        ui.side.theme = theme;
        ui.side.off = off;
    }
}

bool deck_ui_side_center(const char *name, int32_t *x, int32_t *y) {
    const struct {
        const char *name;
        lv_obj_t *obj;
    } all[] = {{"volume", ui.side.track},  {"mute", ui.side.mute}, {"top", ui.side.top},
               {"middle", ui.side.middle}, {"theme", ui.side.theme}, {"off", ui.side.off}};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        if (strcmp(all[i].name, name) != 0) continue;
        if (!all[i].obj || lv_obj_is_hidden(all[i].obj)) return false;
        lv_obj_update_layout(ui.screen);
        lv_area_t a;
        lv_obj_get_coords(all[i].obj, &a);
        *x = (a.x1 + a.x2) / 2;
        *y = (a.y1 + a.y2) / 2;
        return true;
    }
    return false;
}

// ---- Page modes -------------------------------------------------------------------------------------------------

static void build_grid_in(lv_obj_t *root, const deckpult_v0_Page *page, uint16_t page_index, bool live) {
    uint32_t cols, rows;
    deck_page_grid(ui.deck, page, &cols, &rows);
    const metrics_t *m = &ui.m;
    // Round screens: the grid sits in the inscribed square, without a status bar.
    int32_t d = LV_MIN(ui.cfg.width, ui.cfg.height);
    int32_t top = ui.cfg.round ? (ui.cfg.height - d * 7 / 10) / 2 : m->bar_h;
    int32_t area_w = ui.cfg.round ? d * 7 / 10 : ui.cfg.width - 2 * m->pad;
    int32_t area_h = ui.cfg.round ? d * 7 / 10 : ui.cfg.height - m->bar_h - m->pad;
    int32_t gap = m->gap;
    int32_t size = LV_MIN((area_w - ((int32_t)cols - 1) * gap) / (int32_t)cols,
                          (area_h - ((int32_t)rows - 1) * gap) / (int32_t)rows);
    int32_t grid_w = (int32_t)cols * size + ((int32_t)cols - 1) * gap;
    int32_t grid_h = (int32_t)rows * size + ((int32_t)rows - 1) * gap;
    int32_t x0 = (ui.cfg.width - grid_w) / 2;
    int32_t y0 = top + (area_h - grid_h) / 2;
    if (!ui.cfg.round) status_bar_in(root, page->name, x0, page_index, live);
    side_strips_in(root, x0, y0, grid_h, live);

    for (pb_size_t i = 0; i < page->tiles_count && i < MAX_TILES; i++) {
        const deckpult_v0_Tile *t = &page->tiles[i];
        if (t->col >= cols || t->row >= rows) {
            if (live) {
                deck_log("ui: tile %s at %lu,%lu is outside the %lux%lu grid; not shown", t->key_id,
                         (unsigned long)t->col, (unsigned long)t->row, (unsigned long)cols, (unsigned long)rows);
            }
            continue;
        }
        uint32_t cs = t->col_span >= 2 ? 2 : 1, rs = t->row_span >= 2 ? 2 : 1;
        if (t->col + cs > cols || t->row + rs > rows) {
            if (live) {
                deck_log("ui: tile %s does not fit at %lu,%lu; shown 1x1", t->key_id, (unsigned long)t->col,
                         (unsigned long)t->row);
            }
            if (t->col + cs > cols) cs = 1;
            if (t->row + rs > rows) rs = 1;
        }
        lv_obj_t *obj = tile_create_in(root, page, page_index, (uint16_t)i,
                                       (int32_t)cs * size + ((int32_t)cs - 1) * gap,
                                       (int32_t)rs * size + ((int32_t)rs - 1) * gap, SHAPE_RECT, m->icon, live);
        lv_obj_set_pos(obj, x0 + (int32_t)t->col * (size + gap), y0 + (int32_t)t->row * (size + gap));
    }
}

static void ring_next(lv_event_t *e) {
    (void)e;
    if (ui.swipe_fired) return;
    ui.ring_page++;
    deck_ui_changed(DECK_CHANGED_PAGE, NULL);  // rebuilds on the next timer run; wraps around there
}

static void build_ring_in(lv_obj_t *root, const deckpult_v0_Page *page, uint16_t page_index, bool live) {
    const metrics_t *m = &ui.m;
    int32_t d = LV_MIN(ui.cfg.width, ui.cfg.height);
    int32_t cx = ui.cfg.width / 2, cy = ui.cfg.height / 2;
    int32_t size = d * 11 / 60;                  // 44 px on a 240 px screen
    int32_t ring_r = d / 2 - m->pad - size / 2;  // tile centres sit on this circle
    int32_t fit = (int32_t)(6.2831853f * ring_r / (size * 1.2f));
    uint16_t per_ring = (uint16_t)LV_CLAMP(1, fit, 12);
    uint16_t count = page->tiles_count < MAX_TILES ? page->tiles_count : MAX_TILES;
    uint16_t rings = count ? (uint16_t)((count + per_ring - 1) / per_ring) : 1;
    uint16_t rp = live ? (ui.ring_page % rings) : 0;
    if (live) {
        ui.ring_page = rp;
        ui.ring_pages = rings;
    }
    uint16_t first = (uint16_t)(rp * per_ring);
    uint16_t n = (uint16_t)LV_MIN(per_ring, count - first);

    for (uint16_t k = 0; k < n; k++) {
        float a = (float)k * 6.2831853f / n - 1.5707963f;  // first tile at 12 o'clock
        lv_obj_t *obj = tile_create_in(root, page, page_index, (uint16_t)(first + k), size, size, SHAPE_CIRCLE,
                                       m->icon, live);
        lv_obj_set_pos(obj, cx + (int32_t)lroundf(ring_r * cosf(a)) - size / 2,
                       cy + (int32_t)lroundf(ring_r * sinf(a)) - size / 2);
    }

    int32_t inner = 2 * (ring_r - size / 2 - m->gap);
    lv_obj_t *centre = plain_obj(root);
    if (live) ui.ring_centre = centre;
    lv_obj_set_size(centre, inner, inner);
    lv_obj_set_style_radius(centre, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_flex_flow(centre, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(centre, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(centre, m->gap, 0);
    lv_obj_center(centre);
    lv_obj_t *name = label(centre, page->name, m->title, lv_color_hex(COLOR_TEXT));
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(name, inner * 8 / 10, lv_font_get_line_height(m->title));
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    status_icons(centre, live);
    if (rings > 1) {
        lv_obj_t *dots = plain_obj(centre);
        lv_obj_set_size(dots, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(dots, m->gap, 0);
        for (uint16_t r = 0; r < rings && r < 8; r++) {
            lv_obj_t *dot = plain_obj(dots);
            lv_obj_set_size(dot, m->gap, m->gap);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(dot, r == rp ? lv_color_hex(COLOR_TEXT) : COLOR_MUTED, 0);
        }
        if (live) {
            lv_obj_set_clickable(centre, true);
            lv_obj_add_event_cb(centre, page_swipe_event, LV_EVENT_ALL, NULL);
            lv_obj_add_event_cb(centre, ring_next, LV_EVENT_SHORT_CLICKED, NULL);
        }
    }
}

static void build_carousel_in(lv_obj_t *root, const deckpult_v0_Page *page, uint16_t page_index, bool live) {
    const metrics_t *m = &ui.m;
    int32_t top = ui.cfg.round ? 0 : m->bar_h;
    if (!ui.cfg.round) status_bar_in(root, page->name, m->pad, page_index, live);
    int32_t h = ui.cfg.height - top - m->pad;
    int32_t card_h = ui.cfg.round ? h * 6 / 10 : h;
    int32_t card_w = LV_MIN(ui.cfg.width * 7 / 10, card_h * 3 / 2);  // neighbours peek in at the sides
    card_h = LV_MIN(card_h, card_w * 5 / 4);                         // portrait: no tall slabs

    lv_obj_t *strip = lv_obj_create(root);
    lv_obj_remove_style_all(strip);
    lv_obj_set_pos(strip, 0, top);
    lv_obj_set_size(strip, ui.cfg.width, h);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(strip, m->gap, 0);
    lv_obj_set_style_pad_hor(strip, (ui.cfg.width - card_w) / 2, 0);
    lv_obj_set_scroll_dir(strip, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(strip, LV_SCROLL_SNAP_CENTER);
    lv_obj_set_scrollbar_mode(strip, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_one(strip, true);
    for (pb_size_t i = 0; i < page->tiles_count && i < MAX_TILES; i++) {
        tile_create_in(strip, page, page_index, (uint16_t)i, card_w, card_h, SHAPE_RECT, m->icon, live);
    }
    if (live) {
        ui.deferred = true;
        lv_obj_add_event_cb(strip, carousel_scrolled, LV_EVENT_SCROLL_END, NULL);
    }
}

static void build_single_in(lv_obj_t *root, const deckpult_v0_Page *page, uint16_t page_index, bool live) {
    const metrics_t *m = &ui.m;
    if (page->tiles_count == 0) return;
    lv_obj_t *obj;
    if (ui.cfg.round) {
        int32_t d = LV_MIN(ui.cfg.width, ui.cfg.height) - 2 * m->pad;
        obj = tile_create_in(root, page, page_index, 0, d, d, SHAPE_CIRCLE, m->icon, live);
        lv_obj_center(obj);
    } else {
        status_bar_in(root, page->name, m->pad, page_index, live);
        obj = tile_create_in(root, page, page_index, 0, ui.cfg.width - 2 * m->pad, ui.cfg.height - m->bar_h - m->pad,
                             SHAPE_RECT, m->icon, live);
        lv_obj_set_pos(obj, m->pad, m->bar_h);
    }
}

// ---- Panels: what they show ------------------------------------------------------------------------------------------

static lv_obj_t *shape(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t color) {
    lv_obj_t *o = plain_obj(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, LV_MAX(1, w), LV_MAX(1, h));
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

// Weather signs are drawn from shapes: the symbol fonts have none. `s` is the side of the square they fill; the moon
// needs a background of COLOR_TILE.
static lv_obj_t *weather_icon(lv_obj_t *parent, const char *kind, int32_t s) {
    enum { SUN = 0xFFB547, DROP = 0x4C9AFF };
    const uint32_t MOON = deck_theme->moon, CLOUD = deck_theme->cloud, FLAKE = deck_theme->flake;
    lv_obj_t *o = plain_obj(parent);
    lv_obj_set_size(o, s, s);
    if (!kind[0]) return o;
#define P(v) ((int32_t)(v) * s / 100)
    bool partly = strncmp(kind, "partly", 6) == 0, night = strstr(kind, "night") != NULL;
    bool clear = strcmp(kind, "clear") == 0 || strcmp(kind, "night") == 0;
    if (clear || partly) {
        int32_t d = clear ? P(52) : P(40), cx = clear ? P(50) : P(64), cy = clear ? P(50) : P(34);
        if (night) {
            d = d * 4 / 3;
            shape(o, cx - d / 2, cy - d / 2, d, d, LV_RADIUS_CIRCLE, MOON);
            shape(o, cx - d / 5, cy - d * 3 / 5, d, d, LV_RADIUS_CIRCLE, COLOR_TILE);
        } else {
            static const int8_t ray[8][2] = {{100, 0}, {71, 71}, {0, 100}, {-71, 71}, {-100, 0}, {-71, -71}, {0, -100}, {71, -71}};
            int32_t r = d * 4 / 5, dot = LV_MAX(2, d / 6);
            shape(o, cx - d / 2, cy - d / 2, d, d, LV_RADIUS_CIRCLE, SUN);
            for (int i = 0; i < 8; i++)
                shape(o, cx + r * ray[i][0] / 100 - dot / 2, cy + r * ray[i][1] / 100 - dot / 2, dot, dot, LV_RADIUS_CIRCLE, SUN);
        }
        if (clear) return o;
    }
    int32_t y = partly ? P(20) : strcmp(kind, "cloud") == 0 ? P(6) : -P(6);
    shape(o, P(10), y + P(32), P(36), P(36), LV_RADIUS_CIRCLE, CLOUD);
    shape(o, P(28), y + P(16), P(44), P(44), LV_RADIUS_CIRCLE, CLOUD);
    shape(o, P(56), y + P(32), P(36), P(36), LV_RADIUS_CIRCLE, CLOUD);
    shape(o, P(26), y + P(44), P(50), P(24), 0, CLOUD);
    if (strcmp(kind, "rain") == 0) {
        for (int i = 0; i < 3; i++) shape(o, P(26 + 20 * i), P(i == 1 ? 74 : 68), P(7), P(20), LV_RADIUS_CIRCLE, DROP);
    } else if (strcmp(kind, "snow") == 0) {
        for (int i = 0; i < 3; i++) shape(o, P(24 + 20 * i), P(i == 1 ? 82 : 70), P(11), P(11), LV_RADIUS_CIRCLE, FLAKE);
    } else if (strcmp(kind, "fog") == 0) {
        shape(o, P(14), P(70), P(72), P(7), LV_RADIUS_CIRCLE, FLAKE);
        shape(o, P(24), P(84), P(52), P(7), LV_RADIUS_CIRCLE, FLAKE);
    } else if (strcmp(kind, "storm") == 0) {
        shape(o, P(48), P(60), P(10), P(20), 0, SUN);
        shape(o, P(38), P(72), P(20), P(8), 0, SUN);
        shape(o, P(38), P(74), P(9), P(24), 0, SUN);
    }
#undef P
    return o;
}

static lv_obj_t *panel_card(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h) {
    int32_t side = LV_MIN(w, h);
    return shape(parent, x, y, w, h, TILE_RADIUS(side), COLOR_TILE);
}

static lv_obj_t *line_of(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color, int32_t w) {
    lv_obj_t *l = label(parent, text, font, color);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    return l;
}

static void build_weather(lv_obj_t *root, int32_t x, int32_t y, int32_t w, int32_t h) {
    const deck_weather_t *we = deck_weather(ui.deck);
    const lv_font_t *font = ui.m.text;
    lv_color_t light = lv_color_hex(COLOR_TEXT);
    int32_t lh = lv_font_get_line_height(font), gap = ui.m.gap;
    if (!we->now.value[0]) {
        lv_obj_t *card = panel_card(root, x, y, w, h);
        lv_obj_center(weather_icon(card, "partly", LV_MIN(w, h) / 4));
        lv_obj_align(lv_obj_get_child(card, 0), LV_ALIGN_CENTER, 0, -h / 5);
        lv_obj_t *l = label(card, DECK_STR_WEATHER_NONE, font, light);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(l, w - 4 * gap);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, h / 8);
        // A long text on a small round screen would run over the icon: then it stands alone in the middle.
        lv_obj_t *icon = lv_obj_get_child(card, 0);
        lv_obj_update_layout(card);
        if (lv_obj_get_y(l) < lv_obj_get_y(icon) + lv_obj_get_height(icon)) {
            lv_obj_set_hidden(icon, true);
            lv_obj_center(l);
        }
        return;
    }
    bool small = w < 260 || h < 200;  // a round screen: no hours, no time
    int32_t row = lh + 2 * gap;                                // tomorrow
    int32_t hours_h = small ? 0 : LV_MIN(h * 34 / 100, 4 * lh + 4 * gap);
    int32_t main_h = h - row - gap - (small ? 0 : hours_h + gap);

    lv_obj_t *card = panel_card(root, x, y, w, main_h);
    int32_t in = small ? gap : gap + 4, cw = w - 2 * in;
    lv_obj_set_pos(line_of(card, we->now.label, font, COLOR_MUTED, small ? cw : cw / 2), in, in);
    if (!small) {
        lv_obj_t *t = line_of(card, we->time.label, font, COLOR_MUTED, cw / 2);
        lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(t, in + cw - cw / 2, in);
    }
    int32_t top = in + lh, room = main_h - top - (small ? lh + gap : 0);
    int32_t s = LV_MIN(room - gap, w / 4);
    lv_obj_t *icon = weather_icon(card, we->now.icon, s);
    lv_obj_set_pos(icon, in, top + (room - s) / 2);
    lv_obj_t *temp = label(card, we->now.value, small ? ui.m.title : value_font(we->now.value, cw / 2, room - 2 * lh), light);
    int32_t temp_h = lv_font_get_line_height(lv_obj_get_style_text_font(temp, 0));
    lv_obj_update_layout(temp);
    int32_t tx = in + s + gap * 3 / 2;
    if (small) {
        lv_obj_set_pos(temp, tx, top + (room - temp_h) / 2);
        lv_obj_set_pos(line_of(card, we->text.label, font, light, cw), in, main_h - lh - gap / 2);
    } else {
        int32_t block = temp_h + 2 * lh, ty = top + (room - block) / 2;
        lv_obj_set_pos(temp, tx, ty);
        lv_obj_set_pos(line_of(card, we->text.label, font, light, w - tx - in), tx, ty + temp_h);
        lv_obj_set_pos(line_of(card, we->feel.label, font, COLOR_MUTED, w - tx - in), tx, ty + temp_h + lh);
        int32_t hw = (w - (DECK_WEATHER_HOURS - 1) * gap) / DECK_WEATHER_HOURS;
        for (int i = 0; i < DECK_WEATHER_HOURS; i++) {
            const deck_weather_item_t *it = &we->hours[i];
            lv_obj_t *c = panel_card(root, x + i * (hw + gap), y + main_h + gap, hw, hours_h);
            int32_t is = LV_MIN(hours_h - 2 * lh - gap, hw * 6 / 10);
            lv_obj_align(label(c, it->label, font, COLOR_MUTED), LV_ALIGN_TOP_MID, 0, gap / 2);
            lv_obj_align(weather_icon(c, it->icon, is), LV_ALIGN_CENTER, 0, 0);
            lv_obj_align(label(c, it->value, font, light), LV_ALIGN_BOTTOM_MID, 0, -gap / 2);
        }
    }
    lv_obj_t *next = panel_card(root, x, y + h - row, w, row);
    lv_obj_align(label(next, we->tomorrow.label, font, COLOR_MUTED), LV_ALIGN_LEFT_MID, in, 0);
    lv_obj_t *range = label(next, we->tomorrow.value, font, light);
    lv_obj_align(range, LV_ALIGN_RIGHT_MID, -in, 0);
    lv_obj_update_layout(range);
    if (!small) lv_obj_align(weather_icon(next, we->tomorrow.icon, row - 6), LV_ALIGN_RIGHT_MID, -in - lv_obj_get_width(range) - gap, 0);
}

// Names and icons of all pages; a page's icon is that of its first tile with one.
static bool pages_load(void) {
    const deck_manifest_t *man = deck_manifest(ui.deck);
    if (ui.pages && ui.pages_count == man->page_count && ui.pages_rev == man->revision && strcmp(ui.pages_layout, man->layout_id) == 0)
        return true;
    free(ui.pages);
    ui.pages_count = 0;
    ui.pages = calloc(man->page_count, sizeof(*ui.pages));
    deckpult_v0_Page *page = (deckpult_v0_Page *)malloc(sizeof(*page));
    if (!ui.pages || !page) {
        free(page);
        return false;
    }
    for (uint16_t i = 0; i < man->page_count; i++) {
        if (deck_load_page_preview(ui.deck, i, page)) {
            snprintf(ui.pages[i].name, sizeof(ui.pages[i].name), "%s", page->name);
            for (pb_size_t k = 0; k < page->tiles_count && !ui.pages[i].icon[0]; k++)
                if (page->tiles[k].kind != deckpult_v0_TileKind_TILE_KIND_FOLDER)  // "back" says nothing about a page
                    snprintf(ui.pages[i].icon, sizeof(ui.pages[i].icon), "%s", page->tiles[k].icon_id);
        }
        pb_release(deckpult_v0_Page_fields, page);
    }
    free(page);
    ui.pages_count = man->page_count;
    ui.pages_rev = man->revision;
    snprintf(ui.pages_layout, sizeof(ui.pages_layout), "%s", man->layout_id);
    return true;
}

static void page_button_event(lv_event_t *e) {
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED: swipe_begin(); break;
        case LV_EVENT_PRESSING: swipe_update(lv_event_get_target_obj(e)); break;
        case LV_EVENT_PRESS_LOST: swipe_end(true); break;
        case LV_EVENT_RELEASED: {
            bool tap = ui.swipe_tracking && !ui.swipe_fired;
            swipe_end(false);
            if (!tap) break;
            if (deck_open_page(ui.deck, (uint16_t)(uintptr_t)lv_event_get_user_data(e))) ui.panel_dir = DECK_TRANS_DOWN;
            else panel_set(0, DECK_TRANS_DOWN);  // the page it came from
            break;
        }
        default: break;
    }
}

static void computer_event(lv_event_t *e) {
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED: swipe_begin(); break;
        case LV_EVENT_PRESSING: swipe_update(lv_event_get_target_obj(e)); break;
        case LV_EVENT_PRESS_LOST: swipe_end(true); break;
        case LV_EVENT_RELEASED: {
            int i = (int)(intptr_t)lv_event_get_user_data(e);
            bool tap = ui.swipe_tracking && !ui.swipe_fired;
            swipe_end(false);
            if (!tap) break;
            panel_set(0, DECK_TRANS_DOWN);
            if (s_computers.choose && i < s_computers.count) s_computers.choose(i);
            break;
        }
        default: break;
    }
}

// One key per computer along the bottom of the pages panel. Returns the height it took.
static int32_t build_computers(lv_obj_t *root, int32_t x, int32_t y, int32_t w, int32_t h, bool live) {
    int32_t n = s_computers.count, gap = ui.m.gap, lh = lv_font_get_line_height(ui.m.text);
    if (n < 2) return 0;
    int32_t kh = LV_MIN(LV_MAX(lh * 2, 44), h / 4), kw = (w - (n - 1) * gap) / n;
    for (int32_t i = 0; i < n; i++) {
        lv_obj_t *o = panel_card(root, x + i * (kw + gap), y + h - kh, kw, kh);
        if (i == s_computers.active) {
            lv_obj_set_style_border_color(o, lv_color_hex(deck_theme->accent), 0);
            lv_obj_set_style_border_width(o, ui.m.outline, 0);
        }
        lv_obj_t *l = line_of(o, s_computers.names[i], ui.m.text, lv_color_hex(COLOR_TEXT), kw - gap);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(l);
        if (!live) continue;
        lv_obj_set_style_bg_color(o, pressed_card(COLOR_TILE), LV_STATE_PRESSED);
        lv_obj_set_clickable(o, true);
        lv_obj_add_event_cb(o, computer_event, LV_EVENT_ALL, (void *)(intptr_t)i);
        ui.computer_keys[i] = o;
    }
    return kh + gap;
}

void deck_ui_on_choose_computer(void (*choose)(int index)) { s_computers.choose = choose; }

void deck_ui_set_computers(const char *const *names, int count, int active) {
    count = LV_MIN(count, DECK_UI_COMPUTERS);
    active = LV_CLAMP(0, active, LV_MAX(count - 1, 0));
    bool same = count == s_computers.count && active == s_computers.active;
    for (int i = 0; i < count; i++) {
        if (strncmp(s_computers.names[i], names[i], sizeof(s_computers.names[i]) - 1) == 0) continue;
        snprintf(s_computers.names[i], sizeof(s_computers.names[i]), "%s", names[i]);
        same = false;
    }
    bool shown = count > 1 || s_computers.count > 1;
    s_computers.count = count;
    s_computers.active = active;
    if (same || !shown || !ui.deck) return;
    pic_drop_all();
    if (ui.rebuild_pending) return;
    ui.rebuild_pending = true;
    lv_async_call(rebuild_async, NULL);
}

bool deck_ui_computer_center(int index, int32_t *x, int32_t *y) {
    if (index < 0 || index >= DECK_UI_COMPUTERS || !ui.computer_keys[index]) return false;
    lv_obj_update_layout(ui.screen);
    lv_area_t a;
    lv_obj_get_coords(ui.computer_keys[index], &a);
    *x = (a.x1 + a.x2) / 2;
    *y = (a.y1 + a.y2) / 2;
    return true;
}

static void build_pages(lv_obj_t *root, int32_t x, int32_t y, int32_t w, int32_t h, bool live) {
    if (!pages_load()) return;
    h -= build_computers(root, x, y, w, h, live);
    int32_t n = ui.pages_count, gap = ui.m.gap, cols = 1, best = 0;
    for (int32_t c = 1; c <= n; c++) {  // the widest tiles that are not taller than wide
        int32_t r = (n + c - 1) / c, tw = (w - (c - 1) * gap) / c, th = (h - (r - 1) * gap) / r;
        int32_t fit = LV_MIN(tw, th * 3 / 2);
        if (fit > best) best = fit, cols = c;
    }
    int32_t rows = (n + cols - 1) / cols, tw = (w - (cols - 1) * gap) / cols, th = (h - (rows - 1) * gap) / rows;
    int32_t lh = lv_font_get_line_height(ui.m.text), sh = lv_font_get_line_height(ui.m.icon);
    for (int32_t i = 0; i < n; i++) {
        lv_obj_t *o = panel_card(root, x + i % cols * (tw + gap), y + i / cols * (th + gap), tw, th);
        lv_color_t accent = lv_color_hex(k_accents[i % ACCENT_COUNT]);
        bool current = i == deck_current_page_index(ui.deck);
        if (current) {
            lv_obj_set_style_border_color(o, lv_color_hex(deck_theme->accent), 0);
            lv_obj_set_style_border_width(o, ui.m.outline, 0);
        }
        bool name = th >= lh + 4 && tw >= 2 * lh, picture = ui.pages[i].icon[0] && (!name || th >= lh + sh + 6);
        int32_t room = name ? th - lh - 6 : th;
        if (picture) {
            const char *symbol = deck_ui_symbol(ui.pages[i].icon);
            const lv_image_dsc_t *img =
                !symbol && is_uploaded_icon(ui.pages[i].icon) ? icon_image(ui.pages[i].icon, tw * 7 / 10, LV_MIN(room - 4, sh * 3 / 2)) : NULL;
            lv_obj_t *pic = NULL;
            if (symbol) pic = label(o, symbol, ui.m.icon, accent);
            else if (img) {
                pic = lv_image_create(o);
                lv_obj_set_clickable(pic, false);
                lv_image_set_src(pic, img);
            }
            if (pic) lv_obj_align(pic, LV_ALIGN_CENTER, 0, name ? -(lh + 2) / 2 : 0);
            picture = pic != NULL;
        }
        if (name) {
            lv_obj_t *l = line_of(o, ui.pages[i].name, ui.m.text, lv_color_hex(COLOR_TEXT), tw - 8);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(l, LV_ALIGN_CENTER, 0, picture ? (sh + 2) / 2 : 0);
        }
        if (!live) continue;
        lv_obj_set_style_bg_color(o, pressed_card(COLOR_TILE), LV_STATE_PRESSED);
        lv_obj_set_clickable(o, true);
        lv_obj_add_event_cb(o, page_button_event, LV_EVENT_ALL, (void *)(uintptr_t)i);
        ui.page_buttons[i] = o;
    }
}

// ---- The host's question (D-071) ------------------------------------------------------------------------------------
// Laid out like a page of tiles: "back" and the question in the first row, two large answer keys below; a wide screen has
// a column more, for the next question. Upright and round screens stack the same parts.

enum { QUESTION_GUARD_MS = 1000 };  // a second tap meant for the key that was here before must not answer

static void question_event(lv_event_t *e) {
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED: swipe_begin(); break;
        case LV_EVENT_PRESSING: swipe_update(lv_event_get_target_obj(e)); break;
        case LV_EVENT_PRESS_LOST: swipe_end(true); break;
        case LV_EVENT_RELEASED: {
            deckpult_v0_QuestionAction action = (deckpult_v0_QuestionAction)(uintptr_t)lv_event_get_user_data(e);
            bool close = action == deckpult_v0_QuestionAction_QUESTION_ACTION_CLOSE;
            bool tap = ui.swipe_tracking && !ui.swipe_fired;
            swipe_end(false);
            if (!tap || (!close && lv_tick_elaps(ui.question_ms) < QUESTION_GUARD_MS)) break;
            if (!deck_question_press(ui.deck, action)) break;
            panel_set(close ? 0 : PANEL_QUESTION, close ? DECK_TRANS_DOWN : DECK_TRANS_NONE);
            break;
        }
        default: break;
    }
}

static void question_touch(lv_obj_t *o, int action, bool live) {
    if (!live) return;
    lv_obj_set_clickable(o, true);
    lv_obj_add_event_cb(o, question_event, LV_EVENT_ALL, (void *)(uintptr_t)action);
    ui.question_keys[action] = o;
}

// `text` in the larger of the two fonts in which it fits, wrapped between words, into w x h.
static lv_obj_t *wrapped(lv_obj_t *parent, const char *text, lv_color_t color, int32_t w, int32_t h, bool centre) {
    lv_obj_t *l = label(parent, text, ui.m.title, color);
    int32_t word = 0;  // the widest one: LVGL would break it anywhere
    for (const char *p = text; *p;) {
        size_t n = strcspn(p, " \n");
        char part[64];
        snprintf(part, sizeof(part), "%.*s", (int)LV_MIN(n, sizeof(part) - 1), p);
        lv_label_set_text(l, part);
        lv_obj_update_layout(l);
        word = LV_MAX(word, lv_obj_get_width(l));
        p += n;
        p += strspn(p, " \n");
    }
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, w);
    lv_obj_update_layout(l);
    const lv_font_t *font = ui.m.title;
    if (word > w || lv_obj_get_height(l) > h) {
        font = ui.m.text;
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_update_layout(l);
    }
    int32_t lh = lv_font_get_line_height(font), size = LV_MIN(lv_obj_get_height(l), LV_MAX(1, h / lh) * lh);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(l, size);
    if (centre) lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

static void question_key(lv_obj_t *root, int32_t x, int32_t y, int32_t w, int32_t h, const char *text, uint32_t color,
                         int action, bool live) {
    lv_obj_t *o = panel_card(root, x, y, w, h);
    if (color != COLOR_TILE) {
        lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    }
    lv_obj_set_style_bg_color(o, pressed_card(color), LV_STATE_PRESSED);
    int32_t pad = ui.m.gap / 2;
    lv_obj_center(wrapped(o, text, lv_color_hex(color == COLOR_TILE ? COLOR_TEXT : COLOR_TEXT_LIGHT), w - 2 * pad, h - 2 * pad, true));
    if (deck_question_waiting(ui.deck) && action != deckpult_v0_QuestionAction_QUESTION_ACTION_CLOSE)
        lv_obj_set_style_opa(o, LV_OPA_40, 0);
    question_touch(o, action, live);
}

static void question_back(lv_obj_t *root, int32_t x, int32_t y, int32_t w, int32_t h, const char *text, bool live) {
    lv_obj_t *o = panel_card(root, x, y, w, h);
    lv_obj_set_style_bg_color(o, pressed_card(COLOR_TILE), LV_STATE_PRESSED);
    int32_t lh = lv_font_get_line_height(ui.m.text), sh = lv_font_get_line_height(ui.m.icon);
    bool name = text[0] && h >= lh + sh + 4;
    lv_obj_align(label(o, LV_SYMBOL_LEFT, ui.m.icon, lv_color_hex(deck_theme->accent)), LV_ALIGN_CENTER, 0, name ? -(lh + 2) / 2 : 0);
    if (name) {
        lv_obj_t *l = line_of(o, text, ui.m.text, lv_color_hex(COLOR_TEXT), w - 4);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, (sh + 2) / 2);
    }
    question_touch(o, deckpult_v0_QuestionAction_QUESTION_ACTION_CLOSE, live);
}

// The question itself. `next`: the screen has no room for a key of its own, so the card leads to the next question.
static void question_card(lv_obj_t *root, int32_t x, int32_t y, int32_t w, int32_t h, const deckpult_v0_Question *q,
                          bool next, bool live) {
    lv_obj_t *o = panel_card(root, x, y, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(deck_theme->question), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(deck_theme->question_edge), 0);
    lv_obj_set_style_border_width(o, LV_MAX(2, ui.m.outline / 2), 0);
    int32_t pad = ui.m.gap, lh = lv_font_get_line_height(ui.m.text), top = pad * 2 / 5, arrow = next ? 2 * lh : 0;
    lv_obj_t *from = line_of(o, q->source, ui.m.text, lv_color_hex(deck_theme->question_text), w - 2 * pad - arrow);
    lv_obj_align(from, LV_ALIGN_TOP_LEFT, pad, top);
    if (next) {
        lv_obj_align(label(o, LV_SYMBOL_RIGHT, ui.m.status, lv_color_hex(deck_theme->question_text)), LV_ALIGN_TOP_RIGHT, -pad, top);
        lv_obj_set_style_bg_color(o, pressed_card(deck_theme->question), LV_STATE_PRESSED);
        question_touch(o, deckpult_v0_QuestionAction_QUESTION_ACTION_NEXT, live);
    }
    int32_t room = h - 2 * top - lh - 2;
    lv_obj_t *text = wrapped(o, q->text, lv_color_hex(COLOR_TEXT), w - 2 * pad, room, false);
    lv_obj_align(text, LV_ALIGN_TOP_LEFT, pad, top + lh + 2 + (room - lv_obj_get_style_height(text, 0)) / 2);
}

static void build_question(lv_obj_t *root, bool live) {
    enum { GREEN = 0x2e9d5b, GREY = 0x3b4350, BLUE = 0x2563eb };
    enum {
        FIRST = deckpult_v0_QuestionAction_QUESTION_ACTION_FIRST,
        SECOND = deckpult_v0_QuestionAction_QUESTION_ACTION_SECOND,
        OPEN = deckpult_v0_QuestionAction_QUESTION_ACTION_OPEN,
        NEXT = deckpult_v0_QuestionAction_QUESTION_ACTION_NEXT,
    };
    const deckpult_v0_Question *q = deck_question(ui.deck);
    if (!q) return;
    int32_t W = ui.cfg.width, H = ui.cfg.height, gap = ui.m.gap, n = q->answers_count;
    bool next = q->next[0], open = n == 0 && q->open[0];
    if (!ui.cfg.round && W > H) {
        int32_t cols = W * 10 >= H * 16 ? 5 : 4, rows = 3;
        int32_t s = LV_MIN((W - 2 * ui.m.pad - (cols - 1) * gap) / cols, (H - ui.m.bar_h - ui.m.pad - (rows - 1) * gap) / rows);
        int32_t gw = cols * s + (cols - 1) * gap, gh = rows * s + (rows - 1) * gap, d = 2 * s + gap, step = s + gap;
        int32_t x = (W - gw) / 2, y = ui.m.bar_h + (H - ui.m.bar_h - ui.m.pad - gh) / 2;
        status_bar_in(root, q->title, x, -1, live);
        side_strips_in(root, x, y, gh, live);
        question_back(root, x, y, s, s, q->back, live);
        question_card(root, x + step, y, gw - step, s, q, next && cols == 4, live);
        int32_t keys = 4 * s + 3 * gap;
        if (open) question_key(root, x, y + step, keys, d, q->open, BLUE, OPEN, live);
        if (n > 0) question_key(root, x, y + step, n > 1 ? d : keys, d, q->answers[0], GREEN, FIRST, live);
        if (n > 1) question_key(root, x + 2 * step, y + step, d, d, q->answers[1], GREY, SECOND, live);
        if (next && cols == 5) question_key(root, x + 4 * step, y + step, s, s, q->next, COLOR_TILE, NEXT, live);
        return;
    }
    int32_t w = W - 2 * ui.m.pad, h = H - ui.m.bar_h - ui.m.pad, y = ui.m.bar_h, x;
    if (ui.cfg.round) {
        w = h = LV_MIN(W, H) * 7 / 10;
        y = (H - h) / 2;
    } else {
        status_bar_in(root, q->title, ui.m.pad, -1, live);
    }
    x = (W - w) / 2;
    int32_t row = ui.cfg.round ? h / 5 : h / 6, card = ui.cfg.round ? h * 45 / 100 : h / 3;  // the last row; the question
    int32_t keys = h - card - row - 2 * gap, half = (w - gap) / 2;
    question_card(root, x, y, w, card, q, false, live);
    int32_t ky = y + card + gap, by = y + h - row;
    if (open) question_key(root, x, ky, w, keys, q->open, BLUE, OPEN, live);
    if (n > 0) question_key(root, x, ky, n > 1 ? half : w, keys, q->answers[0], GREEN, FIRST, live);
    if (n > 1) question_key(root, x + half + gap, ky, half, keys, q->answers[1], GREY, SECOND, live);
    question_back(root, x, by, next ? half : w, row, q->back, live);
    if (next) question_key(root, x + half + gap, by, half, row, q->next, COLOR_TILE, NEXT, live);
}

bool deck_ui_question_center(const char *key, int32_t *x, int32_t *y) {
    static const char *const k_names[] = {"", "first", "second", "open", "next", "back"};
    for (size_t i = 1; i < sizeof(k_names) / sizeof(k_names[0]); i++) {
        if (!ui.question_keys[i] || strcmp(k_names[i], key) != 0) continue;
        lv_obj_update_layout(ui.screen);
        lv_area_t a;
        lv_obj_get_coords(ui.question_keys[i], &a);
        *x = (a.x1 + a.x2) / 2;
        *y = (a.y1 + a.y2) / 2;
        return true;
    }
    return false;
}

static void build_panel_in(lv_obj_t *root, int32_t panel, bool live) {
    if (panel == PANEL_QUESTION) {
        build_question(root, live);
        return;
    }
    int32_t w = ui.cfg.width - 2 * ui.m.pad, h = ui.cfg.height - 2 * ui.m.pad;
    if (ui.cfg.round) w = h = LV_MIN(ui.cfg.width, ui.cfg.height) * 7 / 10;  // the inscribed square
    int32_t x = (ui.cfg.width - w) / 2, y = (ui.cfg.height - h) / 2;
    if (panel == PANEL_WEATHER) build_weather(root, x, y, w, h);
    else build_pages(root, x, y, w, h, live);
}

const char *deck_ui_panel(void) {
    return ui.panel == PANEL_WEATHER    ? "weather"
           : ui.panel == PANEL_PAGES    ? "pages"
           : ui.panel == PANEL_QUESTION ? "question"
                                        : "";
}

bool deck_ui_panel_center(const char *page_id, int32_t *x, int32_t *y) {
    const deck_manifest_t *man = deck_manifest(ui.deck);
    for (uint16_t i = 0; i < man->page_count && i < DECK_MAX_PAGES; i++) {
        if (!ui.page_buttons[i] || strcmp(man->page_ids[i], page_id) != 0) continue;
        lv_obj_update_layout(ui.screen);
        lv_area_t a;
        lv_obj_get_coords(ui.page_buttons[i], &a);
        *x = (a.x1 + a.x2) / 2;
        *y = (a.y1 + a.y2) / 2;
        return true;
    }
    return false;
}

static void build_page_contents(lv_obj_t *root, const deckpult_v0_Page *page, uint16_t page_index, bool live) {
    if (is_panel(page_index)) {
        build_panel_in(root, page_index, live);
        return;
    }
    switch (deck_page_mode(ui.deck, page)) {
        case deckpult_v0_PageMode_PAGE_MODE_RING: build_ring_in(root, page, page_index, live); break;
        case deckpult_v0_PageMode_PAGE_MODE_CAROUSEL: build_carousel_in(root, page, page_index, live); break;
        case deckpult_v0_PageMode_PAGE_MODE_SINGLE_WIDGET: build_single_in(root, page, page_index, live); break;
        default: build_grid_in(root, page, page_index, live); break;
    }
}

// Turns the display as the active layout wants it. The display driver adapts in LV_EVENT_RESOLUTION_CHANGED and may
// refuse by turning back, so the size is read back from the display.
static void apply_rotation(void) {
    lv_display_t *display = lv_obj_get_display(ui.screen);
    lv_display_rotation_t want = (lv_display_rotation_t)(deck_rotation(ui.deck) / 90);
    if (want != lv_display_get_rotation(display)) lv_display_set_rotation(display, want);
    ui.cfg.width = lv_display_get_horizontal_resolution(display);
    ui.cfg.height = lv_display_get_vertical_resolution(display);
    link_ui_resized(ui.cfg.width, ui.cfg.height);
}

// ---- 60 FPS Snapshot Cross-Slide / Fade Compositor (PSRAM boards + simulator) -------------------------------------
// During a page switch, widgets do not change: capturing the old and new screens once into display-format RGB565
// buffers in PSRAM lets LVGL animate two flat images via raw memcpy (~13 ms/frame at 60 MHz QSPI = 60 FPS).
// Boards without PSRAM (ESP32-C3) return NULL from snap_alloc() and fall back to lightweight widget animations.

typedef struct {
    uint8_t *pixels;
    size_t cap;
    lv_draw_buf_t buf;
    int32_t w, h;
    int32_t page_idx;
    bool valid;
} page_snap_t;

static page_snap_t s_snaps[2];
static uint8_t s_snap_cur;

static uint8_t *snap_alloc(size_t bytes) {
#if defined(ESP_PLATFORM)
    return (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return (uint8_t *)malloc(bytes);
#endif
}

static void snaps_free(void) {
    for (int i = 0; i < 2; i++) {
        if (s_snaps[i].pixels) {
            lv_image_cache_drop(&s_snaps[i].buf);
            free(s_snaps[i].pixels);
        }
        memset(&s_snaps[i], 0, sizeof(s_snaps[i]));
        s_snaps[i].page_idx = -1;
    }
    s_snap_cur = 0;
}

static void snaps_invalidate(void) {
    s_snaps[0].valid = false;
    s_snaps[0].page_idx = -1;
    s_snaps[1].valid = false;
    s_snaps[1].page_idx = -1;
}

static bool snap_capture_obj(page_snap_t *s, lv_obj_t *obj, int32_t page_idx) {
#if LV_USE_SNAPSHOT
    int32_t w = ui.cfg.width, h = ui.cfg.height;
    if (!obj || !ui.screen || w <= 0 || h <= 0) return false;
    size_t bytes = (size_t)w * (size_t)h * 2u;
    if (s->cap < bytes) {
        if (s->pixels) {
            lv_image_cache_drop(&s->buf);
            free(s->pixels);
        }
        s->pixels = snap_alloc(bytes);
        s->cap = s->pixels ? bytes : 0;
        if (!s->pixels) {
            s->valid = false;
            s->page_idx = -1;
            return false;
        }
    }
    lv_image_cache_drop(&s->buf);
    lv_draw_buf_init(&s->buf, (uint32_t)w, (uint32_t)h, LV_COLOR_FORMAT_RGB565, (uint32_t)w * 2u, s->pixels,
                     (uint32_t)bytes);
    PERF_BEGIN(PERF_SPAN_CAPTURE);
    lv_obj_update_layout(obj);
    lv_result_t res = lv_snapshot_take_to_draw_buf(obj, LV_COLOR_FORMAT_RGB565, &s->buf);
    if (res != LV_RESULT_OK) {
        PERF_END(PERF_SPAN_CAPTURE);
        s->valid = false;
        s->page_idx = -1;
        return false;
    }
    // Pre-swap bytes once if the display expects RGB565_SWAPPED so animation frames blit with raw memcpy.
    lv_display_t *disp = lv_obj_get_display(ui.screen);
    if (disp && lv_display_get_color_format(disp) == LV_COLOR_FORMAT_RGB565_SWAPPED) {
        uint32_t *p = (uint32_t *)s->pixels;
        size_t px_count = (size_t)w * (size_t)h;
        size_t words = px_count / 2u;
        for (size_t i = 0; i < words; i++) {
            uint32_t v = p[i];
            p[i] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
        }
        if (px_count & 1u) {
            uint16_t *last = (uint16_t *)s->pixels + px_count - 1u;
            *last = (uint16_t)((*last >> 8) | (*last << 8));
        }
        s->buf.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    }
    s->w = w;
    s->h = h;
    s->page_idx = page_idx;
    s->valid = true;
    PERF_END(PERF_SPAN_CAPTURE);
    return true;
#else
    (void)s;
    (void)obj;
    (void)page_idx;
    return false;
#endif
}

static bool snap_capture_screen(page_snap_t *s) {
    if (!ui.screen) return false;
    bool overlay_vis = ui.trans_overlay && !lv_obj_is_hidden(ui.trans_overlay);
    if (overlay_vis) lv_obj_set_hidden(ui.trans_overlay, true);
    if (ui.wallpaper_layer) lv_obj_set_hidden(ui.wallpaper_layer, false);
    if (ui.page_root) lv_obj_set_hidden(ui.page_root, false);
    bool ok = snap_capture_obj(s, ui.screen, (int32_t)shown_index());
    if (overlay_vis) lv_obj_set_hidden(ui.trans_overlay, false);
    return ok;
}

static bool snap_capture_preview_page(page_snap_t *s, uint16_t page_index) {
#if LV_USE_SNAPSHOT
    if (s->valid && s->w == ui.cfg.width && s->h == ui.cfg.height && s->page_idx == (int32_t)page_index) return true;
    deckpult_v0_Page preview = deckpult_v0_Page_init_zero;
    if (!is_panel(page_index) && !deck_load_page_preview(ui.deck, page_index, &preview)) return false;

    lv_obj_t *wrap = plain_obj(ui.screen);
    lv_obj_set_size(wrap, ui.cfg.width, ui.cfg.height);
    lv_obj_set_pos(wrap, 0, 0);
    lv_obj_set_style_bg_color(wrap, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(wrap, LV_OPA_COVER, 0);

    if (ui.has_wallpaper) {
        const lv_image_dsc_t *wp_img = deck_wallpaper_image();
        if (wp_img) {
            lv_obj_t *bg = lv_image_create(wrap);
            lv_obj_remove_style_all(bg);
            lv_obj_set_clickable(bg, false);
            lv_obj_set_size(bg, ui.cfg.width, ui.cfg.height);
            lv_obj_set_pos(bg, 0, 0);
            lv_image_set_src(bg, wp_img);
        }
    }

    build_page_contents(wrap, &preview, page_index, false);
    bool ok = snap_capture_obj(s, wrap, (int32_t)page_index);
    lv_obj_delete(wrap);
    pb_release(deckpult_v0_Page_fields, &preview);
    return ok;
#else
    (void)s;
    (void)page_index;
    return false;
#endif
}

static void snap_idle_timer_cb(lv_timer_t *t) {
    (void)t;
    ui.snap_timer = NULL;
    if (!ui.trans_overlay && ui.page_root && !ui.sleeping) {
        snap_capture_screen(&s_snaps[s_snap_cur]);
    }
}

static void schedule_snap_capture(void) {
    if (ui.pres) return;  // pictures come from the page cache (prep_timer_cb), never from a full snapshot
    if (ui.snap_timer) {
        lv_timer_delete(ui.snap_timer);
        ui.snap_timer = NULL;
    }
    if (!ui.screen) return;
    ui.snap_timer = lv_timer_create(snap_idle_timer_cb, 60, NULL);
    if (ui.snap_timer) lv_timer_set_repeat_count(ui.snap_timer, 1);
}

// ---- Page presenter glue -------------------------------------------------------------------------------------------
// Pictures of the current page and of the pages a swipe can reach are kept in PSRAM (slots owned by the display driver,
// bookkeeping in pagecache_t). They are prepared one small piece per timer pass while nothing is touched, so a drag never
// renders a page. During a drag or settle the driver's presenter task moves two pictures; LVGL is idle (it only keeps
// the real page up to date in the frame buffer, ready for the hand-back).

enum { PREP_NONE, PREP_SCREEN, PREP_PREVIEW };
#define PREP_BAND_ROWS 24
#define PREP_SCREEN_PIECES 4
enum { GROW_OPEN_MS = 340, GROW_CLOSE_MS = 300, GROW_WAIT_MS = 500 };
#define PRES_IDLE_MS 150  // no touch for this long before pictures are prepared

static void rebuild(void *arg);

// The page switch itself (flash read of the new page, link traffic to the host) waits until the animation is over: a
// flash read stops the cache of the other core, which would stall the presenter's frames.
static void pres_apply_pending(void) {
    if (!ui.pres_pending_dir) return;
    deckpult_v0_SwipeDirection dir = ui.pres_pending_dir;
    ui.pres_pending_dir = deckpult_v0_SwipeDirection_SWIPE_DIRECTION_UNSPECIFIED;
    ui.suppress_next_anim = true;
    (void)swipe_commit(dir);
    (void)deck_take_trans_dir(ui.deck);
}

static void prep_reset(void) {
    if (ui.prep.scr) lv_obj_delete(ui.prep.scr);
    if (ui.prep.preview) {
        pb_release(deckpult_v0_Page_fields, ui.prep.preview);
        free(ui.prep.preview);
    }
    memset(&ui.prep, 0, sizeof(ui.prep));
    ui.prep.page = -1;
    ui.prep.slot = -1;
}

// Pictures that no longer match. A preparation in progress for such a page starts over: its pieces are counted by the
// page cache, so dropping the picture alone would let the two counts drift apart.
static void pic_drop(int32_t page) {
    if (!ui.pres || page < 0) return;
    if (page < PC_MAX_PAGES) ui.pic_late[page] = 0;
    if (ui.prep.page == page) prep_reset();
    pc_invalidate_page(&ui.pc, (int16_t)page);
}

// Another page's tile has a new value. A page of levels gets one every few seconds: without a pause its picture would
// hardly ever be there when the folder opens. An old value in the animation is right again when it is over.
static void pic_drop_later(int32_t page) {
    if (!ui.pres || page < 0 || page >= PC_MAX_PAGES) return;
    if (ui.prep.page == page || pc_get(&ui.pc, (int16_t)page) < 0) pic_drop(page);
    else if (!ui.pic_late[page]) ui.pic_late[page] = LV_MAX(1u, lv_tick_get());
}

static void pic_drop_late(void) {
    enum { LATE_MS = 15000 };
    for (int32_t i = 0; i < PC_MAX_PAGES; i++)
        if (ui.pic_late[i] && lv_tick_elaps(ui.pic_late[i]) >= LATE_MS) pic_drop(i);
}

static void pic_drop_all(void) {
    if (!ui.pres) return;
    prep_reset();
    pc_invalidate_all(&ui.pc);
    memset(ui.pic_late, 0, sizeof(ui.pic_late));
}

static void pic_drop_shown(void) { pic_drop((int32_t)shown_index()); }

// The carousel came to rest at another card: the page looks different without the deck having changed.
static void carousel_scrolled(lv_event_t *e) {
    (void)e;
    pic_drop_shown();
}

static int prep_bands(void) { return (ui.cfg.height + PREP_BAND_ROWS - 1) / PREP_BAND_ROWS; }

// Pages worth having a picture of, most important first: this one, then where a swipe goes, then folders.
static int prep_want(int16_t *want, int max) {
    int n = 0;
    int16_t cur = (int16_t)shown_index();
    want[n++] = cur;
    int back = ui.panel ? -1 : deck_back_page(ui.deck);  // a folder is left by going back
    if (back >= 0 && back != cur && back < PC_MAX_PAGES && n < max) want[n++] = (int16_t)back;
    for (int d = deckpult_v0_SwipeDirection_SWIPE_DIRECTION_LEFT; d <= deckpult_v0_SwipeDirection_SWIPE_DIRECTION_DOWN; d++) {
        int32_t t = -1;
        swipe_preview((deckpult_v0_SwipeDirection)d, &t);
        bool dup = false;
        for (int i = 0; i < n; i++) dup |= want[i] == t;
        if (t >= 0 && t < PC_MAX_PAGES && !dup && n < max) want[n++] = (int16_t)t;
    }
    const deckpult_v0_Page *pg = ui.panel ? NULL : deck_current_page(ui.deck);
    const deck_manifest_t *man = deck_manifest(ui.deck);
    for (pb_size_t i = 0; pg && i < pg->tiles_count && n < max; i++) {
        const deckpult_v0_Tile *t = &pg->tiles[i];
        if (t->kind != deckpult_v0_TileKind_TILE_KIND_FOLDER || !t->target_page_id[0]) continue;
        for (uint16_t k = 0; k < man->page_count && k < PC_MAX_PAGES; k++) {
            if (strcmp(man->page_ids[k], t->target_page_id) != 0) continue;
            bool dup = false;
            for (int j = 0; j < n; j++) dup |= want[j] == (int16_t)k;
            if (!dup) want[n++] = (int16_t)k;
        }
    }
    return n;
}

static bool prep_start(int32_t page) {
    int16_t want[PC_MAX_SLOTS];
    int n = prep_want(want, ui.pres->pic_slots);
    prep_reset();
    int slot = pc_acquire(&ui.pc, (int16_t)page, want, n);
    if (slot < 0) return false;
    ui.prep.page = page;
    ui.prep.slot = slot;
    ui.prep.step = 0;
    if (page == (int32_t)shown_index()) {
        ui.prep.kind = PREP_SCREEN;
        ui.prep.pieces = PREP_SCREEN_PIECES;
    } else {
        ui.prep.kind = PREP_PREVIEW;
        ui.prep.pieces = prep_bands();
    }
    return true;
}

// Builds the hidden copy of a page (not on the active screen, so LVGL never draws it).
static bool prep_build_preview(void) {
    int32_t w = ui.cfg.width, h = ui.cfg.height;
    size_t bytes = (size_t)w * PREP_BAND_ROWS * 2u;
    if (ui.band_cap < bytes) {
        free(ui.band_px);
        ui.band_px = snap_alloc(bytes);
        ui.band_cap = ui.band_px ? bytes : 0;
        if (!ui.band_px) return false;
    }
    ui.prep.preview = (deckpult_v0_Page *)calloc(1, sizeof(deckpult_v0_Page));
    if (!ui.prep.preview) return false;
    if (!is_panel(ui.prep.page) && !deck_load_page_preview(ui.deck, (uint16_t)ui.prep.page, ui.prep.preview)) return false;
    ui.prep.scr = lv_obj_create(NULL);
    lv_obj_set_size(ui.prep.scr, w, h);
    ui.prep.clip = plain_obj(ui.prep.scr);
    lv_obj_set_size(ui.prep.clip, w, PREP_BAND_ROWS);
    lv_obj_set_pos(ui.prep.clip, 0, 0);
    ui.prep.wrap = plain_obj(ui.prep.clip);
    lv_obj_set_size(ui.prep.wrap, w, h);
    lv_obj_set_pos(ui.prep.wrap, 0, 0);
    lv_obj_set_style_bg_color(ui.prep.wrap, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(ui.prep.wrap, LV_OPA_COVER, 0);
    if (ui.has_wallpaper) {
        const lv_image_dsc_t *wp_img = deck_wallpaper_image();
        if (wp_img) {
            lv_obj_t *bg = lv_image_create(ui.prep.wrap);
            lv_obj_remove_style_all(bg);
            lv_obj_set_clickable(bg, false);
            lv_obj_set_size(bg, w, h);
            lv_obj_set_pos(bg, 0, 0);
            lv_image_set_src(bg, wp_img);
        }
    }
    build_page_contents(ui.prep.wrap, ui.prep.preview, (uint16_t)ui.prep.page, false);
    lv_obj_update_layout(ui.prep.scr);
    return true;
}

// One piece of the picture being prepared. Returns true when the picture is complete.
static bool prep_piece(void) {
    if (ui.prep.page < 0) return false;
    bool done = false;
    uint32_t now = lv_tick_get();
    if (ui.prep.kind == PREP_SCREEN) {
        if (!ui.pres->screen_clean()) {  // the frame buffer is not the screen yet (or changed under us): start over
            if (ui.prep.step) ui.prep.step = 0, pc_acquire(&ui.pc, (int16_t)ui.prep.page, NULL, 0);
            return false;
        }
        ui.pres->pic_from_screen(ui.prep.slot, ui.prep.step, ui.prep.pieces);
        ui.prep.step++;
        done = pc_piece_done(&ui.pc, ui.prep.slot, ui.prep.pieces, now);
    } else {
        if (!ui.prep.scr) {
            if (!prep_build_preview()) {
                prep_reset();
                return false;
            }
            return false;  // building the page was this pass's piece
        }
        int band = ui.prep.step;
        int32_t w = ui.cfg.width, h = ui.cfg.height;
        int32_t y0 = band * PREP_BAND_ROWS;
        int32_t bh = h - y0 < PREP_BAND_ROWS ? h - y0 : PREP_BAND_ROWS;
        lv_obj_set_size(ui.prep.clip, w, bh);
        lv_obj_set_pos(ui.prep.wrap, 0, -y0);
        lv_obj_update_layout(ui.prep.clip);
        lv_draw_buf_init(&ui.band, (uint32_t)w, (uint32_t)bh, LV_COLOR_FORMAT_RGB565, (uint32_t)w * 2u, ui.band_px,
                         (uint32_t)ui.band_cap);
        PERF_BEGIN(PERF_SPAN_CAPTURE);
        lv_result_t res = lv_snapshot_take_to_draw_buf(ui.prep.clip, LV_COLOR_FORMAT_RGB565, &ui.band);
        PERF_END(PERF_SPAN_CAPTURE);
        if (res != LV_RESULT_OK) {
            prep_reset();
            return false;
        }
        lv_area_t area = {0, y0, w - 1, y0 + bh - 1};
        ui.pres->pic_put(ui.prep.slot, &area, ui.band_px, w);
        ui.prep.step++;
        done = pc_piece_done(&ui.pc, ui.prep.slot, ui.prep.pieces, now);
    }
    if (done) prep_reset();
    return done;
}

// Makes sure the picture of `page` is being prepared and does one piece of it. True when complete.
static bool prep_piece_for(int32_t page) {
    if (pc_get(&ui.pc, (int16_t)page) >= 0) return true;
    if (ui.prep.page != page && !prep_start(page)) return false;
    return prep_piece();
}

static bool pres_input_idle(void) {
    return !ui.pres_on && !ui.drag_active && !ui.swipe_tracking && !ui.side.pressed && !ui.sleeping && !ui.trans_overlay &&
           lv_display_get_inactive_time(NULL) >= PRES_IDLE_MS;
}

#if DECKPULT_PERF
// What the finger notices beside the frame rate, in ms: how long a page stays deaf after the settle, how long a release
// waited for a picture, how long until the pictures around the new page are ready.
static struct {
    uint32_t deaf, deaf_max, moves, wait_max, waits, ready_max, no_picture, shown_ms;
    bool preparing;
} s_feel;

static void feel_ready(void) {
    if (!s_feel.preparing) return;
    int16_t want[PC_MAX_SLOTS];
    int n = prep_want(want, ui.pres->pic_slots);
    for (int i = 0; i < n; i++)
        if (pc_get(&ui.pc, want[i]) < 0) return;
    s_feel.preparing = false;
    uint32_t ms = lv_tick_elaps(s_feel.shown_ms);
    if (ms > s_feel.ready_max) s_feel.ready_max = ms;
    deck_log("feel: %lu moves; deaf after it %lu ms, at most %lu; pictures ready after %lu ms, at most %lu; "
             "%lu releases waited, at most %lu ms; %lu drags without a picture",
             (unsigned long)s_feel.moves, (unsigned long)s_feel.deaf, (unsigned long)s_feel.deaf_max, (unsigned long)ms,
             (unsigned long)s_feel.ready_max, (unsigned long)s_feel.waits, (unsigned long)s_feel.wait_max,
             (unsigned long)s_feel.no_picture);
}

static void feel_shown(void) {
    s_feel.moves++;
    s_feel.deaf = ui.pres_hold_wait ? lv_tick_elaps(ui.pres_hold_ms) : 0;
    if (s_feel.deaf > s_feel.deaf_max) s_feel.deaf_max = s_feel.deaf;
    s_feel.shown_ms = lv_tick_get();
    s_feel.preparing = true;
}

static void feel_release(uint32_t since) {
    uint32_t ms = lv_tick_elaps(since);
    s_feel.waits++;
    if (ms > s_feel.wait_max) s_feel.wait_max = ms;
}
#endif

static void prep_timer_cb(lv_timer_t *t) {
    (void)t;
#ifdef DECKPULT_PRES_NO_PREFETCH  // test build: every drag starts with no picture ready (the slow path)
    return;
#endif
    if (!ui.pres || !pres_input_idle() || ui.rebuild_pending || lv_anim_count_running()) return;
    pic_drop_late();
#if DECKPULT_PERF
    feel_ready();
#endif
    // The shown page's picture is copied from the screen: not while a hint or the pairing code lies over it.
    if (link_ui_hint_visible() || link_ui_pairing_visible()) return;
    if (ui.prep.page < 0) {
        int16_t want[PC_MAX_SLOTS];
        int n = prep_want(want, ui.pres->pic_slots);
        int next = pc_next_missing(&ui.pc, want, n, lv_tick_get());
        if (next < 0 || !prep_start(next)) return;
    }
    prep_piece();
}

static void pres_block_enable(bool on) {
    if (ui.pres_block) lv_obj_set_clickable(ui.pres_block, on);
}

static void build_page(void);

static void pres_finish_now(void) {
    if (!ui.pres_on) return;
#if DECKPULT_PERF
    feel_shown();
#endif
    pres_apply_pending();
    if (ui.grow_early) {  // the picture stays until the real page is drawn
        deck_press_cancel(ui.deck);
        build_page();
        lv_refr_now(lv_obj_get_display(ui.screen));
    }
    ui.pres->finish();
    ui.pres_on = false;
    ui.grow_wait = false;
    if (ui.grow_shot >= 0) pic_drop(ui.grow_shot);
    ui.grow_shot = -1;
    ui.pres_hold_wait = false;
    pres_block_enable(false);
    PERF_EVENT(PERF_EV_SETTLE_DONE);
    if (ui.pres_timer) {
        lv_timer_delete(ui.pres_timer);
        ui.pres_timer = NULL;
    }
    ui.pres_committing = false;
    // The picture of the page now shown may have come from its preview; take the real one from the screen when idle.
    int16_t cur = (int16_t)shown_index();
    pic_drop(cur);
    if (cur >= 0 && cur < PC_MAX_PAGES) ui.pc.retry_at_ms[cur] = 0;
}

static void pres_grow(int slot_new);

// Copies the frame buffer into the picture of `page`. -1 = no slot.
static int pic_shoot(int16_t page, const int16_t *keep, int nkeep) {
    if (ui.prep.page >= 0) prep_reset();
    int slot = pc_acquire(&ui.pc, page, keep, nkeep);
    for (int i = 0; slot >= 0 && i < PREP_SCREEN_PIECES; i++) {
        ui.pres->pic_from_screen(slot, i, PREP_SCREEN_PIECES);
        pc_piece_done(&ui.pc, slot, PREP_SCREEN_PIECES, lv_tick_get());
    }
    return slot;
}

static void pres_timer_cb(lv_timer_t *t) {
    (void)t;
    if (!ui.pres_on) return;
    if (ui.grow_wait) {
        if (ui.pres->screen_clean()) {
            int16_t keep[] = {(int16_t)shown_index(), (int16_t)ui.prev_page_idx};
            int slot = pic_shoot(keep[0], keep, 2);
            ui.grow_wait = false;
            if (slot >= 0) pres_grow(slot);
            else pres_finish_now();
        } else if (lv_tick_elaps(ui.grow_wait_ms) > GROW_WAIT_MS) {
            pres_finish_now();
        }
        return;
    }
    int32_t off, vel;
    if (ui.pres->state(&off, &vel) != DECK_PRES_PHASE_HOLD) return;  // finger still on it, or still settling
    if (!ui.pres_hold_wait) {
        ui.pres_hold_wait = true;
        ui.pres_hold_ms = lv_tick_get();
    }
    // The animation is over and its last frame stays on the panel. Build the real page now (unless a finger is on the
    // screen: a new drag may continue from the pictures), and hand back once LVGL has drawn it.
    bool touching = ui.swipe_tracking || ui.drag_active;
    if (touching) {
        ui.pres_hold_ms = lv_tick_get();
        return;
    }
    if (ui.pres_pending_dir) {
        pres_apply_pending();
        return;
    }
    if (ui.rebuild_pending) {
        rebuild(NULL);
        return;
    }
    if (!ui.pres->screen_clean() && lv_tick_elaps(ui.pres_hold_ms) < 1000) return;
    pres_finish_now();
}

static void pres_start_timer(void) {
    if (!ui.pres_timer) ui.pres_timer = lv_timer_create(pres_timer_cb, 8, NULL);
}

static deck_pres_mode_t pres_mode_of(deckpult_v0_PageTransition m) {
    if (m == deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM) return DECK_PRES_ZOOM;
    if (m == deckpult_v0_PageTransition_PAGE_TRANSITION_FADE) return DECK_PRES_FADE;
    return DECK_PRES_SLIDE;
}

static deck_pres_view_t pres_view(bool horiz, int32_t off, bool has_new) {
    deck_pres_view_t v;
    v.mode = ui.pres_mode;
    v.horiz = horiz;
    v.off = off;
    v.has_new = has_new;
    v.turns = (int)lv_display_get_rotation(lv_obj_get_display(ui.screen));
    v.from = ui.grow_from;
    v.shrink = !ui.grow_open;
    return v;
}

static void pres_set_mode(void) {
    deckpult_v0_PageTransition mode = deck_transition(ui.deck);
    ui.pres_mode = pres_mode_of(mode);
    ui.trans_mode = mode == deckpult_v0_PageTransition_PAGE_TRANSITION_UNSPECIFIED
                        ? deckpult_v0_PageTransition_PAGE_TRANSITION_SLIDE
                        : mode;
}

// A new drag while the presenter still shows the end of the last swipe: continue from the current page's picture.
static bool pres_rebase(void) {
    pres_apply_pending();  // the page the new drag starts from is the one the last swipe went to
    int slot = pc_get(&ui.pc, (int16_t)shown_index());
    if (slot < 0) return false;
    pres_set_mode();
    ui.pres_old_slot = slot;
    ui.pres_new_slot = -1;
    ui.pres_new_page = -1;
    ui.pres_hold_wait = false;
    deck_pres_view_t v = pres_view(ui.drag_horiz, 0, false);
    ui.pres->rebase(slot, &v);
    return true;
}

// Starts presenting a drag (finger down, offset 0). False = could not, use the overlay path.
static bool drag_start_presenter(void) {
    if (ui.pres_on) return false;
    if (ui.snap_timer) {
        lv_timer_delete(ui.snap_timer);
        ui.snap_timer = NULL;
    }
    int16_t cur = (int16_t)shown_index();
    int slot = pc_get(&ui.pc, cur);
#if DECKPULT_PERF
    if (slot < 0) s_feel.no_picture++;
#endif
    if (slot < 0) {
        // No picture of the screen yet (touched soon after a page change or a live value changed): copy the frame
        // buffer now, about 10 ms. A tile that is pressed down shows in it as pressed.
        if (ui.prep.page >= 0 && ui.prep.slot >= 0) prep_reset();
        slot = pc_acquire(&ui.pc, cur, &cur, 1);
        if (slot < 0) return false;
        if (lv_anim_count_running()) ui.moving_picture = cur;
        for (int i = 0; i < PREP_SCREEN_PIECES; i++) {
            ui.pres->pic_from_screen(slot, i, PREP_SCREEN_PIECES);
            pc_piece_done(&ui.pc, slot, PREP_SCREEN_PIECES, lv_tick_get());
        }
    }
    pres_set_mode();
    ui.pres_old_slot = slot;
    ui.pres_new_slot = -1;
    ui.pres_new_page = -1;
    ui.pres_committing = false;
    deck_pres_view_t v = pres_view(ui.drag_horiz, 0, false);
    ui.pres->start(slot, &v);
    ui.pres_on = true;
    pres_block_enable(true);
    pres_start_timer();
    return true;
}

static void pres_push_view(int32_t offset) {
    bool has_new = ui.drag_target_page >= 0 && ui.pres_new_slot >= 0;
    deck_pres_view_t v = pres_view(ui.drag_horiz, offset, has_new);
    ui.pres->set_view(&v, has_new ? ui.pres_new_slot : -1);
}

// The tile a folder grows out of, or shrinks back into, where it lies on the screen now.
static bool grow_from_tile(int index) {
    if (index < 0 || index >= (int)MAX_TILES || !ui.tiles[index]) return false;
    lv_obj_t *t = ui.tiles[index];
    lv_obj_update_layout(t);
    lv_area_t a;
    lv_obj_get_coords(t, &a);
    int32_t side = LV_MIN(lv_area_get_width(&a), lv_area_get_height(&a));
    int32_t radius = LV_MIN(lv_obj_get_style_radius(t, 0), side / 2);
    a.x1 = LV_MAX(a.x1, 0);  // a carousel may show only a part of it
    a.y1 = LV_MAX(a.y1, 0);
    a.x2 = LV_MIN(a.x2, ui.cfg.width - 1);
    a.y2 = LV_MIN(a.y2, ui.cfg.height - 1);
    if (lv_area_get_width(&a) < side / 2 || lv_area_get_height(&a) < side / 2) return false;
    ui.grow_from = (deck_pres_from_t){a.x1, a.y1, lv_area_get_width(&a), lv_area_get_height(&a), radius};
    return true;
}

static void grow_curve(deck_settle_t *c) {
    int32_t from = ui.grow_open ? 0 : DECK_PRES_GROW_END, to = DECK_PRES_GROW_END - from;
    uint32_t ms = ui.grow_open ? GROW_OPEN_MS : GROW_CLOSE_MS;
    deck_settle_init(c, from, to, (to - from) * 2000 / (int32_t)ms, ms, ms);
}

// Both pictures are there (`slot_new`: the page that is shown now): start moving.
static void pres_grow(int slot_new) {
    deck_settle_t c;
    grow_curve(&c);
    ui.pres_mode = DECK_PRES_GROW;
    ui.pres_new_slot = slot_new;
    ui.pres_new_page = (int32_t)shown_index();
    deck_pres_view_t v = pres_view(true, c.x0, true);
    ui.pres->set_view(&v, slot_new);
    ui.pres->settle(c.x1, (c.x1 - c.x0) * 2000 / (int32_t)c.dur_ms, c.dur_ms, c.dur_ms);
}

static bool start_presenter_grow(void) {
    if (!ui.pres || ui.pres_on || ui.prev_page_idx < 0) return false;
    int16_t keep[] = {(int16_t)shown_index(), (int16_t)ui.prev_page_idx};
    if (keep[0] == keep[1]) return false;
    int os = pc_get(&ui.pc, keep[1]);
    if (os < 0) {  // the new page is built, but not drawn yet: the frame buffer still shows the old one
        os = pic_shoot(keep[1], keep, 2);
        if (os < 0) return false;
        ui.grow_shot = keep[1];
    }
    ui.pres_mode = DECK_PRES_SLIDE;
    ui.pres_old_slot = os;
    ui.pres_new_slot = -1;
    ui.pres_new_page = -1;
    ui.pres_committing = false;
    ui.drag_horiz = true;
    deck_pres_view_t v = pres_view(true, 0, false);
    ui.pres->start(os, &v);
    ui.pres_on = true;
    pres_block_enable(true);
    pres_start_timer();
    int ns = pc_get(&ui.pc, keep[0]);
    ui.grow_wait = ns < 0;
    ui.grow_wait_ms = lv_tick_get();
    if (ns >= 0) pres_grow(ns);
    return true;
}

// Starts the animation before the new page is built, as after a swipe: building and drawing it takes the time of several
// frames, and drawing slows the presenter down. Only when its picture is there.
static bool start_grow_early(deck_trans_dir_t dir, int folder) {
    int32_t cur = (int32_t)shown_index();
    deckpult_v0_PageTransition mode = deck_transition(ui.deck);
    if (!ui.pres || ui.pres_on || ui.built_page_idx < 0 || cur == ui.built_page_idx || ui.panel || ui.panel_dir != DECK_TRANS_NONE ||
        (mode != deckpult_v0_PageTransition_PAGE_TRANSITION_UNSPECIFIED && mode != deckpult_v0_PageTransition_PAGE_TRANSITION_SLIDE) ||
        pc_get(&ui.pc, (int16_t)cur) < 0)
        return false;
    if (dir == DECK_TRANS_DOWN) {
        if (folder < 0 || ui.grow_last.folder != ui.built_page_idx || ui.grow_last.page != cur || ui.grow_last.tile != folder) return false;
        ui.grow_from = ui.grow_last.from;
    } else if (dir != DECK_TRANS_UP || !ui.grow) {
        return false;
    }
    ui.prev_page_idx = ui.built_page_idx;
    if (!start_presenter_grow()) return false;
    ui.grow_early = ui.rebuild_pending = true;
    return true;
}

// Programmatic page change (a tile opened a page, the host switched): move the pictures if both exist.
static bool start_presenter_transition(deck_trans_dir_t dir, deckpult_v0_PageTransition mode) {
    if (!ui.pres || ui.pres_on || ui.prev_page_idx < 0) return false;
    int16_t cur = (int16_t)shown_index();
    int os = pc_get(&ui.pc, (int16_t)ui.prev_page_idx), ns = pc_get(&ui.pc, cur);
    if (os < 0 || ns < 0 || os == ns) return false;
    ui.pres_mode = pres_mode_of(mode);
    bool horiz = dir == DECK_TRANS_LEFT || dir == DECK_TRANS_RIGHT;
    int32_t dim = horiz ? ui.cfg.width : ui.cfg.height;
    int32_t from = 0, to = (dir == DECK_TRANS_LEFT || dir == DECK_TRANS_UP) ? -dim : dim;
    uint32_t dur = 250;
    if (ui.pres_mode == DECK_PRES_ZOOM) {
        horiz = false;
        dim = ui.cfg.height;
        from = -dim / 4;
        to = -dim;
    } else if (ui.pres_mode == DECK_PRES_FADE) {
        dur = 210;
    }
    ui.pres_old_slot = os;
    ui.pres_new_slot = ns;
    ui.pres_new_page = cur;
    ui.pres_committing = false;
    ui.drag_horiz = horiz;
    deck_pres_view_t v = pres_view(horiz, from, true);
    ui.pres->start(os, &v);
    ui.pres->set_view(&v, ns);
    int32_t dist = to - from < 0 ? from - to : to - from;
    int32_t v0 = (int32_t)((int64_t)3000 * dist / dur) * (to < from ? -1 : 1);
    ui.pres->settle(to, v0, dur, dur);
    ui.pres_on = true;
    pres_block_enable(true);
    pres_start_timer();
    return true;
}

void deck_ui_set_presenter(const deck_presenter_ops_t *ops) { s_pres_ops = ops; }


static void anim_set_x(void *obj, int32_t v) { lv_obj_set_x((lv_obj_t *)obj, v); }
static void anim_set_y(void *obj, int32_t v) { lv_obj_set_y((lv_obj_t *)obj, v); }

static void trans_overlay_finish(void) {
    if (!ui.trans_overlay) return;
    PERF_EVENT(PERF_EV_SETTLE_DONE);
    lv_anim_delete(ui.trans_overlay, NULL);
    lv_obj_delete(ui.trans_overlay);
    ui.trans_overlay = NULL;
    ui.trans_old_img = NULL;
    ui.trans_new_img = NULL;
    if (ui.wallpaper_layer) lv_obj_set_hidden(ui.wallpaper_layer, false);
    if (ui.page_root) lv_obj_set_hidden(ui.page_root, false);
    if (ui.trans_committing) {
        // The new page's snapshot is now the active page's snapshot (0 ms capture cost on the next swipe).
        s_snap_cur = (uint8_t)(1 - s_snap_cur);
        ui.trans_committing = false;
    }
}

static void trans_overlay_anim_cb(void *arg, int32_t p) {
    (void)arg;
    if (!ui.trans_old_img || !ui.trans_new_img) return;
    int32_t w = ui.cfg.width, h = ui.cfg.height;
    if (ui.trans_mode == deckpult_v0_PageTransition_PAGE_TRANSITION_SLIDE) {
        int32_t dx = 0, dy = 0;
        switch (ui.trans_dir) {
            case DECK_TRANS_LEFT:
                dx = (w * p) / 1024;
                lv_obj_set_pos(ui.trans_old_img, -dx, 0);
                lv_obj_set_pos(ui.trans_new_img, w - dx, 0);
                break;
            case DECK_TRANS_RIGHT:
                dx = (w * p) / 1024;
                lv_obj_set_pos(ui.trans_old_img, dx, 0);
                lv_obj_set_pos(ui.trans_new_img, -w + dx, 0);
                break;
            case DECK_TRANS_UP:
                dy = (h * p) / 1024;
                lv_obj_set_pos(ui.trans_old_img, 0, -dy);
                lv_obj_set_pos(ui.trans_new_img, 0, h - dy);
                break;
            case DECK_TRANS_DOWN:
                dy = (h * p) / 1024;
                lv_obj_set_pos(ui.trans_old_img, 0, dy);
                lv_obj_set_pos(ui.trans_new_img, 0, -h + dy);
                break;
            default: break;
        }
    } else if (ui.trans_mode == deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM) {
        int32_t start_y = h * 75 / 100;
        int32_t y = start_y - (start_y * p) / 1024;
        lv_obj_set_pos(ui.trans_new_img, 0, y);
    } else if (ui.trans_mode == deckpult_v0_PageTransition_PAGE_TRANSITION_FADE) {
        lv_opa_t opa = (lv_opa_t)((p * 255) / 1024);
        lv_obj_set_style_image_opa(ui.trans_new_img, opa, 0);
    }
}

// Overlay path: the frame is composed as by the presenter and shown as one picture.
static void grow_overlay_cb(void *arg, int32_t ms) {
    (void)arg;
    if (!ui.trans_old_img) return;
    const page_snap_t *was = &s_snaps[s_snap_cur], *now = &s_snaps[1 - s_snap_cur];
    deck_pres_view_t v = {DECK_PRES_GROW, true, deck_settle_pos(&ui.grow_curve, (uint32_t)ms), true, 0, ui.grow_from, !ui.grow_open};
    deck_pres_frame_t f;
    deck_pres_layout(&f, &v, ui.cfg.width, ui.cfg.height, (const uint16_t *)was->pixels, (const uint16_t *)now->pixels, deck_theme_bg565());
    f.native = was->buf.header.cf == LV_COLOR_FORMAT_RGB565;
    deck_pres_compose(&f, (uint16_t *)ui.grow_px, 0, ui.cfg.height);
    lv_obj_invalidate(ui.trans_old_img);
}

static void trans_overlay_done_cb(lv_anim_t *a) {
    (void)a;
    trans_overlay_finish();
}

static void trans_overlay_finish_async(void *arg) {
    (void)arg;
    trans_overlay_finish();
}

static void trans_overlay_touch_cb(lv_event_t *e) {
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) lv_async_call(trans_overlay_finish_async, NULL);
}

// ---- Interactive 1-to-1 Finger-Tracked Swipes ----------------------------------------------------------------------

static void drag_apply_offset(int32_t offset) {
    ui.drag_offset = offset;
    int32_t w = ui.cfg.width, h = ui.cfg.height;
    int32_t dim = ui.drag_horiz ? w : h;
    if (dim <= 0) return;

    if (ui.pres_on) {
        pres_push_view(LV_CLAMP(-dim, offset, dim));
        return;
    }

    if (ui.trans_overlay && ui.trans_old_img) {
        if (ui.drag_target_page >= 0 && ui.trans_new_img && !lv_obj_is_hidden(ui.trans_new_img)) {
            int32_t off = LV_CLAMP(-dim, offset, dim);
            int32_t mag = off < 0 ? -off : off;
            if (ui.trans_mode == deckpult_v0_PageTransition_PAGE_TRANSITION_FADE) {
                lv_obj_set_pos(ui.trans_old_img, 0, 0);
                lv_obj_set_pos(ui.trans_new_img, 0, 0);
                lv_opa_t opa = (lv_opa_t)LV_CLAMP(0, (mag * 255) / dim, 255);
                lv_obj_set_style_image_opa(ui.trans_new_img, opa, 0);
            } else if (ui.trans_mode == deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM) {
                lv_obj_set_pos(ui.trans_old_img, 0, 0);
                lv_obj_set_style_image_opa(ui.trans_new_img, LV_OPA_COVER, 0);
                if (ui.drag_horiz) {
                    lv_obj_set_pos(ui.trans_new_img, off < 0 ? (w + off) : (-w + off), 0);
                } else {
                    lv_obj_set_pos(ui.trans_new_img, 0, off < 0 ? (h + off) : (-h + off));
                }
            } else {  // SLIDE (default) or NONE (live preview while dragging)
                lv_obj_set_style_image_opa(ui.trans_new_img, LV_OPA_COVER, 0);
                if (ui.drag_horiz) {
                    lv_obj_set_pos(ui.trans_old_img, off, 0);
                    lv_obj_set_pos(ui.trans_new_img, off < 0 ? (w + off) : (-w + off), 0);
                } else {
                    lv_obj_set_pos(ui.trans_old_img, 0, off);
                    lv_obj_set_pos(ui.trans_new_img, 0, off < 0 ? (h + off) : (-h + off));
                }
            }
        } else {
            // No target page (single page, edge, NONE, or HID binding): soft rubber-band resistance.
            if (ui.trans_new_img) lv_obj_set_hidden(ui.trans_new_img, true);
            int32_t max_rb = dim / 5;
            int32_t rb = LV_CLAMP(-max_rb, offset / 3, max_rb);
            if (ui.drag_horiz) lv_obj_set_pos(ui.trans_old_img, rb, 0);
            else lv_obj_set_pos(ui.trans_old_img, 0, rb);
        }
        return;
    }

    // Fallback for boards without PSRAM (ESP32-C3): move live page_root directly.
    if (ui.page_root) {
        int32_t pos = ui.drag_target_page >= 0 ? LV_CLAMP(-dim, offset, dim)
                                               : LV_CLAMP(-(dim / 5), offset / 3, dim / 5);
        if (ui.drag_horiz) lv_obj_set_pos(ui.page_root, pos, 0);
        else lv_obj_set_pos(ui.page_root, 0, pos);
    }
}

static void drag_anim_cb(void *arg, int32_t off) {
    (void)arg;
    drag_apply_offset(off);
}

static void drag_set_direction(deckpult_v0_SwipeDirection dir) {
    if (dir == ui.drag_dir) return;
    ui.drag_dir = dir;
    int32_t target = -1;
    ui.drag_action = swipe_preview(dir, &target);
    ui.drag_target_page = target;
    if (ui.pres_on) {
        ui.pres_new_slot = -1;
        ui.pres_new_page = -1;
        if (target >= 0) {
            int slot = pc_get(&ui.pc, (int16_t)target);
            if (slot >= 0) ui.pres_new_slot = slot, ui.pres_new_page = target;
        }
        return;  // a missing picture is prepared by swipe_update, one piece per pass
    }
    if (ui.trans_overlay && ui.trans_new_img) {
        if (target >= 0) {
            page_snap_t *next_snap = &s_snaps[1 - s_snap_cur];
            if (snap_capture_preview_page(next_snap, (uint16_t)target)) {
                lv_image_set_src(ui.trans_new_img, &next_snap->buf);
                lv_obj_set_hidden(ui.trans_new_img, false);
            } else {
                ui.drag_target_page = -1;
                lv_obj_set_hidden(ui.trans_new_img, true);
            }
        } else {
            lv_obj_set_hidden(ui.trans_new_img, true);
        }
    }
}

static bool drag_start_overlay(void) {
    if (ui.snap_timer) {
        lv_timer_delete(ui.snap_timer);
        ui.snap_timer = NULL;
    }
    if (ui.trans_overlay) trans_overlay_finish();

    page_snap_t *cur = &s_snaps[s_snap_cur];
    int32_t cur_idx = (int32_t)shown_index();
    if (!cur->valid || cur->w != ui.cfg.width || cur->h != ui.cfg.height || cur->page_idx != cur_idx) {
        if (!snap_capture_screen(cur)) return false;
    }

    deckpult_v0_PageTransition mode = deck_transition(ui.deck);
    if (mode == deckpult_v0_PageTransition_PAGE_TRANSITION_UNSPECIFIED)
        mode = deckpult_v0_PageTransition_PAGE_TRANSITION_SLIDE;
    ui.trans_mode = mode;
    ui.trans_committing = false;

    // Opaque overlay sits on top of page_root without hiding/deleting page_root so LVGL keeps delivering
    // PRESSING and RELEASED events to the touched object while skipping background redraws automatically.
    ui.trans_overlay = plain_obj(ui.screen);
    lv_obj_set_size(ui.trans_overlay, ui.cfg.width, ui.cfg.height);
    lv_obj_set_pos(ui.trans_overlay, 0, 0);
    lv_obj_set_style_bg_color(ui.trans_overlay, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(ui.trans_overlay, LV_OPA_COVER, 0);
    lv_obj_set_clickable(ui.trans_overlay, false);

    ui.trans_old_img = lv_image_create(ui.trans_overlay);
    lv_obj_remove_style_all(ui.trans_old_img);
    lv_obj_set_clickable(ui.trans_old_img, false);
    lv_obj_set_size(ui.trans_old_img, ui.cfg.width, ui.cfg.height);
    lv_obj_set_pos(ui.trans_old_img, 0, 0);
    lv_image_set_src(ui.trans_old_img, &cur->buf);

    ui.trans_new_img = lv_image_create(ui.trans_overlay);
    lv_obj_remove_style_all(ui.trans_new_img);
    lv_obj_set_clickable(ui.trans_new_img, false);
    lv_obj_set_size(ui.trans_new_img, ui.cfg.width, ui.cfg.height);
    lv_obj_set_hidden(ui.trans_new_img, true);
    return true;
}

static void swipe_begin(void) {
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_indev_get_point(in, &ui.swipe_start);
    ui.swipe_tracking = true;
    ui.swipe_fired = false;
    ui.long_fired = false;
    ui.drag_active = false;
    ui.drag_offset = 0;
    ui.drag_vel = 0;
    ui.drag_dir = deckpult_v0_SwipeDirection_SWIPE_DIRECTION_UNSPECIFIED;
    ui.drag_action = deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
    ui.drag_target_page = -1;
}

static void swipe_update(lv_obj_t *target) {
    if (!ui.swipe_tracking || ui.long_fired) return;
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);

    if (!ui.drag_active) {
        int32_t dx = p.x - ui.swipe_start.x;
        int32_t dy = p.y - ui.swipe_start.y;
        int32_t adx = dx < 0 ? -dx : dx;
        int32_t ady = dy < 0 ? -dy : dy;
        enum { DRAG_SLOP = 12 };
        if (adx < DRAG_SLOP && ady < DRAG_SLOP) return;

        bool horiz = adx >= ady;
        // Carousel owns horizontal drags for scrolling its cards; vertical swipes still work.
        if (ui.deferred && horiz) {
            ui.swipe_tracking = false;
            ui.swipe_fired = true;
            return;
        }
        bool continuing = false;
        if (ui.pres_on) {
            int32_t o, v;
            deck_pres_phase_t ph = ui.pres->state(&o, &v);
            if (ph == DECK_PRES_PHASE_SETTLE) {  // still settling: let it end soon, the drag starts where the finger is then
                ui.pres->settle_fast();
                return;
            }
            ui.drag_horiz = horiz;
            if (ph != DECK_PRES_PHASE_HOLD || !pres_rebase()) return;  // hand-back first
            continuing = true;
        }
        ui.swipe_fired = true;
        ui.drag_active = true;
        ui.drag_horiz = horiz;
        ui.drag_down = dy > 0;
        ui.drag_origin = p;  // the drag starts here, so the picture does not jump by the slop
        if (target) {
            lv_obj_remove_state(target, LV_STATE_PRESSED);
            press_show(target, false);
        }
        deck_press_cancel(ui.deck);
        PERF_EVENT(PERF_EV_DRAG_START);
        if (!continuing && !(ui.pres && drag_start_presenter())) drag_start_overlay();
        ui.drag_last_pos = horiz ? p.x : p.y;
        ui.drag_last_ms = lv_tick_get();
        ui.drag_vel = 0;
    }

    int32_t pos = ui.drag_horiz ? p.x : p.y;
    int32_t origin = ui.drag_horiz ? ui.drag_origin.x : ui.drag_origin.y;
    int32_t off = pos - origin;
    // Above and below lie different panels. Pulled back, the page stops where it belongs instead of sliding on into the
    // opposite one: that takes a new swipe.
    if (!ui.drag_horiz && (ui.drag_down ? off < 0 : off > 0)) off = 0;

    uint32_t now = lv_tick_get();
    uint32_t dt = lv_tick_elaps(ui.drag_last_ms);
    if (dt >= 8 || (dt > 0 && pos != ui.drag_last_pos)) {
        int32_t inst = ((pos - ui.drag_last_pos) * 1000) / (int32_t)dt;
        ui.drag_vel = (ui.drag_vel + inst * 2) / 3;
        ui.drag_last_pos = pos;
        ui.drag_last_ms = now;
    }

    if (off != 0) {
        deckpult_v0_SwipeDirection dir;
        if (ui.drag_horiz) {
            dir = off < 0 ? deckpult_v0_SwipeDirection_SWIPE_DIRECTION_LEFT
                          : deckpult_v0_SwipeDirection_SWIPE_DIRECTION_RIGHT;
        } else {
            dir = off < 0 ? deckpult_v0_SwipeDirection_SWIPE_DIRECTION_UP
                          : deckpult_v0_SwipeDirection_SWIPE_DIRECTION_DOWN;
        }
        drag_set_direction(dir);
        if (ui.pres_on && ui.drag_target_page >= 0 && ui.pres_new_slot < 0 && prep_piece_for(ui.drag_target_page)) {
            ui.pres_new_slot = pc_get(&ui.pc, (int16_t)ui.drag_target_page);
            ui.pres_new_page = ui.drag_target_page;
        }
    }
    drag_apply_offset(off);
}

// Finger lifted while the presenter shows the drag: settle on the new page (commit) or back to 0 (cancel).
static void pres_swipe_end(bool commit, bool has_page, int32_t off, int32_t sign, int32_t dim, int32_t vel) {
    bool none = ui.trans_mode == deckpult_v0_PageTransition_PAGE_TRANSITION_NONE;
    if (commit && has_page) {
        // The picture of the target must exist before the page switches; if it was still missing, finish it now.
#if DECKPULT_PERF
        uint32_t since = lv_tick_get();
        bool missing = ui.pres_new_slot < 0;
#endif
        for (int i = 0; ui.pres_new_slot < 0 && i < 64; i++) {
            if (prep_piece_for(ui.drag_target_page)) {
                ui.pres_new_slot = pc_get(&ui.pc, (int16_t)ui.drag_target_page);
                ui.pres_new_page = ui.drag_target_page;
            }
        }
#if DECKPULT_PERF
        if (missing) feel_release(since);
#endif
        if (ui.pres_new_slot >= 0) {
            pres_push_view(LV_CLAMP(-dim, off, dim));
            {
                ui.pres_pending_dir = ui.drag_dir;
                ui.pres_committing = true;
                int32_t start_off = LV_CLAMP(-dim, off, dim);
                int32_t rem = sign * dim - start_off;
                if (rem < 0) rem = -rem;
                uint32_t max_ms = 120 + (uint32_t)((int64_t)rem * 130 / dim);
                if (none) ui.pres->settle(sign * dim, 0, 1, 1);
                else ui.pres->settle(sign * dim, vel, 90, max_ms);
                return;
            }
        }
    }
    ui.pres_committing = false;
    int32_t start_off = ui.drag_target_page >= 0 ? LV_CLAMP(-dim, off, dim) : off;
    int32_t shown = ui.drag_target_page >= 0 ? start_off : deck_pres_rubber(off, dim);
    int32_t smag = shown < 0 ? -shown : shown;
    // From where the picture is (the rubber band moves less than the finger) back to 0.
    uint32_t max_ms = 100 + (uint32_t)((int64_t)smag * 120 / dim);
    ui.pres->settle(0, ui.drag_target_page >= 0 ? vel : vel / 3, 90, max_ms);
}

static void swipe_end(bool cancelled) {
    ui.swipe_tracking = false;
    if (!ui.drag_active) return;
    PERF_EVENT(PERF_EV_RELEASE);
    ui.drag_active = false;

    int32_t dim = ui.drag_horiz ? ui.cfg.width : ui.cfg.height;
    if (dim <= 0) dim = 1;
    int32_t off = ui.drag_offset;
    int32_t mag = off < 0 ? -off : off;
    int32_t sign = off < 0 ? -1 : (off > 0 ? 1 : 0);
    int32_t vel = lv_tick_elaps(ui.drag_last_ms) > 120 ? 0 : ui.drag_vel;
    int32_t vel_along = vel * sign;

    bool has_page = ui.drag_target_page >= 0;
    bool has_hid = !has_page && ui.drag_action == deckpult_v0_SwipeAction_SWIPE_ACTION_HID;
    int32_t dist_thresh = has_page ? (dim * 30 / 100) : LV_MAX(36, dim * 18 / 100);
    bool commit = !cancelled && sign != 0 && (has_page || has_hid) &&
                  ((mag >= dist_thresh && vel_along > -250) || (mag >= 20 && vel_along >= 250));

    // Commit HID swipe action (visual rubber-band still springs cleanly back to 0).
    if (commit && has_hid) {
        swipe_commit(ui.drag_dir);
    }

    if (ui.pres_on) {
        pres_swipe_end(commit, has_page, off, sign, dim, vel);
        return;
    }

    // Commit page switch.
    if (commit && has_page) {
        if (ui.trans_overlay) {
            if (ui.trans_mode == deckpult_v0_PageTransition_PAGE_TRANSITION_NONE) {
                ui.trans_committing = true;
                trans_overlay_finish();
                swipe_commit(ui.drag_dir);
                (void)deck_take_trans_dir(ui.deck);
                return;
            }
            ui.suppress_next_anim = true;
            bool switched = swipe_commit(ui.drag_dir);
            (void)deck_take_trans_dir(ui.deck);
            if (switched) {
                ui.trans_committing = true;
                lv_obj_set_clickable(ui.trans_overlay, true);
                lv_obj_add_event_cb(ui.trans_overlay, trans_overlay_touch_cb, LV_EVENT_PRESSED, NULL);
                int32_t start_off = LV_CLAMP(-dim, off, dim);
                int32_t target_off = sign * dim;
                int32_t rem = target_off - start_off;
                if (rem < 0) rem = -rem;
                uint32_t dur = (uint32_t)((rem * 240) / dim);
                if (vel_along > 400) {
                    uint32_t vdur = (uint32_t)((rem * 1000) / (vel_along + 200));
                    if (vdur < dur) dur = vdur;
                }
                dur = LV_CLAMP(90u, dur, 240u);
                lv_anim_t a;
                lv_anim_init(&a);
                lv_anim_set_var(&a, ui.trans_overlay);
                lv_anim_set_exec_cb(&a, drag_anim_cb);
                lv_anim_set_values(&a, start_off, target_off);
                lv_anim_set_duration(&a, dur);
                lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
                lv_anim_set_completed_cb(&a, trans_overlay_done_cb);
                lv_anim_start(&a);
                return;
            }
            ui.suppress_next_anim = false;
        } else {
            if (swipe_commit(ui.drag_dir)) return;
        }
    }

    // Cancel or spring-back to 0 without changing pages.
    if (ui.trans_overlay) {
        ui.trans_committing = false;
        if (off == 0) {
            trans_overlay_finish();
            return;
        }
        lv_obj_set_clickable(ui.trans_overlay, true);
        lv_obj_add_event_cb(ui.trans_overlay, trans_overlay_touch_cb, LV_EVENT_PRESSED, NULL);
        int32_t start_off = has_page ? LV_CLAMP(-dim, off, dim) : LV_CLAMP(-(dim * 3 / 5), off, dim * 3 / 5);
        int32_t smag = start_off < 0 ? -start_off : start_off;
        uint32_t dur = LV_CLAMP(100u, (uint32_t)((smag * 220) / dim), 220u);
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, ui.trans_overlay);
        lv_anim_set_exec_cb(&a, drag_anim_cb);
        lv_anim_set_values(&a, start_off, 0);
        lv_anim_set_duration(&a, dur);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_set_completed_cb(&a, trans_overlay_done_cb);
        lv_anim_start(&a);
    } else if (ui.page_root) {
        int32_t cur_pos = ui.drag_horiz ? lv_obj_get_x(ui.page_root) : lv_obj_get_y(ui.page_root);
        if (cur_pos != 0) {
            lv_anim_t a;
            lv_anim_init(&a);
            lv_anim_set_var(&a, ui.page_root);
            lv_anim_set_exec_cb(&a, ui.drag_horiz ? anim_set_x : anim_set_y);
            lv_anim_set_values(&a, cur_pos, 0);
            lv_anim_set_duration(&a, 160);
            lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
            lv_anim_start(&a);
        }
    }
}

// Inline opacity fade for FADE/ZOOM fallback on boards without PSRAM (ESP32-C3).
static void anim_set_tiles_fade(void *arg, int32_t v) {
    (void)arg;
    lv_opa_t opa = (lv_opa_t)v;
    if (ui.bar_title) lv_obj_set_style_text_opa(ui.bar_title, opa, 0);
    for (size_t i = 0; i < MAX_TILES; i++) {
        lv_obj_t *t = ui.tiles[i];
        if (!t) continue;
        const deckpult_v0_Tile *tile = tile_of(t);
        lv_opa_t max_bg = tile_opa(tile && deck_tile_view(ui.deck, tile).bg_color != 0);
        lv_obj_set_style_bg_opa(t, (lv_opa_t)((uint32_t)opa * max_bg / LV_OPA_COVER), 0);
        lv_obj_t *icon = lv_obj_get_child(t, PART_ICON);
        lv_obj_t *img = lv_obj_get_child(t, PART_IMAGE);
        lv_obj_t *val = lv_obj_get_child(t, PART_VALUE);
        lv_obj_t *lbl = lv_obj_get_child(t, PART_LABEL);
        lv_obj_t *ring = lv_obj_get_child_count(t) > PART_RING ? lv_obj_get_child(t, PART_RING) : NULL;
        if (icon) lv_obj_set_style_text_opa(icon, opa, 0);
        if (img) lv_obj_set_style_image_opa(img, opa, 0);
        if (val) lv_obj_set_style_text_opa(val, opa, 0);
        if (lbl) lv_obj_set_style_text_opa(lbl, opa, 0);
        if (ring) lv_obj_set_style_opa(ring, opa, 0);
    }
}

static void anim_fade_done(lv_anim_t *a) {
    (void)a;
    ui.fade_anim_active = false;
}

static void settle_page_anim(void) {
    ui.drag_active = false;
    ui.suppress_next_anim = false;
    if (ui.trans_overlay) trans_overlay_finish();
    if (!ui.page_root) return;
    lv_anim_delete(ui.page_root, NULL);
    lv_obj_set_pos(ui.page_root, 0, 0);
    if (ui.fade_anim_active) {
        anim_set_tiles_fade(NULL, LV_OPA_COVER);
        ui.fade_anim_active = false;
    }
}

static bool start_snapshot_transition(deck_trans_dir_t dir, deckpult_v0_PageTransition mode) {
    page_snap_t *old_snap = &s_snaps[s_snap_cur];
    page_snap_t *new_snap = &s_snaps[1 - s_snap_cur];
    if (!old_snap->valid || old_snap->w != ui.cfg.width || old_snap->h != ui.cfg.height) return false;
    if (ui.prev_page_idx >= 0 && old_snap->page_idx != ui.prev_page_idx) return false;  // not the page we leave
    if (!snap_capture_screen(new_snap)) return false;
    bool grow = ui.grow;
    size_t bytes = (size_t)ui.cfg.width * ui.cfg.height * 2u;
    if (grow && ui.grow_cap < bytes) {
        free(ui.grow_px);
        ui.grow_px = snap_alloc(bytes);
        ui.grow_cap = ui.grow_px ? bytes : 0;
        grow = ui.grow_px != NULL;
    }

    ui.trans_dir = dir;
    ui.trans_mode = mode;
    ui.trans_committing = true;
    ui.trans_overlay = plain_obj(ui.screen);
    lv_obj_set_size(ui.trans_overlay, ui.cfg.width, ui.cfg.height);
    lv_obj_set_pos(ui.trans_overlay, 0, 0);
    lv_obj_set_style_bg_color(ui.trans_overlay, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(ui.trans_overlay, LV_OPA_COVER, 0);
    lv_obj_set_clickable(ui.trans_overlay, true);
    lv_obj_add_event_cb(ui.trans_overlay, trans_overlay_touch_cb, LV_EVENT_PRESSED, NULL);

    ui.trans_old_img = lv_image_create(ui.trans_overlay);
    lv_obj_remove_style_all(ui.trans_old_img);
    lv_obj_set_clickable(ui.trans_old_img, false);
    lv_obj_set_size(ui.trans_old_img, ui.cfg.width, ui.cfg.height);
    if (grow) {
        lv_image_cache_drop(&ui.grow_buf);
        lv_draw_buf_init(&ui.grow_buf, (uint32_t)ui.cfg.width, (uint32_t)ui.cfg.height, old_snap->buf.header.cf,
                         (uint32_t)ui.cfg.width * 2u, ui.grow_px, (uint32_t)ui.grow_cap);
        lv_image_set_src(ui.trans_old_img, &ui.grow_buf);
        grow_curve(&ui.grow_curve);
    } else {
        lv_image_set_src(ui.trans_old_img, &old_snap->buf);
        ui.trans_new_img = lv_image_create(ui.trans_overlay);
        lv_obj_remove_style_all(ui.trans_new_img);
        lv_obj_set_clickable(ui.trans_new_img, false);
        lv_obj_set_size(ui.trans_new_img, ui.cfg.width, ui.cfg.height);
        lv_image_set_src(ui.trans_new_img, &new_snap->buf);
    }

    // Hide live layers during the transition so LVGL only blits the two flat images.
    if (ui.wallpaper_layer) lv_obj_set_hidden(ui.wallpaper_layer, true);
    if (ui.page_root) lv_obj_set_hidden(ui.page_root, true);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, ui.trans_overlay);
    lv_anim_set_completed_cb(&a, trans_overlay_done_cb);
    if (grow) {
        grow_overlay_cb(NULL, 0);
        lv_anim_set_exec_cb(&a, grow_overlay_cb);
        lv_anim_set_values(&a, 0, (int32_t)ui.grow_curve.dur_ms);
        lv_anim_set_duration(&a, ui.grow_curve.dur_ms);
        lv_anim_start(&a);
        return true;
    }
    trans_overlay_anim_cb(NULL, 0);
    lv_anim_set_exec_cb(&a, trans_overlay_anim_cb);
    lv_anim_set_values(&a, 0, 1024);
    uint32_t dur = mode == deckpult_v0_PageTransition_PAGE_TRANSITION_FADE ? 210 : 250;
    lv_anim_set_duration(&a, dur);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    return true;
}

static void animate_page_in(deck_trans_dir_t dir) {
    ui.fade_anim_active = false;
    if (dir == DECK_TRANS_NONE || !ui.page_root) {
        schedule_snap_capture();
        return;
    }
    deckpult_v0_PageTransition mode = deck_transition(ui.deck);
    if (mode == deckpult_v0_PageTransition_PAGE_TRANSITION_NONE) {
        schedule_snap_capture();
        return;
    }
    if (mode == deckpult_v0_PageTransition_PAGE_TRANSITION_UNSPECIFIED)
        mode = deckpult_v0_PageTransition_PAGE_TRANSITION_SLIDE;
    if (mode != deckpult_v0_PageTransition_PAGE_TRANSITION_SLIDE) ui.grow = false;  // the layout asks for another effect

    if (ui.pres) {
        if (ui.grow && start_presenter_grow()) return;
        if (start_presenter_transition(dir, mode)) return;
        return;  // pictures missing: switch without animation rather than stall for a snapshot
    }
    if (start_snapshot_transition(dir, mode)) return;

    // Fallback for boards without PSRAM (ESP32-C3): animate live page_root without layer buffers.
    if (mode == deckpult_v0_PageTransition_PAGE_TRANSITION_SLIDE) {
        int32_t start = 0;
        lv_anim_exec_xcb_t exec = anim_set_x;
        if (dir == DECK_TRANS_LEFT) start = ui.cfg.width * 55 / 100;
        else if (dir == DECK_TRANS_RIGHT) start = -(ui.cfg.width * 55 / 100);
        else if (dir == DECK_TRANS_UP) {
            exec = anim_set_y;
            start = ui.cfg.height * 40 / 100;
        } else if (dir == DECK_TRANS_DOWN) {
            exec = anim_set_y;
            start = -(ui.cfg.height * 40 / 100);
        }
        exec(ui.page_root, start);
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, ui.page_root);
        lv_anim_set_exec_cb(&a, exec);
        lv_anim_set_values(&a, start, 0);
        lv_anim_set_duration(&a, 240);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_start(&a);
        return;
    }

    if (mode == deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM) {
        int32_t start_y = ui.cfg.height / 6;
        lv_obj_set_y(ui.page_root, start_y);
        lv_anim_t y;
        lv_anim_init(&y);
        lv_anim_set_var(&y, ui.page_root);
        lv_anim_set_exec_cb(&y, anim_set_y);
        lv_anim_set_values(&y, start_y, 0);
        lv_anim_set_duration(&y, 230);
        lv_anim_set_path_cb(&y, lv_anim_path_ease_out);
        lv_anim_start(&y);
    }

    lv_opa_t start_opa = mode == deckpult_v0_PageTransition_PAGE_TRANSITION_FADE ? LV_OPA_10 : LV_OPA_30;
    ui.fade_anim_active = true;
    anim_set_tiles_fade(NULL, start_opa);
    lv_anim_t f;
    lv_anim_init(&f);
    lv_anim_set_var(&f, ui.page_root);
    lv_anim_set_exec_cb(&f, anim_set_tiles_fade);
    lv_anim_set_values(&f, start_opa, LV_OPA_COVER);
    lv_anim_set_duration(&f, mode == deckpult_v0_PageTransition_PAGE_TRANSITION_FADE ? 200 : 180);
    lv_anim_set_path_cb(&f, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&f, anim_fade_done);
    lv_anim_start(&f);
}

static void refresh_wallpaper(void) {
    const char *wp = deck_wallpaper(ui.deck);
    if (!ui.wallpaper_layer) {
        ui.wallpaper_layer = plain_obj(ui.screen);
        lv_obj_move_background(ui.wallpaper_layer);
    }
    if (ui.built_wp_w == ui.cfg.width && ui.built_wp_h == ui.cfg.height && strcmp(ui.built_wallpaper, wp) == 0) return;
    lv_obj_set_size(ui.wallpaper_layer, ui.cfg.width, ui.cfg.height);
    lv_obj_set_pos(ui.wallpaper_layer, 0, 0);
    ui.has_wallpaper = deck_wallpaper_build(ui.wallpaper_layer, wp, ui.cfg.width, ui.cfg.height);
    if (!ui.has_wallpaper) {
        lv_obj_set_style_bg_opa(ui.wallpaper_layer, LV_OPA_TRANSP, 0);
    }
    snprintf(ui.built_wallpaper, sizeof(ui.built_wallpaper), "%s", wp);
    ui.built_wp_w = ui.cfg.width;
    ui.built_wp_h = ui.cfg.height;
}

static void build_page_impl(void);
static void build_page(void) {
    PERF_BEGIN(PERF_SPAN_REBUILD);
    build_page_impl();
    PERF_END(PERF_SPAN_REBUILD);
}

static void build_page_impl(void) {
    if (ui.snap_timer) {
        lv_timer_delete(ui.snap_timer);
        ui.snap_timer = NULL;
    }
    if (ui.grow_early) {
        ui.grow_early = ui.rebuild_pending = false;
        ui.suppress_next_anim = true;
    }
    bool quiet_under_pres = ui.suppress_next_anim && ui.pres_on;
    bool quiet_under_overlay = ui.suppress_next_anim && ui.trans_overlay != NULL;
    ui.suppress_next_anim = false;
    if (ui.pres_on && !quiet_under_pres) pres_finish_now();  // something else changed the page: no animation to protect
    if (ui.prep.page >= 0) prep_reset();                       // it may be preparing the page that is shown now
    ui.prev_page_idx = ui.built_page_idx;
    if (ui.built_page_idx == (int32_t)shown_index()) pic_drop(ui.built_page_idx);  // e.g. next part of a ring
    if (!quiet_under_overlay && ui.trans_overlay) trans_overlay_finish();
    int32_t prev_w = ui.cfg.width, prev_h = ui.cfg.height;
    apply_rotation();
    bool resized = (prev_w != ui.cfg.width || prev_h != ui.cfg.height);
    if (resized) {
        if (ui.trans_overlay) trans_overlay_finish();
        quiet_under_overlay = false;
        snaps_invalidate();
        pic_drop_all();
        ui.grow_last.folder = -1;
    }
    int folder = deck_trans_tile(ui.deck);
    deck_trans_dir_t trans_dir = deck_take_trans_dir(ui.deck);
    ui.grow_open = trans_dir == DECK_TRANS_UP;
    ui.grow = ui.grow_open && !resized && grow_from_tile(folder);  // the old page's tiles are still there
    if (ui.grow) {
        ui.grow_last.folder = (int32_t)shown_index();
        ui.grow_last.page = ui.built_page_idx;
        ui.grow_last.tile = folder;
        ui.grow_last.from = ui.grow_from;
    }
    if (!quiet_under_pres && !resized && start_grow_early(trans_dir, folder)) return;
    if (ui.panel_dir != DECK_TRANS_NONE) trans_dir = ui.panel_dir;
    ui.panel_dir = DECK_TRANS_NONE;
    // Capture the departing page only if the idle capture has not already taken it (0 ms in the common case).
    if (!quiet_under_overlay && !resized && trans_dir != DECK_TRANS_NONE && ui.page_root &&
        deck_transition(ui.deck) != deckpult_v0_PageTransition_PAGE_TRANSITION_NONE) {
        page_snap_t *cur = &s_snaps[s_snap_cur];
        if (!cur->valid || cur->w != ui.cfg.width || cur->h != ui.cfg.height) snap_capture_screen(cur);
    }
    refresh_wallpaper();
    if (ui.page_root) {
        lv_anim_delete(ui.page_root, NULL);
        lv_obj_delete(ui.page_root);
    }
    // Keep decoded icons cached across page switches; only flush when the layout changes or the cache is nearly full.
    const deck_manifest_t *man = deck_manifest(ui.deck);
    bool layout_changed = (man->revision != ui.built_layout_rev || strcmp(man->layout_id, ui.built_layout_id) != 0);
    if (layout_changed || resized || icons_used_count() >= ICON_CACHE - 8) {
        icons_free();
        if (layout_changed) {
            if (ui.trans_overlay) trans_overlay_finish();
            quiet_under_overlay = false;
            snaps_invalidate();
            pic_drop_all();
            ui.grow_last.folder = -1;
        }
    }
    snprintf(ui.built_layout_id, sizeof(ui.built_layout_id), "%s", man->layout_id);
    ui.built_layout_rev = man->revision;

    memset(ui.tiles, 0, sizeof(ui.tiles));
    ui.enc_obj = NULL;
    ui.enc_active = false;
    memset(&ui.side, 0, sizeof(ui.side));
    memset(ui.page_buttons, 0, sizeof(ui.page_buttons));
    memset(ui.computer_keys, 0, sizeof(ui.computer_keys));
    memset(ui.question_keys, 0, sizeof(ui.question_keys));
    ui.bar = ui.bar_title = ui.bar_icons = ui.bar_clock = ui.link_icons = ui.ring_centre = NULL;
    ui.bar_clock_w = 0;
    ui.ring_pages = 1;
    ui.deferred = false;
    ui.swipe_tracking = false;
    ui.swipe_fired = false;
    ui.long_fired = false;
    ui.drag_active = false;
    ui.page_root = plain_obj(ui.screen);
    lv_obj_set_size(ui.page_root, ui.cfg.width, ui.cfg.height);
    lv_obj_set_clickable(ui.page_root, true);
    lv_obj_add_event_cb(ui.page_root, page_swipe_event, LV_EVENT_ALL, NULL);
    const deckpult_v0_Page *page = deck_current_page(ui.deck);
    if (strcmp(ui.built_page_id, page->page_id) != 0) ui.ring_page = 0;
    snprintf(ui.built_page_id, sizeof(ui.built_page_id), "%s", page->page_id);
    build_page_contents(ui.page_root, page, shown_index(), true);
    ui.built_page_idx = (int32_t)shown_index();
    if (ui.pages_current != (int32_t)deck_current_page_index(ui.deck)) pic_drop(PANEL_PAGES);
    ui.pages_current = (int32_t)deck_current_page_index(ui.deck);
    if (quiet_under_pres) {
        // The presenter keeps showing its pictures; LVGL draws the real page into the frame buffer meanwhile.
    } else if (quiet_under_overlay && ui.trans_overlay) {
        // Interactive drag completion is already animating trans_overlay into the new page: keep live layers hidden
        // beneath it until trans_overlay_finish() reveals them cleanly.
        if (ui.wallpaper_layer) lv_obj_set_hidden(ui.wallpaper_layer, true);
        if (ui.page_root) lv_obj_set_hidden(ui.page_root, true);
        lv_obj_move_foreground(ui.trans_overlay);
    } else {
        if (trans_dir == DECK_TRANS_DOWN && !resized) ui.grow = grow_from_tile(folder);
        animate_page_in(trans_dir);
    }
}

static void rebuild(void *arg) {
    (void)arg;
    if (ui.pres_on && ui.rebuild_pending) {
        int32_t off, vel;
        // While the presenter animates, the loop task stays out of its way (rebuild + redraw would slow its frames):
        // pres_timer_cb rebuilds once the animation is over.
        if (ui.pres->state(&off, &vel) != DECK_PRES_PHASE_HOLD) return;
    }
    ui.rebuild_pending = false;
    deck_press_cancel(ui.deck);  // the pressed tile is about to disappear
    build_page();
}

// lv_async_call target: a rebuild asked for by deck_ui_changed(). It may already have been done by pres_timer_cb.
static void rebuild_async(void *arg) {
    if (ui.rebuild_pending) rebuild(arg);
}

// ---- Sleep --------------------------------------------------------------------------------------------------------

static void set_backlight(uint8_t percent) {
    if (ui.backlight) ui.backlight(percent);
}

// With the clock on it the screen stays this dark, or darker if the deck itself is set darker.
enum { SAVER_BRIGHTNESS = 15 };

static uint8_t saver_brightness(void) {
    return (uint8_t)LV_MIN((uint32_t)SAVER_BRIGHTNESS, deck_settings(ui.deck)->brightness);
}

// Another place every minute, so that the digits do not burn in.
static void saver_show_time(void) {
    char text[6];
    int32_t now = clock_now(), step = ui.m.gap * 2;
    clock_format(text, now);
    lv_label_set_text(ui.saver, text);
    lv_obj_align(ui.saver, LV_ALIGN_CENTER, (now / 60 % 3 - 1) * step, (now / 60 % 5 - 2) * step);
}

static void blocker_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        set_backlight((uint8_t)deck_settings(ui.deck)->brightness);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        ui.sleeping = false;
        lv_obj_delete_async(ui.blocker);  // the touch ends here: it is not passed on to a tile
        ui.blocker = ui.saver = NULL;
    }
}

// `saver`: the deck fell asleep by itself and may show the clock; "screen off" means off.
static void sleep_now(bool saver) {
    if (ui.sleeping) {
        if (saver || !ui.saver) return;
        lv_obj_delete(ui.saver);
        ui.saver = NULL;
        lv_obj_set_style_bg_opa(ui.blocker, LV_OPA_TRANSP, 0);
        set_backlight(0);
        return;
    }
    ui.sleeping = true;
    deck_press_cancel(ui.deck);
    ui.blocker = plain_obj(lv_layer_top());
    lv_obj_set_size(ui.blocker, lv_pct(100), lv_pct(100));
    lv_obj_set_clickable(ui.blocker, true);
    lv_obj_add_event_cb(ui.blocker, blocker_event, LV_EVENT_ALL, NULL);
    if (saver && clock_now() >= 0 && strcmp(deck_settings(ui.deck)->screensaver, "clock") == 0) {
        lv_obj_set_style_bg_color(ui.blocker, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(ui.blocker, LV_OPA_COVER, 0);
        ui.saver = label(ui.blocker, "", ui.m.number, lv_color_white());
        saver_show_time();
        set_backlight(saver_brightness());
    } else {
        set_backlight(0);
    }
}

static void sleep_timer(lv_timer_t *timer) {
    (void)timer;
    uint32_t after_s = deck_settings(ui.deck)->sleep_after_s;
    if (after_s != 0 && lv_display_get_inactive_time(NULL) >= after_s * 1000u) sleep_now(true);
}

// The minute on screen follows the clock. Not while a page moves: its pictures would change under it.
static void clock_timer(lv_timer_t *timer) {
    (void)timer;
    int32_t now = clock_now();
    if (now < 0 || now / 60 == ui.clock_minute) return;
    if (ui.trans_overlay || ui.drag_active || ui.pres_on || ui.rebuild_pending) return;
    ui.clock_minute = now / 60;
    if (ui.saver) saver_show_time();
    if (ui.cfg.round) return;  // no status bar, no time on the page
    pic_drop_all();
    snaps_invalidate();
    if (ui.bar_clock) {
        char text[6];
        clock_format(text, now);
        lv_label_set_text(ui.bar_clock, text);
        schedule_snap_capture();
    } else {  // the first time the host told
        ui.rebuild_pending = true;
        lv_async_call(rebuild_async, NULL);
    }
}

bool deck_ui_sleeping(void) { return ui.sleeping; }

void deck_ui_wake(void) {
    lv_display_trigger_activity(NULL);
    if (!ui.sleeping) return;
    ui.sleeping = false;
    set_backlight((uint8_t)deck_settings(ui.deck)->brightness);
    if (ui.blocker) lv_obj_delete(ui.blocker);
    ui.blocker = ui.saver = NULL;
}

// ---- Public -------------------------------------------------------------------------------------------------------

void deck_ui_build(lv_obj_t *screen, const deck_ui_config_t *cfg, deck_t *deck, deck_ui_backlight_cb backlight) {
    if (ui.snap_timer) {
        lv_timer_delete(ui.snap_timer);
        ui.snap_timer = NULL;
    }
    memset(&ui, 0, sizeof(ui));
    ui.prep.page = -1;
    ui.prep.slot = -1;
    ui.built_page_idx = ui.prev_page_idx = -1;
    ui.grow_last.folder = -1;
    ui.moving_picture = -1;
    ui.grow_shot = -1;
    ui.clock_base = ui.clock_minute = -1;
    ui.pres = s_pres_ops;
    ui.screen = screen;
    ui.cfg = *cfg;
    ui.deck = deck;
    ui.backlight = backlight;
    ui.m = metrics_for(cfg->screen_class);
    deck_theme_set(deck_settings(deck)->light);
    link_ui_init(cfg, deck_ui_wake);
    link_ui_on_change(links_changed);  // status icons, hint and pairing code are in the pictures too
    lv_obj_clean(screen);
    snaps_free();
    deck_wallpaper_free();
    icons_free();
    s_icon_deck = deck;
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_style_bg_color(screen, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    if (ui.pres) {
        pc_init(&ui.pc, ui.pres->pic_slots, 1500);
        ui.pres_block = plain_obj(lv_layer_top());
        lv_obj_set_size(ui.pres_block, lv_pct(100), lv_pct(100));
        lv_obj_add_event_cb(ui.pres_block, page_swipe_event, LV_EVENT_ALL, NULL);
        ui.prep_timer = lv_timer_create(prep_timer_cb, 12, NULL);
    }
    build_page();
    lv_timer_create(sleep_timer, 250, NULL);
    lv_timer_create(clock_timer, 500, NULL);
}

static void theme_changed(void) {
    deck_theme_set(deck_settings(ui.deck)->light);
    lv_obj_set_style_bg_color(ui.screen, COLOR_BG, 0);
    ui.built_wp_w = 0;  // the wallpaper has another background
    snaps_invalidate();
    link_ui_restyle();
    if (ui.rebuild_pending) return;
    ui.rebuild_pending = true;
    lv_async_call(rebuild_async, NULL);
}

void deck_ui_changed(deck_change_t what, const char *key_id) {
    if (!ui.deck) return;
    switch (what) {
        case DECK_CHANGED_PAGE:
            if (!ui.panel_change) {  // another page: show it
                ui.panel = deck_question_here(ui.deck) ? PANEL_QUESTION : 0;
                if (ui.panel) ui.question_ms = lv_tick_get();
            }
            ui.panel_change = false;
            // Possibly called from a tile's own event handler: rebuild once the event is over.
            if (!ui.rebuild_pending) {
                ui.rebuild_pending = true;
                lv_async_call(rebuild_async, NULL);
            }
            break;
        case DECK_CHANGED_OTHER_PAGE: {
            const deck_manifest_t *man = deck_manifest(ui.deck);
            for (uint16_t k = 0; k < man->page_count && k < PC_MAX_PAGES; k++)
                if (key_id && strcmp(man->page_ids[k], key_id) == 0) pic_drop_later(k);
            break;
        }
        case DECK_CHANGED_TILE:
            pic_drop((int32_t)deck_current_page_index(ui.deck));  // also while a panel lies over it
            if (ui.panel) snaps_invalidate();
            for (size_t i = 0; i < MAX_TILES && !ui.rebuild_pending; i++) {  // else these are the last page's
                const deckpult_v0_Tile *t = ui.tiles[i] ? tile_of(ui.tiles[i]) : NULL;
                if (t && strcmp(t->key_id, key_id) == 0) tile_refresh(ui.tiles[i]);
            }
            if (ui.trans_overlay) snaps_invalidate();
            else {
                s_snaps[s_snap_cur].valid = false;
                s_snaps[s_snap_cur].page_idx = -1;
            }
            schedule_snap_capture();
            break;
        case DECK_CHANGED_SIDE:  // on every page, so every picture is stale
            pic_drop_all();
            side_refresh();
            for (size_t i = 0; i < MAX_TILES; i++)  // the play and mute keys show what they switch
                if (ui.tiles[i] && !ui.rebuild_pending) tile_refresh(ui.tiles[i]);
            if (ui.trans_overlay) snaps_invalidate();
            else {
                s_snaps[s_snap_cur].valid = false;
                s_snaps[s_snap_cur].page_idx = -1;
            }
            if (!ui.side.pressed) schedule_snap_capture();
            break;
        case DECK_CHANGED_WEATHER:
            pic_drop(PANEL_WEATHER);
            if (ui.panel == PANEL_WEATHER) panel_set(ui.panel, DECK_TRANS_NONE);
            break;
        case DECK_CHANGED_QUESTION: {
            pic_drop(PANEL_QUESTION);
            bool show = key_id && strcmp(key_id, "show") == 0, open = ui.panel == PANEL_QUESTION;
            ui.question_ms = lv_tick_get();
            if (!deck_question(ui.deck)) {
                if (open) panel_set(0, DECK_TRANS_DOWN);
            } else if (open || show || (!ui.panel && deck_question_here(ui.deck))) {
                panel_set(PANEL_QUESTION, open ? DECK_TRANS_NONE : DECK_TRANS_UP);
            }
            break;
        }
        case DECK_CHANGED_SCREEN:  // the same as the side strip's key, or a touch that wakes it
            if (key_id && strcmp(key_id, "off") == 0) sleep_now(false);
            else deck_ui_wake();
            break;
        case DECK_CHANGED_CLOCK:
            ui.clock_base = deck_clock(ui.deck);
            ui.clock_tick = lv_tick_get();
            ui.clock_minute = -1;  // the clock timer draws it
            break;
        case DECK_CHANGED_SETTINGS:
            pic_drop_all();
            if (!ui.sleeping) set_backlight((uint8_t)deck_settings(ui.deck)->brightness);
            else if (ui.saver) set_backlight(saver_brightness());
            if (deck_theme->light != deck_settings(ui.deck)->light) theme_changed();
            else if (ui.panel == PANEL_WEATHER) panel_set(ui.panel, DECK_TRANS_NONE);  // its text may have a new language
            break;
        case DECK_CHANGED_ICON:  // tiles that waited for this icon draw it now
            pic_drop_all();
            icons_forget(key_id);
            for (size_t i = 0; i < MAX_TILES; i++) {
                if (!ui.tiles[i] || !tile_of(ui.tiles[i])) continue;
                deck_tile_view_t v = deck_tile_view(ui.deck, tile_of(ui.tiles[i]));
                if (strcmp(v.icon_id, key_id) == 0) tile_refresh(ui.tiles[i]);
            }
            if (ui.trans_overlay) snaps_invalidate();
            else {
                s_snaps[s_snap_cur].valid = false;
                s_snaps[s_snap_cur].page_idx = -1;
            }
            schedule_snap_capture();
            break;
    }
}

bool deck_ui_tile_center(const char *key_id, int32_t *x, int32_t *y) {
    if (ui.grow_early && !ui.grow_open) {  // the tiles are not built yet; the folder's is where its page shrinks to
        const deckpult_v0_Page *page = deck_current_page(ui.deck);
        int32_t i = ui.grow_last.tile;
        if (i < (int32_t)page->tiles_count && strcmp(page->tiles[i].key_id, key_id) == 0) {
            *x = ui.grow_from.x + ui.grow_from.w / 2;
            *y = ui.grow_from.y + ui.grow_from.h / 2;
            return true;
        }
    }
    settle_page_anim();
    lv_obj_update_layout(ui.screen);
    for (size_t i = 0; i < MAX_TILES; i++) {
        const deckpult_v0_Tile *t = ui.tiles[i] ? tile_of(ui.tiles[i]) : NULL;
        if (!t || strcmp(t->key_id, key_id) != 0) continue;
        lv_area_t a;
        lv_obj_get_coords(ui.tiles[i], &a);
        *x = (a.x1 + a.x2) / 2;
        *y = (a.y1 + a.y2) / 2;
        return true;
    }
    return false;
}

// ---- Geometry (simulator: tests/ui-geometry) ------------------------------------------------------------------------

static deck_ui_rect_t rect_of(lv_obj_t *obj) {
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    return (deck_ui_rect_t){a.x1, a.y1, lv_area_get_width(&a), lv_area_get_height(&a)};
}

static bool shown(lv_obj_t *obj) { return obj && !lv_obj_is_hidden(obj); }

uint16_t deck_ui_ring_pages(void) { return ui.ring_pages ? ui.ring_pages : 1; }

void deck_ui_show_ring_page(uint16_t ring_page) {
    ui.ring_page = ring_page;
    rebuild(NULL);
}

bool deck_ui_tile_geometry(uint16_t index, deck_ui_tile_geometry_t *out) {
    memset(out, 0, sizeof(*out));
    if (index >= MAX_TILES || !ui.tiles[index]) return false;
    settle_page_anim();
    lv_obj_update_layout(ui.screen);
    lv_obj_t *t = ui.tiles[index];
    out->rect = rect_of(t);
    out->circle = lv_obj_get_style_radius(t, 0) == LV_RADIUS_CIRCLE;
    lv_obj_t *icon = lv_obj_get_child(t, PART_ICON), *name = lv_obj_get_child(t, PART_LABEL);
    if (!shown(icon)) icon = lv_obj_get_child(t, PART_IMAGE);  // an uploaded icon takes the symbol's place
    out->icon = shown(icon);
    if (out->icon) out->icon_rect = rect_of(icon);
    out->label = shown(name);
    if (out->label) {
        out->label_rect = rect_of(name);
        out->label_lines = (uint8_t)(lv_obj_get_height(name) / lv_font_get_line_height(ui.m.text));
    }
    return true;
}

bool deck_ui_status_bar(deck_ui_rect_t *bar, deck_ui_rect_t *title, deck_ui_rect_t *icons) {
    settle_page_anim();
    if (!ui.bar) return false;
    lv_obj_update_layout(ui.screen);
    *bar = rect_of(ui.bar);
    *title = rect_of(ui.bar_title);
    *icons = rect_of(ui.bar_icons);
    return true;
}

bool deck_ui_ring_centre(deck_ui_rect_t *centre) {
    settle_page_anim();
    if (!ui.ring_centre) return false;
    lv_obj_update_layout(ui.screen);
    *centre = rect_of(ui.ring_centre);
    return true;
}

#if DECKPULT_PERF
void deck_ui_perf_folder(bool open) {  // for the measuring script (perf/perf.c)
    if (!open) {
        deck_side_home(ui.deck);
        return;
    }
    const deckpult_v0_Page *page = deck_current_page(ui.deck);
    for (pb_size_t i = 0; i < page->tiles_count; i++) {
        if (page->tiles[i].kind != deckpult_v0_TileKind_TILE_KIND_FOLDER || !page->tiles[i].target_page_id[0]) continue;
        char key[DECK_ID_SIZE];
        snprintf(key, sizeof(key), "%s", page->tiles[i].key_id);
        deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_DOWN);
        deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_UP);
        return;
    }
}
#endif
