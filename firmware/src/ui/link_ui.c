#include "link_ui.h"

#include <stdio.h>

#include "deck_strings.h"  // generated from i18n/en.json (scripts/gen_strings.py)
#include "deck_theme.h"
#include "fonts/deck_fonts.h"
#include "proto/deckpult.pb.h"  // WifiState

#define COLOR_BG lv_color_hex(deck_theme->bg)
#define COLOR_TEXT lv_color_hex(deck_theme->text)
#define COLOR_MUTED lv_color_hex(deck_theme->muted)
#define COLOR_ACCENT lv_color_hex(deck_theme->accent)
#define COLOR_HINT_BG lv_color_hex(deck_theme->box)
#define COLOR_WARN lv_color_hex(deck_theme->warn)
#define HINT_MS 2000

// Same screen-class selection as deck_ui.c: the firmware links the fonts of its own class only.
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
    const lv_font_t *icon, *title, *text, *number;
} fonts_t;

static fonts_t fonts_for(deck_screen_class_t screen_class) {
    (void)screen_class;
#ifdef UI_LARGE
    if (screen_class == DECK_SCREEN_LARGE) return (fonts_t){&deck_icon_56, &deck_font_28, &deck_font_20, &deck_num_80};
#endif
#ifdef UI_MEDIUM
    if (screen_class == DECK_SCREEN_MEDIUM) return (fonts_t){&deck_icon_34, &deck_font_20, &deck_font_13, &deck_num_40};
#endif
#ifdef UI_SMALL
    return (fonts_t){&deck_icon_24, &deck_font_16, &deck_font_16, &deck_num_40};
#elif defined(UI_MEDIUM)
    return (fonts_t){&deck_icon_34, &deck_font_20, &deck_font_13, &deck_num_40};
#else
    return (fonts_t){&deck_icon_56, &deck_font_28, &deck_font_20, &deck_num_80};
#endif
}

static struct {
    deck_ui_config_t cfg;
    fonts_t f;
    void (*wake)(void);
    void (*changed)(void);
    bool usb, ble, usb_data;
    int wifi;                                  // deckpult_v0_WifiState
    lv_obj_t *usb_icon, *ble_icon, *wifi_icon;  // of the status row on screen (NULL once deleted)
    lv_obj_t *pairing;              // overlay with the code
    uint32_t code;                  // the code it shows
    lv_timer_t *awake_timer;        // keeps the screen from sleeping while the code is shown
    lv_obj_t *update, *update_title, *update_bar;  // overlay of a firmware update
    int update_percent;
    lv_obj_t *hint;
    lv_timer_t *hint_timer;
} s;

static void hint_hide(lv_timer_t *t);

static void changed(void) {
    if (s.changed) s.changed();
}

// Width of the text area: most of the screen, or the part of a round screen where text lines are wide enough.
static int32_t text_width(void) {
    int32_t d = LV_MIN(s.cfg.width, s.cfg.height);
    return s.cfg.round ? d * 3 / 4 : s.cfg.width * 4 / 5;
}

static lv_obj_t *text(lv_obj_t *parent, const char *str, const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, str);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

// Overlays go to the top layer, under anything already there (the simulator's round mask).
static lv_obj_t *overlay_obj(void) {
    lv_obj_t *o = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_move_to_index(o, 0);
    return o;
}

void link_ui_init(const deck_ui_config_t *cfg, void (*wake)(void)) {
    s.cfg = *cfg;
    s.f = fonts_for(cfg->screen_class);
    s.wake = wake;
}

void link_ui_on_change(void (*cb)(void)) { s.changed = cb; }

void link_ui_resized(int32_t width, int32_t height) {
    if (width == s.cfg.width && height == s.cfg.height) return;
    s.cfg.width = width;
    s.cfg.height = height;
    link_ui_restyle();
}

void link_ui_restyle(void) {
    if (s.hint) hint_hide(NULL);
    if (s.pairing) link_ui_pairing_show(s.code);  // the code stays readable
    if (s.update) {
        lv_obj_delete(s.update);
        s.update = NULL;
        link_ui_update_show(s.update_percent);
    }
}

// ---- Status icons -------------------------------------------------------------------------------------------------

static lv_color_t wifi_color(void) {
    switch (s.wifi) {
        case deckpult_v0_WifiState_WIFI_STATE_CONNECTED: return COLOR_TEXT;
        case deckpult_v0_WifiState_WIFI_STATE_CONNECTING:
        case deckpult_v0_WifiState_WIFI_STATE_SEARCHING_HOST: return COLOR_ACCENT;
        case deckpult_v0_WifiState_WIFI_STATE_WRONG_PASSWORD:
        case deckpult_v0_WifiState_WIFI_STATE_NETWORK_NOT_FOUND: return COLOR_WARN;
        default: return COLOR_MUTED;  // off / not set up
    }
}

static void refresh_icons(void) {
    if (s.usb_icon) lv_obj_set_style_text_color(s.usb_icon, s.usb || s.usb_data ? COLOR_TEXT : COLOR_MUTED, 0);
    if (s.ble_icon) lv_obj_set_style_text_color(s.ble_icon, s.ble ? COLOR_TEXT : COLOR_MUTED, 0);
    if (s.wifi_icon) lv_obj_set_style_text_color(s.wifi_icon, wifi_color(), 0);
}

static void icon_deleted(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target_obj(e);
    if (obj == s.usb_icon) s.usb_icon = NULL;
    if (obj == s.ble_icon) s.ble_icon = NULL;
    if (obj == s.wifi_icon) s.wifi_icon = NULL;
}

static lv_obj_t *icon(lv_obj_t *row, const char *symbol, const lv_font_t *font, lv_obj_t **track) {
    lv_obj_t *l = text(row, symbol, font, COLOR_MUTED);
    if (track) {
        *track = l;
        lv_obj_add_event_cb(l, icon_deleted, LV_EVENT_DELETE, NULL);
    }
    return l;
}

static lv_obj_t *build_status_icons(lv_obj_t *parent, const lv_font_t *font, bool track) {
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, false);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, lv_font_get_line_height(font) / 2, 0);
    lv_obj_t *u = icon(row, LV_SYMBOL_USB, font, track ? &s.usb_icon : NULL);
    lv_obj_t *b = icon(row, LV_SYMBOL_BLUETOOTH, font, track ? &s.ble_icon : NULL);
    lv_obj_t *w = icon(row, LV_SYMBOL_WIFI, font, track ? &s.wifi_icon : NULL);
    lv_obj_set_style_text_color(u, s.usb || s.usb_data ? COLOR_TEXT : COLOR_MUTED, 0);
    lv_obj_set_style_text_color(b, s.ble ? COLOR_TEXT : COLOR_MUTED, 0);
    lv_obj_set_style_text_color(w, wifi_color(), 0);
    return row;
}

lv_obj_t *link_ui_status_icons(lv_obj_t *parent, const lv_font_t *font) {
    return build_status_icons(parent, font, true);
}

lv_obj_t *link_ui_status_icons_preview(lv_obj_t *parent, const lv_font_t *font) {
    return build_status_icons(parent, font, false);
}

bool link_ui_connected(void) {
    return s.usb || s.usb_data || s.ble || s.wifi == deckpult_v0_WifiState_WIFI_STATE_CONNECTED;
}

void link_ui_set_links(bool usb, bool ble) {
    if (usb == s.usb && ble == s.ble) return;
    s.usb = usb;
    s.ble = ble;
    refresh_icons();
    changed();
}

void link_ui_set_usb_data(bool connected) {
    if (connected == s.usb_data) return;
    s.usb_data = connected;
    refresh_icons();
    changed();
}

void link_ui_set_wifi(int wifi_state) {
    if (wifi_state == s.wifi) return;
    s.wifi = wifi_state;
    refresh_icons();
    changed();
}

// ---- Hint ---------------------------------------------------------------------------------------------------------

static void hint_hide(lv_timer_t *t) {
    if (!t && s.hint_timer) lv_timer_delete(s.hint_timer);  // the timer deletes itself after it has run
    s.hint_timer = NULL;
    if (!s.hint) return;
    lv_obj_delete(s.hint);
    s.hint = NULL;
    changed();
}

static void hint_show(const char *message) {
    if (s.hint) lv_obj_delete(s.hint);
    s.hint = overlay_obj();
    lv_obj_set_clickable(s.hint, false);  // a toast: touches go to the tiles under it
    lv_obj_set_size(s.hint, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(s.hint, text_width(), 0);
    int32_t pad = lv_font_get_line_height(s.f.text) / 2;
    lv_obj_set_style_pad_hor(s.hint, pad * 2, 0);
    lv_obj_set_style_pad_ver(s.hint, pad, 0);
    lv_obj_set_style_radius(s.hint, pad * 2, 0);
    lv_obj_set_style_bg_color(s.hint, COLOR_HINT_BG, 0);
    lv_obj_set_style_bg_opa(s.hint, LV_OPA_COVER, 0);
    lv_obj_t *l = text(s.hint, message, s.f.text, COLOR_TEXT);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_max_width(l, text_width() - 4 * pad, 0);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    // Low on the screen; on a round one high enough that the box stays inside the circle.
    lv_obj_align(s.hint, LV_ALIGN_BOTTOM_MID, 0, s.cfg.round ? -s.cfg.height / 7 : -s.cfg.height / 16);
    if (s.hint_timer) lv_timer_delete(s.hint_timer);
    s.hint_timer = lv_timer_create(hint_hide, HINT_MS, NULL);
    lv_timer_set_repeat_count(s.hint_timer, 1);
    changed();
}

void link_ui_hint_no_computer(void) {
    if (s.hint && s.hint_timer) {  // already up: keep it there a bit longer
        lv_timer_reset(s.hint_timer);
        return;
    }
    hint_show(DECK_STR_HINT_NO_COMPUTER);
}

bool link_ui_hint_visible(void) { return s.hint != NULL; }

// Covers the page and takes its touches: the page must not get presses meant for this screen.
static lv_obj_t *full_screen(void) {
    lv_obj_t *o = overlay_obj();
    lv_obj_set_size(o, s.cfg.width, s.cfg.height);
    lv_obj_set_clickable(o, true);
    lv_obj_set_style_bg_color(o, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    if (s.cfg.round) lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(o, lv_font_get_line_height(s.f.text) / 2, 0);
    return o;
}

// ---- Pairing code -------------------------------------------------------------------------------------------------

static void keep_awake(lv_timer_t *t) {
    (void)t;
    lv_display_trigger_activity(NULL);
}

void link_ui_pairing_show(uint32_t code) {
    if (s.wake) s.wake();
    lv_display_trigger_activity(NULL);
    if (s.pairing) lv_obj_delete(s.pairing);
    s.code = code;
    if (s.hint) hint_hide(NULL);

    s.pairing = full_screen();

    text(s.pairing, LV_SYMBOL_BLUETOOTH, s.f.icon, COLOR_ACCENT);
    lv_obj_t *title = text(s.pairing, DECK_STR_PAIRING_TITLE, s.f.title, COLOR_TEXT);
    lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(title, text_width());

    // Two groups of three digits read back more easily than six in a row.
    char digits[8];
    snprintf(digits, sizeof(digits), "%03lu %03lu", (unsigned long)(code / 1000 % 1000), (unsigned long)(code % 1000));
    lv_obj_t *code_label = text(s.pairing, digits, s.f.number, COLOR_TEXT);
    lv_obj_set_style_text_letter_space(code_label, s.cfg.round ? 0 : 4, 0);  // round: keep clear of the edge

    lv_obj_t *hint = text(s.pairing, DECK_STR_PAIRING_ENTER_CODE, s.f.text, COLOR_MUTED);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(hint, text_width());

    if (!s.awake_timer) s.awake_timer = lv_timer_create(keep_awake, 1000, NULL);
    changed();
}

void link_ui_pairing_hide(bool failed) {
    if (s.awake_timer) lv_timer_delete(s.awake_timer);
    s.awake_timer = NULL;
    if (!s.pairing) return;
    lv_obj_delete(s.pairing);
    s.pairing = NULL;
    changed();
    if (failed) hint_show(DECK_STR_PAIRING_FAILED);
}

bool link_ui_pairing_visible(void) { return s.pairing != NULL; }

// ---- Firmware update ------------------------------------------------------------------------------------------------

void link_ui_update_show(int percent) {
    percent = LV_CLAMP(0, percent, 100);
    if (!s.update) {
        if (s.wake) s.wake();
        if (s.hint) hint_hide(NULL);
        s.update = full_screen();
        text(s.update, LV_SYMBOL_DOWNLOAD, s.f.icon, COLOR_ACCENT);
        s.update_title = text(s.update, "", s.f.title, COLOR_TEXT);
        lv_label_set_long_mode(s.update_title, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(s.update_title, text_width());
        // Two plain boxes: no animation, and drawn in one go between two pieces of the image.
        int32_t h = LV_MAX(lv_font_get_line_height(s.f.text) / 2, 6);
        lv_obj_t *track = lv_obj_create(s.update);
        lv_obj_remove_style_all(track);
        lv_obj_set_size(track, text_width(), h);
        lv_obj_set_style_radius(track, h / 2, 0);
        lv_obj_set_style_bg_color(track, COLOR_HINT_BG, 0);
        lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
        s.update_bar = lv_obj_create(track);
        lv_obj_remove_style_all(s.update_bar);
        lv_obj_set_style_radius(s.update_bar, h / 2, 0);
        lv_obj_set_style_bg_color(s.update_bar, COLOR_ACCENT, 0);
        lv_obj_set_style_bg_opa(s.update_bar, LV_OPA_COVER, 0);
        lv_obj_t *keep = text(s.update, DECK_STR_UPDATE_KEEP, s.f.text, COLOR_MUTED);
        lv_label_set_long_mode(keep, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(keep, text_width());
        s.update_percent = -1;
        changed();
    }
    lv_display_trigger_activity(NULL);  // no sleep meanwhile
    if (percent == s.update_percent) return;
    s.update_percent = percent;
    lv_label_set_text(s.update_title, percent == 100 ? DECK_STR_UPDATE_RESTARTING : DECK_STR_UPDATE_TITLE);
    int32_t h = LV_MAX(lv_font_get_line_height(s.f.text) / 2, 6);
    lv_obj_set_size(s.update_bar, LV_MAX(text_width() * percent / 100, h), h);
}

void link_ui_update_hide(void) {
    if (!s.update) return;
    lv_obj_delete(s.update);
    s.update = NULL;
    changed();
}

bool link_ui_update_visible(void) { return s.update != NULL; }
