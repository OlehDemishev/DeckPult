#include "test_screen.h"

#include <stdio.h>

#include "deck_strings.h"  // generated from i18n/en.json (scripts/gen_strings.py)
#include "fonts/deck_fonts.h"
#include "link_ui.h"

#define COLOR_MARKER lv_color_hex(0xFFB547)

static lv_obj_t *s_marker;
static lv_obj_t *s_coords;
static bool s_touch_ok;
static int32_t s_marker_size;
static lv_obj_t *s_button;
static void (*s_send_hotkey)(void);

// Text font for the button (it may hold DE / UK letters): the deck font of this screen class, as deck_ui.c links it.
static const lv_font_t *button_font(deck_screen_class_t screen_class) {
    (void)screen_class;
#if defined(DECK_UI_ONLY_SMALL)
    return &deck_font_16;
#elif defined(DECK_UI_ONLY_MEDIUM)
    return &deck_font_20;
#elif defined(DECK_UI_ONLY_LARGE)
    return &deck_font_28;
#else
    return screen_class == DECK_SCREEN_SMALL ? &deck_font_16
         : screen_class == DECK_SCREEN_MEDIUM ? &deck_font_20 : &deck_font_28;
#endif
}

static void button_event(lv_event_t *e) {
    (void)e;
    if (s_send_hotkey) s_send_hotkey();
}

static lv_obj_t *box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, lv_color_t bg) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static void touch_event(lv_event_t *e) {
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    lv_event_code_t code = lv_event_get_code(e);
    deck_test_screen_show_touch(p.x, p.y, code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING);
}

void deck_test_screen_build(lv_obj_t *screen, const deck_ui_config_t *cfg, bool touch_ok, void (*send_hotkey)(void)) {
    const int32_t w = cfg->width, h = cfg->height, d = LV_MIN(w, h);
    const lv_font_t *big = cfg->screen_class == DECK_SCREEN_SMALL ? &deck_font_20 : &deck_font_28;
    const lv_font_t *mid = cfg->screen_class == DECK_SCREEN_LARGE ? &deck_font_28 : &deck_font_20;
    s_touch_ok = touch_ok;
    s_send_hotkey = send_hotkey;

    lv_obj_clean(screen);
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    // Content area: the screen minus a margin, or the square inside the circle on round screens.
    int32_t side_w = cfg->round ? d * 7 / 10 : w - 2 * (d / 20);
    int32_t side_h = cfg->round ? d * 7 / 10 : h - 2 * (d / 20);
    int32_t x0 = (w - side_w) / 2, y0 = (h - side_h) / 2;

    // R, G, B: pure primaries side by side in the top 40 % of the content area.
    static const uint32_t colours[3] = {0xFF0000, 0x00FF00, 0x0000FF};
    static const char *const letters[3] = {"R", "G", "B"};
    int32_t band_h = side_h * 40 / 100, col_w = side_w / 3;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = box(screen, x0 + i * col_w, y0, i == 2 ? side_w - 2 * col_w : col_w, band_h,
                          lv_color_hex(colours[i]));
        lv_obj_center(text(b, letters[i], big, i == 1 ? lv_color_black() : lv_color_white()));
    }

    // App name with the link icons, live touch coordinates and the Cmd+Space button in the lower part.
    lv_obj_t *info = lv_obj_create(screen);
    lv_obj_remove_style_all(info);
    lv_obj_set_clickable(info, false);
    lv_obj_set_pos(info, x0, y0 + band_h);
    lv_obj_set_size(info, side_w, side_h - band_h);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(info, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *title = lv_obj_create(info);
    lv_obj_remove_style_all(title);
    lv_obj_set_clickable(title, false);
    lv_obj_set_size(title, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(title, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(title, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(title, lv_font_get_line_height(mid) / 2, 0);
    text(title, cfg->app_name, mid, lv_color_white());
    link_ui_status_icons(title, &deck_icon_22);
    s_coords = text(info, touch_ok ? "X -  Y -" : LV_SYMBOL_WARNING, mid, touch_ok ? lv_color_white() : COLOR_MARKER);
    if (!touch_ok) lv_obj_set_style_text_font(s_coords, &deck_icon_22, 0);

    const lv_font_t *bf = button_font(cfg->screen_class);
    int32_t bpad = lv_font_get_line_height(bf) / 3;
    s_button = lv_obj_create(info);
    lv_obj_remove_style_all(s_button);
    lv_obj_set_size(s_button, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(s_button, bpad * 2, 0);
    lv_obj_set_style_pad_ver(s_button, bpad, 0);
    lv_obj_set_style_radius(s_button, bpad * 2, 0);
    lv_obj_set_style_bg_opa(s_button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_button, lv_color_hex(0x1C232B), 0);
    lv_obj_set_style_bg_color(s_button, lv_color_hex(0x3A4652), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(s_button, COLOR_MARKER, 0);
    lv_obj_set_style_border_width(s_button, 2, 0);
    lv_obj_set_event_bubble(s_button, true);  // the marker still follows the finger
    lv_obj_set_event_bubble(info, true);
    lv_obj_add_event_cb(s_button, button_event, LV_EVENT_PRESSED, NULL);
    text(s_button, DECK_STR_TEST_SEND_HOTKEY, bf, lv_color_white());

    // Outline on the outermost pixels: a 1 px rectangle, or a 2 px circle on round panels.
    lv_obj_t *outline = lv_obj_create(screen);
    lv_obj_remove_style_all(outline);
    lv_obj_set_clickable(outline, false);
    lv_obj_set_size(outline, w, h);
    lv_obj_set_style_border_color(outline, lv_color_white(), 0);
    lv_obj_set_style_border_opa(outline, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(outline, cfg->round ? 2 : 1, 0);
    if (cfg->round) lv_obj_set_style_radius(outline, LV_RADIUS_CIRCLE, 0);

    // Touch marker, hidden until the first touch.
    s_marker_size = LV_MAX(16, d / 12);
    s_marker = lv_obj_create(screen);
    lv_obj_remove_style_all(s_marker);
    lv_obj_set_clickable(s_marker, false);
    lv_obj_set_hidden(s_marker, true);
    lv_obj_set_size(s_marker, s_marker_size, s_marker_size);
    lv_obj_set_style_radius(s_marker, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(s_marker, COLOR_MARKER, 0);
    lv_obj_set_style_border_width(s_marker, 3, 0);
    lv_obj_set_style_border_opa(s_marker, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_marker, COLOR_MARKER, 0);

    lv_obj_add_event_cb(screen, touch_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(screen, touch_event, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(screen, touch_event, LV_EVENT_RELEASED, NULL);
}

bool deck_test_screen_button_center(int32_t *x, int32_t *y) {
    if (!s_button) return false;
    lv_obj_update_layout(s_button);
    lv_area_t a;
    lv_obj_get_coords(s_button, &a);
    *x = (a.x1 + a.x2) / 2;
    *y = (a.y1 + a.y2) / 2;
    return true;
}

void deck_test_screen_show_touch(int32_t x, int32_t y, bool pressed) {
    if (!s_marker) return;
    lv_obj_set_pos(s_marker, x - s_marker_size / 2, y - s_marker_size / 2);
    lv_obj_set_style_bg_opa(s_marker, pressed ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_hidden(s_marker, false);
    if (s_touch_ok) lv_label_set_text_fmt(s_coords, "X %d  Y %d", (int)x, (int)y);
}
