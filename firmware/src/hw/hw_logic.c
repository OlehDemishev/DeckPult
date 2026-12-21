#include "hw_logic.h"

int deck_gt911_point_count(uint8_t status, int max_points) {
    if (!(status & 0x80)) return -1;  // buffer not ready: no new report since the last read
    int count = status & 0x0F;
    if (count > 5) return -1;         // GT911 reports at most 5 points; anything else is a bad read
    return count < max_points ? count : max_points;
}

void deck_gt911_point(const uint8_t *record, deck_point_t *out) {
    // record: track id, X low, X high, Y low, Y high, size low, size high, reserved
    out->x = record[1] | (int32_t)record[2] << 8;
    out->y = record[3] | (int32_t)record[4] << 8;
}

int deck_cst816_parse(const uint8_t regs[5], deck_point_t *first) {
    int count = regs[0] & 0x0F;
    if (count == 0) return 0;
    first->x = (int32_t)(regs[1] & 0x0F) << 8 | regs[2];  // upper bits of the high bytes are event flags
    first->y = (int32_t)(regs[3] & 0x0F) << 8 | regs[4];
    return 1;  // single touch
}

int deck_st77922_parse(uint8_t info, const uint8_t *records, int count, deck_point_t *first) {
    if (!(info & 0x08)) return 0;
    int found = 0;
    for (int i = 0; i < count; i++) {
        const uint8_t *r = records + i * 7;
        if (!(r[0] & 0x80)) continue;
        if (found == 0) {
            first->x = (int32_t)(r[0] & 0x3F) << 8 | r[1];
            first->y = (int32_t)(r[2] & 0x3F) << 8 | r[3];
        }
        found++;
    }
    return found;
}

static int32_t clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

deck_point_t deck_touch_map(deck_point_t raw, int32_t width, int32_t height, bool swap_xy, bool mirror_x,
                            bool mirror_y) {
    // The controller's own axes: with swap_xy its X runs along the screen's height.
    int32_t raw_w = swap_xy ? height : width, raw_h = swap_xy ? width : height;
    deck_point_t p = {clamp(raw.x, 0, raw_w - 1), clamp(raw.y, 0, raw_h - 1)};
    if (mirror_x) p.x = raw_w - 1 - p.x;
    if (mirror_y) p.y = raw_h - 1 - p.y;
    if (swap_xy) {
        int32_t t = p.x;
        p.x = p.y;
        p.y = t;
    }
    return p;
}

static bool farther(deck_point_t a, deck_point_t b, int32_t px) {
    int32_t dx = a.x - b.x, dy = a.y - b.y;
    return dx >= px || dx <= -px || dy >= px || dy <= -px;
}

bool deck_touch_filter(deck_touch_filter_t *f, bool touching, deck_point_t *p, uint32_t now_ms) {
    if (touching && !f->down) {
        *f = (deck_touch_filter_t){.down = true, .start = *p, .last = *p};
    } else if (touching) {
        if (f->lost && farther(*p, f->last, DECK_TOUCH_OTHER_PX)) {
            f->down = f->lost = false;  // another finger: end this contact now, the next reading starts the new one
        } else {
            f->lost = false;
            f->last = *p;
            if (farther(*p, f->start, DECK_TOUCH_MOVE_PX)) f->moved = true;
        }
    } else if (f->down) {
        if (!f->lost) f->lost = true, f->lost_ms = now_ms;
        if (f->moved || now_ms - f->lost_ms >= DECK_TOUCH_HOLD_MS) f->down = f->lost = false;
    }
    *p = f->last;
    return f->down;
}

void deck_align_x(int32_t *x1, int32_t *x2, int32_t align) {
    if (align <= 1) return;
    *x1 -= *x1 % align;
    *x2 += align - 1 - *x2 % align;
}

uint32_t deck_backlight_ledc_duty(uint8_t percent, uint32_t max_duty, bool active_high) {
    if (percent > 100) percent = 100;
    uint32_t duty = (uint32_t)((uint64_t)max_duty * percent / 100);
    return active_high ? duty : max_duty - duty;
}

deck_expander_backlight_t deck_backlight_expander(uint8_t percent, bool inverted) {
    if (percent > 100) percent = 100;
    uint8_t value = inverted ? (uint8_t)(100 - percent) : percent;
    if (value > DECK_EXPANDER_PWM_MAX_VALUE) value = DECK_EXPANDER_PWM_MAX_VALUE;
    deck_expander_backlight_t out = {percent > 0, (uint8_t)(value * 255 / 100)};
    return out;
}

uint8_t deck_expander_guard(uint8_t requested, uint8_t forbidden_high) { return requested & (uint8_t)~forbidden_high; }

deck_area_t deck_turn_area(deck_area_t a, int32_t width, int32_t height, int quarter_turns) {
    switch (quarter_turns) {  // the same mapping as LVGL's lv_display_rotate_area(), which touches are turned back with
        case 1: return (deck_area_t){a.y1, height - 1 - a.x2, a.y2, height - 1 - a.x1};
        case 2: return (deck_area_t){width - 1 - a.x2, height - 1 - a.y2, width - 1 - a.x1, height - 1 - a.y1};
        case 3: return (deck_area_t){width - 1 - a.y2, a.x1, width - 1 - a.y1, a.x2};
        default: return a;
    }
}

void deck_turn_pixels(const uint16_t *src, int32_t src_stride, int32_t w, int32_t h, uint16_t *dst, int32_t dst_stride,
                      int quarter_turns) {
    enum { BLOCK = 16 };  // small squares: both sides stay in the cache when the buffers are in PSRAM
    for (int32_t by = 0; by < h; by += BLOCK) {
        int32_t y_end = by + BLOCK < h ? by + BLOCK : h;
        for (int32_t bx = 0; bx < w; bx += BLOCK) {
            int32_t x_end = bx + BLOCK < w ? bx + BLOCK : w;
            for (int32_t y = by; y < y_end; y++) {
                const uint16_t *s = src + y * src_stride + bx;
                uint16_t *d;
                int32_t step;
                switch (quarter_turns) {
                    case 1: d = dst + (w - 1 - bx) * dst_stride + y, step = -dst_stride; break;
                    case 2: d = dst + (h - 1 - y) * dst_stride + (w - 1 - bx), step = -1; break;
                    case 3: d = dst + bx * dst_stride + (h - 1 - y), step = dst_stride; break;
                    default: d = dst + y * dst_stride + bx, step = 1; break;
                }
                for (int32_t x = bx; x < x_end; x++, d += step) *d = *s++;
            }
        }
    }
}
