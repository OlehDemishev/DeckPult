#include "deck_ui.h"

#include <math.h>

#define COLOR_BG lv_color_hex(0x0F1318)
#define COLOR_TILE lv_color_hex(0x1C232B)
#define COLOR_TILE_PRESSED lv_color_hex(0x2A3440)
#define COLOR_TILE_BORDER lv_color_hex(0x2B3540)
#define COLOR_TEXT lv_color_hex(0xE6EBF0)
#define COLOR_MUTED lv_color_hex(0x7D8994)

// Placeholder icons; a real layout replaces them.
static const char *const k_symbols[] = {
    LV_SYMBOL_HOME,  LV_SYMBOL_KEYBOARD,  LV_SYMBOL_AUDIO,     LV_SYMBOL_VOLUME_MAX, LV_SYMBOL_MUTE,
    LV_SYMBOL_PREV,  LV_SYMBOL_PLAY,      LV_SYMBOL_NEXT,      LV_SYMBOL_IMAGE,      LV_SYMBOL_DIRECTORY,
    LV_SYMBOL_EDIT,  LV_SYMBOL_COPY,      LV_SYMBOL_REFRESH,   LV_SYMBOL_SETTINGS,   LV_SYMBOL_POWER,
    LV_SYMBOL_BELL,  LV_SYMBOL_ENVELOPE,  LV_SYMBOL_LIST,      LV_SYMBOL_CHARGE,     LV_SYMBOL_EYE_OPEN,
};
#define SYMBOL_COUNT (sizeof(k_symbols) / sizeof(k_symbols[0]))

static const uint32_t k_accents[] = {0x4C9AFF, 0x2EC4B6, 0xFFB547, 0xFF6B6B, 0x9B7BFF};
#define ACCENT_COUNT (sizeof(k_accents) / sizeof(k_accents[0]))

typedef struct {
    const lv_font_t *icon;
    const lv_font_t *title;
    const lv_font_t *status;
    int32_t pad;     // outer margin
    int32_t gap;     // space between tiles
    int32_t bar_h;   // status bar height
} metrics_t;

static metrics_t metrics_for(deck_screen_class_t screen_class) {
    switch (screen_class) {
        case DECK_SCREEN_LARGE:
            return (metrics_t){&lv_font_montserrat_48, &lv_font_montserrat_28, &lv_font_montserrat_20, 20, 16, 56};
        case DECK_SCREEN_MEDIUM:
            return (metrics_t){&lv_font_montserrat_28, &lv_font_montserrat_20, &lv_font_montserrat_14, 12, 10, 40};
        default:
            return (metrics_t){&lv_font_montserrat_20, &lv_font_montserrat_20, &lv_font_montserrat_14, 8, 6, 32};
    }
}

static lv_obj_t *plain_obj(lv_obj_t *parent) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_scrollable(obj, false);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text_static(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static lv_obj_t *tile(lv_obj_t *parent, int32_t x, int32_t y, int32_t size, int32_t radius, unsigned index,
                      const lv_font_t *icon_font) {
    lv_obj_t *t = plain_obj(parent);
    lv_obj_set_pos(t, x, y);
    lv_obj_set_size(t, size, size);
    lv_obj_set_style_radius(t, radius, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(t, COLOR_TILE, 0);
    lv_obj_set_style_bg_color(t, COLOR_TILE_PRESSED, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_border_color(t, COLOR_TILE_BORDER, 0);
    lv_obj_set_clickable(t, true);

    lv_obj_t *icon = label(t, k_symbols[index % SYMBOL_COUNT], icon_font, lv_color_hex(k_accents[index % ACCENT_COUNT]));
    lv_obj_center(icon);
    return t;
}

// Capability indicators (dimmed: nothing is connected in Phase 0). USB only on boards with USB HID.
static void status_icons(lv_obj_t *parent, const deck_ui_config_t *cfg, const lv_font_t *font) {
    lv_obj_t *row = plain_obj(parent);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, lv_font_get_line_height(font) / 2, 0);
    if (cfg->usb_hid) label(row, LV_SYMBOL_USB, font, COLOR_MUTED);
    label(row, LV_SYMBOL_BLUETOOTH, font, COLOR_MUTED);
    label(row, LV_SYMBOL_WIFI, font, COLOR_MUTED);
}

static void build_grid(lv_obj_t *screen, const deck_ui_config_t *cfg, const metrics_t *m) {
    // Default grid per docs/BOARDS.md; the longer screen axis gets the larger count.
    int32_t major = 5, minor = 3;
    if (cfg->screen_class != DECK_SCREEN_LARGE) {
        int32_t short_side = LV_MIN(cfg->width, cfg->height);
        major = short_side >= 320 ? 4 : 3;
        minor = short_side >= 320 ? 3 : 2;
    }
    int32_t cols = cfg->width >= cfg->height ? major : minor;
    int32_t rows = cfg->width >= cfg->height ? minor : major;

    int32_t area_w = cfg->width - 2 * m->pad;
    int32_t area_h = cfg->height - m->bar_h - m->pad;
    int32_t size = LV_MIN((area_w - (cols - 1) * m->gap) / cols, (area_h - (rows - 1) * m->gap) / rows);
    int32_t grid_w = cols * size + (cols - 1) * m->gap;
    int32_t grid_h = rows * size + (rows - 1) * m->gap;
    int32_t x0 = (cfg->width - grid_w) / 2;
    int32_t y0 = m->bar_h + (area_h - grid_h) / 2;

    // Status bar: title and capability icons line up with the grid's outer edges.
    lv_obj_t *bar = plain_obj(screen);
    lv_obj_set_size(bar, cfg->width, m->bar_h);
    lv_obj_set_style_pad_hor(bar, x0, 0);
    lv_obj_t *title = label(bar, cfg->app_name, m->title, COLOR_TEXT);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);
    status_icons(bar, cfg, m->status);
    lv_obj_align(lv_obj_get_child(bar, -1), LV_ALIGN_RIGHT_MID, 0, 0);

    for (int32_t r = 0; r < rows; r++) {
        for (int32_t c = 0; c < cols; c++) {
            tile(screen, x0 + c * (size + m->gap), y0 + r * (size + m->gap), size, size / 8,
                 (unsigned)(r * cols + c), m->icon);
        }
    }
}

static void build_ring(lv_obj_t *screen, const deck_ui_config_t *cfg, const metrics_t *m) {
    enum { RING_TILES = 8 };
    int32_t d = LV_MIN(cfg->width, cfg->height);
    int32_t cx = cfg->width / 2, cy = cfg->height / 2;
    int32_t size = d * 11 / 60;                         // 44 px on a 240 px screen
    int32_t ring_r = d / 2 - m->pad - size / 2;         // tile centres sit on this circle

    for (int i = 0; i < RING_TILES; i++) {
        float a = (float)i * 6.2831853f / RING_TILES - 1.5707963f;  // first tile at 12 o'clock
        int32_t x = cx + (int32_t)lroundf(ring_r * cosf(a)) - size / 2;
        int32_t y = cy + (int32_t)lroundf(ring_r * sinf(a)) - size / 2;
        tile(screen, x, y, size, LV_RADIUS_CIRCLE, (unsigned)i, m->icon);
    }

    lv_obj_t *centre = plain_obj(screen);
    lv_obj_set_size(centre, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(centre, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(centre, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(centre, m->gap, 0);
    label(centre, cfg->app_name, m->title, COLOR_TEXT);
    status_icons(centre, cfg, m->status);
    lv_obj_center(centre);
}

void deck_ui_build(lv_obj_t *screen, const deck_ui_config_t *cfg) {
    metrics_t m = metrics_for(cfg->screen_class);
    lv_obj_clean(screen);
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_style_bg_color(screen, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    if (cfg->round) {
        build_ring(screen, cfg, &m);
    } else {
        build_grid(screen, cfg, &m);
    }
}
