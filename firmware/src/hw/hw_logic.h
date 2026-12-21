// Pure logic of the hardware layer: no ESP-IDF, no Arduino, no I/O. Compiled into the firmware and into the host unit
// tests (simulator/tests/hw_logic_test.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t x;
    int32_t y;
} deck_point_t;

// --- Touch records ---------------------------------------------------------------------------------------------------
// Each parser returns the number of touch points found (0 = finger lifted) and writes the first one to *first.

// GT911: `status` is register 0x814E (bit 7 = new data ready, bits 0-3 = point count). Returns -1 if no new data is
// ready yet (keep the previous state) or the count is invalid. `points` are the 8-byte records from 0x814F.
int deck_gt911_point_count(uint8_t status, int max_points);
void deck_gt911_point(const uint8_t *record, deck_point_t *out);

// CST816S/D: `regs` are the 5 bytes from register 0x02 (finger count, X high, X low, Y high, Y low).
int deck_cst816_parse(const uint8_t regs[5], deck_point_t *first);

// ST77922 built-in touch: `info` is register 0x0010 (bit 3 = touch data present); `records` are `count` 7-byte records
// from register 0x0014 (byte 0 bit 7 = valid, X = byte0[5:0]:byte1, Y = byte2[5:0]:byte3).
int deck_st77922_parse(uint8_t info, const uint8_t *records, int count, deck_point_t *first);

// --- Coordinates -----------------------------------------------------------------------------------------------------
// Maps a raw touch point to screen pixels. Mirroring applies in the controller's own axes (before the swap), the same
// order as esp_lcd_touch; the result is clamped to the screen.
deck_point_t deck_touch_map(deck_point_t raw, int32_t width, int32_t height, bool swap_xy, bool mirror_x,
                            bool mirror_y);

// --- Contact filter --------------------------------------------------------------------------------------------------
// A controller sometimes reports "no touch" (or fails to answer) for a moment while the finger is still down, or while
// it is being lifted. Taken literally, one tap becomes two. A finger that has not moved therefore counts as lifted only
// after DECK_TOUCH_HOLD_MS without a touch. A moving finger is released at once: waiting would cost a swipe its speed.
#define DECK_TOUCH_HOLD_MS 60
#define DECK_TOUCH_MOVE_PX 12   // from the first point: from here on it is a drag (DRAG_SLOP in deck_ui.c)
#define DECK_TOUCH_OTHER_PX 24  // a touch that comes back farther away than this is another finger

typedef struct {
    bool down, moved, lost;
    uint32_t lost_ms;
    deck_point_t start, last;
} deck_touch_filter_t;  // all zero = no finger

// One reading: `touching` and, if so, its screen point in *p. Returns whether a finger is down; *p becomes its point
// (the last one while there is none).
bool deck_touch_filter(deck_touch_filter_t *f, bool touching, deck_point_t *p, uint32_t now_ms);

// Widens [*x1, *x2] so that x1 and the width are multiples of `align` (panels that need 4-pixel aligned updates).
void deck_align_x(int32_t *x1, int32_t *x2, int32_t align);

// --- Turned display --------------------------------------------------------------------------------------------------
typedef struct {
    int32_t x1, y1, x2, y2;  // inclusive, like lv_area_t
} deck_area_t;

// Where an area of the turned picture lies on the panel. `width` x `height` is the panel's native size, `quarter_turns`
// (0..3) how far the deck is turned clockwise = LVGL's lv_display_rotation_t.
deck_area_t deck_turn_area(deck_area_t area, int32_t width, int32_t height, int quarter_turns);
// Copies w x h 16-bit pixels, turned to match deck_turn_area(). Strides in pixels; `dst` is the area's top left corner
// on the panel (or in a packed buffer). The buffers must not overlap.
void deck_turn_pixels(const uint16_t *src, int32_t src_stride, int32_t w, int32_t h, uint16_t *dst, int32_t dst_stride,
                      int quarter_turns);

// --- Backlight -------------------------------------------------------------------------------------------------------
// LEDC duty for 0..100 % (values above 100 count as 100). `max_duty` is (1 << resolution) - 1.
uint32_t deck_backlight_ledc_duty(uint8_t percent, uint32_t max_duty, bool active_high);

typedef struct {
    bool enable;      // backlight enable output (off only at 0 %)
    uint8_t pwm;      // value for the expander's PWM register, 0..255
} deck_expander_backlight_t;

// Waveshare IO expander backlight. The vendor code writes min(value, 97) * 255 / 100 to the PWM register, where value
// is 0..100 and, with `inverted`, 100 is dark; the clamp keeps the PWM from switching the panel fully off, so 0 % also
// drops the enable output.
deck_expander_backlight_t deck_backlight_expander(uint8_t percent, bool inverted);
#define DECK_EXPANDER_PWM_MAX_VALUE 97  // vendor limit (Waveshare io_extension.c, IO_EXTENSION_Pwm_Output)

// --- IO expander guard -----------------------------------------------------------------------------------------------
// Returns `requested` with every bit of `forbidden_high` cleared. Every write of the expander's output register goes
// through this, so a bit that must stay low (7B: bit 5 routes USB to CAN) can never be set.
uint8_t deck_expander_guard(uint8_t requested, uint8_t forbidden_high);

#ifdef __cplusplus
}
#endif
