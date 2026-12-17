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
