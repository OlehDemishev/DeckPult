#include "deck_ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deck/deck_alloc.h"
#include "fonts/deck_fonts.h"
#include "hw/log.h"
#include "link_ui.h"

#define COLOR_BG lv_color_hex(0x0F1318)
#define COLOR_TILE 0x1C232B
#define COLOR_TILE_BORDER lv_color_hex(0x2B3540)
#define COLOR_TEXT_LIGHT 0xE6EBF0
#define COLOR_TEXT_DARK 0x14181D
#define COLOR_MUTED lv_color_hex(0x7D8994)
#define COLOR_ON lv_color_hex(0x4C9AFF)  // outline of a toggle that is on

// Icon colours of tiles without their own background (the placeholder's look), by tile index.
static const uint32_t k_accents[] = {0x4C9AFF, 0x2EC4B6, 0xFFB547, 0xFF6B6B, 0x9B7BFF};
#define ACCENT_COUNT (sizeof(k_accents) / sizeof(k_accents[0]))

// ---- Fonts and sizes per screen class --------------------------------------------------------------------------------
// The firmware compiles one class (board_profile.py defines DECK_UI_ONLY_<CLASS>), so only its fonts are linked; the
// simulator renders every class. Text fonts (deck_font_*) cover DE and UK letters; icon and status fonts are LVGL's
// Montserrat, used for symbols only.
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
    const lv_font_t *status;  // status bar symbols
    int32_t pad;              // outer margin
    int32_t gap;              // space between tiles
    int32_t bar_h;            // status bar height
    int32_t outline;          // toggle "on" outline width
} metrics_t;

static metrics_t metrics_for(deck_screen_class_t screen_class) {
    (void)screen_class;
#ifdef UI_LARGE
    if (screen_class == DECK_SCREEN_LARGE)
        return (metrics_t){&lv_font_montserrat_48, &deck_font_20, &deck_font_28, &lv_font_montserrat_20, 20, 16, 56, 4};
#endif
#ifdef UI_MEDIUM
    if (screen_class == DECK_SCREEN_MEDIUM)
        return (metrics_t){&lv_font_montserrat_28, &deck_font_14, &deck_font_20, &lv_font_montserrat_14, 12, 10, 40, 3};
#endif
#ifdef UI_SMALL
    return (metrics_t){&lv_font_montserrat_20, &deck_font_16, &deck_font_16, &lv_font_montserrat_14, 8, 6, 32, 2};
#elif defined(UI_MEDIUM)
    return (metrics_t){&lv_font_montserrat_28, &deck_font_14, &deck_font_20, &lv_font_montserrat_14, 12, 10, 40, 3};
#else
    return (metrics_t){&lv_font_montserrat_48, &deck_font_20, &deck_font_28, &lv_font_montserrat_20, 20, 16, 56, 4};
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

#define ICON_CACHE 24     // converted images per page (one per icon id and size)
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
    lv_obj_t *page_root;     // everything of the current page; deleted on rebuild
    lv_obj_t *tiles[64];     // tile objects by tile index (NULL = not shown)
    uint16_t ring_page;      // ring mode: which part of an overfull ring is shown
    uint16_t ring_pages;     // ring mode: how many parts there are (1 in other modes)
    lv_obj_t *bar, *bar_title, *bar_icons;  // status bar of the current page (NULL if it has none)
    lv_obj_t *ring_centre;   // ring mode: page name, icons and dots in the middle
    bool deferred;           // carousel: DOWN is sent only once a touch is known not to be a swipe
    bool rebuild_pending;
    bool sleeping;
    lv_obj_t *blocker;                 // catches the waking touch while the screen is off
    char built_page_id[DECK_ID_SIZE];  // page shown; another page starts at ring page 0
} ui;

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

// ---- Tiles --------------------------------------------------------------------------------------------------------
// A tile object has these children, created once and updated in place by tile_refresh() (so a TileUpdate never
// deletes a tile under the finger): icon (built-in symbol), image (uploaded icon), value text, label, progress (a bar
// along the bottom of rectangular tiles with the fill as its child, an arc around circular ones). Symbol and image
// take the same place; at most one of them is shown.
enum { PART_ICON, PART_IMAGE, PART_VALUE, PART_LABEL, PART_PROGRESS };

static const deckpult_v0_Tile *tile_of(lv_obj_t *obj) {
    uintptr_t index = (uintptr_t)lv_obj_get_user_data(obj);
    const deckpult_v0_Page *page = deck_current_page(ui.deck);
    return index < page->tiles_count ? &page->tiles[index] : NULL;
}

static void set_visible(lv_obj_t *obj, bool visible) { lv_obj_set_hidden(obj, !visible); }

static void tile_refresh(lv_obj_t *obj) {
    const deckpult_v0_Tile *t = tile_of(obj);
    if (!t) return;
    deck_tile_view_t v = deck_tile_view(ui.deck, t);
    uintptr_t index = (uintptr_t)lv_obj_get_user_data(obj);
    bool own_bg = v.bg_color != 0;
    uint32_t bg = own_bg ? v.bg_color : COLOR_TILE;
    lv_color_t text = lv_color_hex(is_light(bg) ? COLOR_TEXT_DARK : COLOR_TEXT_LIGHT);
    lv_color_t accent = own_bg ? text : lv_color_hex(k_accents[index % ACCENT_COUNT]);
    bool circle = lv_obj_get_style_radius(obj, 0) == LV_RADIUS_CIRCLE;

    lv_obj_set_style_bg_color(obj, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_color(obj, is_light(bg) ? lv_color_darken(lv_color_hex(bg), LV_OPA_20)
                                                : lv_color_lighten(lv_color_hex(bg), LV_OPA_20),
                              LV_STATE_PRESSED);
    lv_obj_set_style_border_width(obj, own_bg ? 0 : 1, 0);
    lv_obj_set_style_outline_width(obj, v.on ? ui.m.outline : 0, 0);

    lv_obj_t *icon = lv_obj_get_child(obj, PART_ICON);
    lv_obj_t *image = lv_obj_get_child(obj, PART_IMAGE);
    lv_obj_t *value = lv_obj_get_child(obj, PART_VALUE);
    lv_obj_t *name = lv_obj_get_child(obj, PART_LABEL);
    lv_obj_t *progress = lv_obj_get_child(obj, PART_PROGRESS);

    const char *symbol = deck_ui_symbol(v.icon_id);
    // An uploaded icon that is stored counts like a symbol; a missing one like no icon (the label shows meanwhile).
    uint16_t native_w = 0, native_h = 0;
    bool uploaded = !symbol && is_uploaded_icon(v.icon_id) && icon_native(v.icon_id, &native_w, &native_h);
    bool has_icon = symbol || uploaded;
    bool has_value = v.value_text[0] != 0;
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
    } else {
        // What fits, in this order of priority: value, label, icon; then a second label line if there is room.
        int32_t gap = lv_obj_get_style_pad_row(obj, 0);
        // A big circle (single widget on a round screen) uses its inscribed square; its progress is the rim.
        int32_t room = circle ? h * 7 / 10 : h - 2 * lv_obj_get_style_pad_top(obj, 0);
        int32_t text_w = circle ? w * 7 / 10 : w - 2 * lv_obj_get_style_pad_left(obj, 0);
        if (has_progress && !circle) room -= lv_obj_get_style_height(progress, 0);
        int32_t value_h = lv_font_get_line_height(ui.m.title) + gap;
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
    lv_label_set_text(value, v.value_text);
    lv_obj_set_style_text_color(value, text, 0);
    lv_label_set_text(name, v.label);
    lv_obj_set_style_text_color(name, text, 0);
    lv_obj_set_height(name, label_lines * line_h);

    int32_t percent = has_progress ? (int32_t)lroundf((v.progress > 1 ? 1 : v.progress) * 100) : 0;
    set_visible(progress, has_progress);
    if (circle) {
        lv_arc_set_value(progress, percent);
        lv_obj_set_style_arc_color(progress, accent, LV_PART_INDICATOR);
    } else {
        lv_obj_set_style_bg_color(progress, text, 0);
        lv_obj_t *fill = lv_obj_get_child(progress, 0);
        lv_obj_set_width(fill, lv_pct(percent));
        lv_obj_set_style_bg_color(fill, own_bg ? text : lv_color_hex(k_accents[0]), 0);
    }
}

static void tile_event(lv_event_t *e) {
    const deckpult_v0_Tile *t = tile_of(lv_event_get_target_obj(e));
    if (!t) return;
    const char *key = t->key_id;
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED:
            if (!ui.deferred) deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_DOWN);
            break;
        case LV_EVENT_LONG_PRESSED:
            if (!deck_pressing(ui.deck)) deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_DOWN);
            deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_LONG);
            break;
        case LV_EVENT_SHORT_CLICKED:  // not sent after a swipe
            if (ui.deferred) {
                deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_DOWN);
                deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_UP);
            }
            break;
        case LV_EVENT_RELEASED:
        case LV_EVENT_PRESS_LOST:
            deck_press(ui.deck, key, deckpult_v0_PressType_PRESS_TYPE_UP);  // no-op if no press is active
            break;
        default: break;
    }
}

static lv_obj_t *tile_create(lv_obj_t *parent, uint16_t index, int32_t w, int32_t h, tile_shape_t shape,
                             const lv_font_t *icon_font) {
    lv_obj_t *t = plain_obj(parent);
    lv_obj_set_size(t, w, h);
    lv_obj_set_user_data(t, (void *)(uintptr_t)index);
    int32_t side = LV_MIN(w, h);
    lv_obj_set_style_radius(t, shape == SHAPE_CIRCLE ? LV_RADIUS_CIRCLE : side / 8, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(t, COLOR_TILE_BORDER, 0);
    lv_obj_set_style_outline_color(t, COLOR_ON, 0);
    lv_obj_set_style_outline_pad(t, 1, 0);
    int32_t pad = shape == SHAPE_CIRCLE ? side * 3 / 20 : side / 12;  // circle: content stays in the inscribed square
    lv_obj_set_style_pad_all(t, pad, 0);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(t, pad / 2, 0);
    lv_obj_set_clickable(t, true);
    lv_obj_add_event_cb(t, tile_event, LV_EVENT_ALL, NULL);

    label(t, "", icon_font, lv_color_white());
    lv_obj_t *image = lv_image_create(t);
    lv_obj_set_hidden(image, true);
    label(t, "", ui.m.title, lv_color_white());
    lv_obj_t *name = label(t, "", ui.m.text, lv_color_white());
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(name, lv_pct(100));
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);

    if (shape == SHAPE_CIRCLE) {  // progress ring just inside the edge
        lv_obj_t *arc = lv_arc_create(t);
        lv_obj_set_ignore_layout(arc, true);
        lv_obj_set_clickable(arc, false);
        lv_obj_set_size(arc, w, h);
        lv_obj_set_pos(arc, -pad, -pad);
        lv_obj_set_style_arc_width(arc, LV_MAX(3, side / 14), LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
        lv_obj_set_style_pad_all(arc, 0, LV_PART_KNOB);
        lv_arc_set_bg_angles(arc, 0, 360);
        lv_arc_set_rotation(arc, 270);
    } else {  // progress bar along the bottom edge, outside the flex flow
        lv_obj_t *track = plain_obj(t);
        lv_obj_set_ignore_layout(track, true);
        int32_t bar_h = LV_MAX(4, side / 24);
        lv_obj_set_size(track, lv_pct(100), bar_h);
        lv_obj_align(track, LV_ALIGN_BOTTOM_MID, 0, pad / 2);
        lv_obj_set_style_radius(track, bar_h / 2, 0);
        lv_obj_set_style_bg_opa(track, LV_OPA_30, 0);
        lv_obj_t *fill = plain_obj(track);
        lv_obj_set_size(fill, 0, lv_pct(100));
        lv_obj_set_style_radius(fill, bar_h / 2, 0);
        lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    }

    if (index < MAX_TILES) ui.tiles[index] = t;
    tile_refresh(t);
    return t;
}

// ---- Status bar (title and link icons, link_ui.c) -----------------------------------------------------------------

static lv_obj_t *status_icons(lv_obj_t *parent) { return link_ui_status_icons(parent, ui.m.status); }

// Bar across the top: page name left, icons right; both line up with the tiles' outer edges at `inset`.
static void status_bar(const char *title, int32_t inset) {
    lv_obj_t *bar = plain_obj(ui.page_root);
    ui.bar = bar;
    lv_obj_set_size(bar, ui.cfg.width, ui.m.bar_h);
    lv_obj_set_style_pad_hor(bar, inset, 0);
    lv_obj_t *icons = status_icons(bar);
    lv_obj_align(icons, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_update_layout(icons);
    lv_obj_t *name = label(bar, title, ui.m.title, lv_color_hex(COLOR_TEXT_LIGHT));
    ui.bar_icons = icons;
    ui.bar_title = name;
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(name, ui.cfg.width - 2 * inset - lv_obj_get_width(icons) - ui.m.gap,
                    lv_font_get_line_height(ui.m.title));
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);
}

// ---- Page modes -------------------------------------------------------------------------------------------------

static void build_grid(const deckpult_v0_Page *page) {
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
    if (!ui.cfg.round) status_bar(page->name, x0);

    for (pb_size_t i = 0; i < page->tiles_count && i < MAX_TILES; i++) {
        const deckpult_v0_Tile *t = &page->tiles[i];
        if (t->col >= cols || t->row >= rows) {
            deck_log("ui: tile %s at %lu,%lu is outside the %lux%lu grid; not shown", t->key_id,
                     (unsigned long)t->col, (unsigned long)t->row, (unsigned long)cols, (unsigned long)rows);
            continue;
        }
        uint32_t cs = t->col_span >= 2 ? 2 : 1, rs = t->row_span >= 2 ? 2 : 1;
        if (t->col + cs > cols || t->row + rs > rows) {
            deck_log("ui: tile %s does not fit at %lu,%lu; shown 1x1", t->key_id, (unsigned long)t->col,
                     (unsigned long)t->row);
            if (t->col + cs > cols) cs = 1;
            if (t->row + rs > rows) rs = 1;
        }
        lv_obj_t *obj = tile_create(ui.page_root, (uint16_t)i, (int32_t)cs * size + ((int32_t)cs - 1) * gap,
                                    (int32_t)rs * size + ((int32_t)rs - 1) * gap, SHAPE_RECT, m->icon);
        lv_obj_set_pos(obj, x0 + (int32_t)t->col * (size + gap), y0 + (int32_t)t->row * (size + gap));
    }
}

static void ring_next(lv_event_t *e) {
    (void)e;
    ui.ring_page++;
    deck_ui_changed(DECK_CHANGED_PAGE, NULL);  // rebuilds on the next timer run; wraps around there
}

static void build_ring(const deckpult_v0_Page *page) {
    const metrics_t *m = &ui.m;
    int32_t d = LV_MIN(ui.cfg.width, ui.cfg.height);
    int32_t cx = ui.cfg.width / 2, cy = ui.cfg.height / 2;
    int32_t size = d * 11 / 60;                  // 44 px on a 240 px screen
    int32_t ring_r = d / 2 - m->pad - size / 2;  // tile centres sit on this circle
    // As many tiles as fit around the circle with some air between them; more tiles -> several ring pages.
    int32_t fit = (int32_t)(6.2831853f * ring_r / (size * 1.2f));
    uint16_t per_ring = (uint16_t)LV_CLAMP(1, fit, 12);
    uint16_t count = page->tiles_count < MAX_TILES ? page->tiles_count : MAX_TILES;
    uint16_t rings = count ? (uint16_t)((count + per_ring - 1) / per_ring) : 1;
    ui.ring_page %= rings;
    ui.ring_pages = rings;
    uint16_t first = (uint16_t)(ui.ring_page * per_ring);
    uint16_t n = (uint16_t)LV_MIN(per_ring, count - first);

    for (uint16_t k = 0; k < n; k++) {
        float a = (float)k * 6.2831853f / n - 1.5707963f;  // first tile at 12 o'clock
        lv_obj_t *obj = tile_create(ui.page_root, (uint16_t)(first + k), size, size, SHAPE_CIRCLE, m->icon);
        lv_obj_set_pos(obj, cx + (int32_t)lroundf(ring_r * cosf(a)) - size / 2,
                       cy + (int32_t)lroundf(ring_r * sinf(a)) - size / 2);
    }

    // Centre: page name, status icons, and dots for the ring pages (tap the centre for the next one).
    int32_t inner = 2 * (ring_r - size / 2 - m->gap);
    lv_obj_t *centre = plain_obj(ui.page_root);
    ui.ring_centre = centre;
    lv_obj_set_size(centre, inner, inner);
    lv_obj_set_style_radius(centre, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_flex_flow(centre, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(centre, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(centre, m->gap, 0);
    lv_obj_center(centre);
    lv_obj_t *name = label(centre, page->name, m->title, lv_color_hex(COLOR_TEXT_LIGHT));
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(name, inner * 8 / 10, lv_font_get_line_height(m->title));
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    status_icons(centre);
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
            lv_obj_set_style_bg_color(dot, r == ui.ring_page ? lv_color_hex(COLOR_TEXT_LIGHT) : COLOR_MUTED, 0);
        }
        lv_obj_set_clickable(centre, true);
        lv_obj_add_event_cb(centre, ring_next, LV_EVENT_SHORT_CLICKED, NULL);
    }
}

static void build_carousel(const deckpult_v0_Page *page) {
    const metrics_t *m = &ui.m;
    int32_t top = ui.cfg.round ? 0 : m->bar_h;
    if (!ui.cfg.round) status_bar(page->name, m->pad);
    int32_t h = ui.cfg.height - top - m->pad;
    int32_t card_h = ui.cfg.round ? h * 6 / 10 : h;
    int32_t card_w = LV_MIN(ui.cfg.width * 7 / 10, card_h * 3 / 2);  // neighbours peek in at the sides
    card_h = LV_MIN(card_h, card_w * 5 / 4);                         // portrait: no tall slabs

    lv_obj_t *strip = lv_obj_create(ui.page_root);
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
        tile_create(strip, (uint16_t)i, card_w, card_h, SHAPE_RECT, m->icon);
    }
    ui.deferred = true;
}

static void build_single(const deckpult_v0_Page *page) {
    const metrics_t *m = &ui.m;
    if (page->tiles_count == 0) return;
    lv_obj_t *obj;
    if (ui.cfg.round) {
        int32_t d = LV_MIN(ui.cfg.width, ui.cfg.height) - 2 * m->pad;
        obj = tile_create(ui.page_root, 0, d, d, SHAPE_CIRCLE, m->icon);
        lv_obj_center(obj);
    } else {
        status_bar(page->name, m->pad);
        obj = tile_create(ui.page_root, 0, ui.cfg.width - 2 * m->pad, ui.cfg.height - m->bar_h - m->pad, SHAPE_RECT,
                          m->icon);
        lv_obj_set_pos(obj, m->pad, m->bar_h);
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

static void build_page(void) {
    apply_rotation();
    if (ui.page_root) lv_obj_delete(ui.page_root);
    icons_free();  // after the objects that showed them
    memset(ui.tiles, 0, sizeof(ui.tiles));
    ui.bar = ui.bar_title = ui.bar_icons = ui.ring_centre = NULL;
    ui.ring_pages = 1;
    ui.deferred = false;
    ui.page_root = plain_obj(ui.screen);
    lv_obj_set_size(ui.page_root, ui.cfg.width, ui.cfg.height);
    const deckpult_v0_Page *page = deck_current_page(ui.deck);
    if (strcmp(ui.built_page_id, page->page_id) != 0) ui.ring_page = 0;
    snprintf(ui.built_page_id, sizeof(ui.built_page_id), "%s", page->page_id);
    switch (deck_page_mode(ui.deck, page)) {
        case deckpult_v0_PageMode_PAGE_MODE_RING: build_ring(page); break;
        case deckpult_v0_PageMode_PAGE_MODE_CAROUSEL: build_carousel(page); break;
        case deckpult_v0_PageMode_PAGE_MODE_SINGLE_WIDGET: build_single(page); break;
        default: build_grid(page); break;
    }
}

static void rebuild(void *arg) {
    (void)arg;
    ui.rebuild_pending = false;
    deck_press_cancel(ui.deck);  // the pressed tile is about to disappear
    build_page();
}

// ---- Sleep --------------------------------------------------------------------------------------------------------

static void set_backlight(uint8_t percent) {
    if (ui.backlight) ui.backlight(percent);
}

static void blocker_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        set_backlight((uint8_t)deck_settings(ui.deck)->brightness);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        ui.sleeping = false;
        lv_obj_delete_async(ui.blocker);  // the touch ends here: it is not passed on to a tile
        ui.blocker = NULL;
    }
}

static void sleep_timer(lv_timer_t *timer) {
    (void)timer;
    uint32_t after_s = deck_settings(ui.deck)->sleep_after_s;
    if (ui.sleeping || after_s == 0 || lv_display_get_inactive_time(NULL) < after_s * 1000u) return;
    ui.sleeping = true;
    deck_press_cancel(ui.deck);
    set_backlight(0);
    ui.blocker = plain_obj(lv_layer_top());
    lv_obj_set_size(ui.blocker, lv_pct(100), lv_pct(100));
    lv_obj_set_clickable(ui.blocker, true);
    lv_obj_add_event_cb(ui.blocker, blocker_event, LV_EVENT_ALL, NULL);
}

bool deck_ui_sleeping(void) { return ui.sleeping; }

void deck_ui_wake(void) {
    lv_display_trigger_activity(NULL);
    if (!ui.sleeping) return;
    ui.sleeping = false;
    set_backlight((uint8_t)deck_settings(ui.deck)->brightness);
    if (ui.blocker) lv_obj_delete(ui.blocker);
    ui.blocker = NULL;
}

// ---- Public -------------------------------------------------------------------------------------------------------

void deck_ui_build(lv_obj_t *screen, const deck_ui_config_t *cfg, deck_t *deck, deck_ui_backlight_cb backlight) {
    memset(&ui, 0, sizeof(ui));
    ui.screen = screen;
    ui.cfg = *cfg;
    ui.deck = deck;
    ui.backlight = backlight;
    ui.m = metrics_for(cfg->screen_class);
    link_ui_init(cfg, deck_ui_wake);
    lv_obj_clean(screen);
    icons_free();
    s_icon_deck = deck;
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_style_bg_color(screen, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    build_page();
    lv_timer_create(sleep_timer, 250, NULL);
}

void deck_ui_changed(deck_change_t what, const char *key_id) {
    if (!ui.deck) return;
    switch (what) {
        case DECK_CHANGED_PAGE:
            // Possibly called from a tile's own event handler: rebuild once the event is over.
            if (!ui.rebuild_pending) {
                ui.rebuild_pending = true;
                lv_async_call(rebuild, NULL);
            }
            break;
        case DECK_CHANGED_TILE:
            for (size_t i = 0; i < MAX_TILES; i++) {
                const deckpult_v0_Tile *t = ui.tiles[i] ? tile_of(ui.tiles[i]) : NULL;
                if (t && strcmp(t->key_id, key_id) == 0) tile_refresh(ui.tiles[i]);
            }
            break;
        case DECK_CHANGED_SETTINGS:
            if (!ui.sleeping) set_backlight((uint8_t)deck_settings(ui.deck)->brightness);
            break;
        case DECK_CHANGED_ICON:  // tiles that waited for this icon draw it now
            icons_forget(key_id);
            for (size_t i = 0; i < MAX_TILES; i++) {
                if (!ui.tiles[i] || !tile_of(ui.tiles[i])) continue;
                deck_tile_view_t v = deck_tile_view(ui.deck, tile_of(ui.tiles[i]));
                if (strcmp(v.icon_id, key_id) == 0) tile_refresh(ui.tiles[i]);
            }
            break;
    }
}

bool deck_ui_tile_center(const char *key_id, int32_t *x, int32_t *y) {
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
    if (!ui.bar) return false;
    lv_obj_update_layout(ui.screen);
    *bar = rect_of(ui.bar);
    *title = rect_of(ui.bar_title);
    *icons = rect_of(ui.bar_icons);
    return true;
}

bool deck_ui_ring_centre(deck_ui_rect_t *centre) {
    if (!ui.ring_centre) return false;
    lv_obj_update_layout(ui.screen);
    *centre = rect_of(ui.ring_centre);
    return true;
}
