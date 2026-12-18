// Settle curve of a page swipe (pure C, no LVGL): moves the picture offset from where the finger let go to its target
// (a full page or 0) starting with the finger's speed and slowing to a stop without going past the target.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t x0, x1;   // start and end offset (px)
    float m0;         // start slope in px per whole animation (Hermite tangent), 0 <= m0 <= 3 * |x1 - x0| along the move
    uint32_t dur_ms;  // 0 = nothing to do
} deck_settle_t;

// v0: the finger's speed along the offset axis in px/s (any sign). Speed against the move counts as 0. The duration
// is chosen so the curve starts at v0 (3 * distance / v0), but stays in [min_ms, max_ms]; a speed that is too high for
// min_ms is cut so the curve cannot overshoot.
void deck_settle_init(deck_settle_t *s, int32_t x0, int32_t x1, int32_t v0, uint32_t min_ms, uint32_t max_ms);
// Offset after t ms (t >= dur_ms gives x1). Never beyond [x0, x1].
int32_t deck_settle_pos(const deck_settle_t *s, uint32_t t_ms);
// Speed in px/s after t ms (0 at and after the end).
int32_t deck_settle_vel(const deck_settle_t *s, uint32_t t_ms);

#ifdef __cplusplus
}
#endif
