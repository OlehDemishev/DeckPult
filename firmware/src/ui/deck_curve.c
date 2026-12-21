#include "deck_curve.h"

void deck_settle_init(deck_settle_t *s, int32_t x0, int32_t x1, int32_t v0, uint32_t min_ms, uint32_t max_ms) {
    s->x0 = x0;
    s->x1 = x1;
    int32_t delta = x1 - x0;
    float dist = (float)(delta < 0 ? -delta : delta);
    if (delta == 0) {
        s->m0 = 0;
        s->dur_ms = 0;
        return;
    }
    if (min_ms < 1) min_ms = 1;
    if (max_ms < min_ms) max_ms = min_ms;
    float v_along = (float)(delta < 0 ? -v0 : v0);  // speed toward the target
    if (v_along < 1.0f) v_along = 0.0f;
    float dur = (float)max_ms;
    if (v_along > 0.0f) {
        float want = 3000.0f * dist / v_along;
        if (want < dur) dur = want;
    }
    if (dur < (float)min_ms) dur = (float)min_ms;
    float m0 = v_along * dur / 1000.0f;  // px over the whole animation
    if (m0 > 3.0f * dist) m0 = 3.0f * dist;  // cubic with end slope 0 is monotone up to 3 * distance
    s->m0 = delta < 0 ? -m0 : m0;
    s->dur_ms = (uint32_t)(dur + 0.5f);
}

int32_t deck_settle_pos(const deck_settle_t *s, uint32_t t_ms) {
    if (s->dur_ms == 0 || t_ms >= s->dur_ms) return s->x1;
    float u = (float)t_ms / (float)s->dur_ms;
    float u2 = u * u, u3 = u2 * u;
    float h10 = u3 - 2.0f * u2 + u;
    float h01 = -2.0f * u3 + 3.0f * u2;
    float p = (float)s->x0 + h10 * s->m0 + h01 * (float)(s->x1 - s->x0);
    int32_t r = (int32_t)(p + (p < 0 ? -0.5f : 0.5f));
    int32_t lo = s->x0 < s->x1 ? s->x0 : s->x1, hi = s->x0 < s->x1 ? s->x1 : s->x0;
    return r < lo ? lo : (r > hi ? hi : r);
}

int32_t deck_settle_vel(const deck_settle_t *s, uint32_t t_ms) {
    if (s->dur_ms == 0 || t_ms >= s->dur_ms) return 0;
    float u = (float)t_ms / (float)s->dur_ms;
    float u2 = u * u;
    float d10 = 3.0f * u2 - 4.0f * u + 1.0f;
    float d01 = -6.0f * u2 + 6.0f * u;
    float dp_du = d10 * s->m0 + d01 * (float)(s->x1 - s->x0);
    return (int32_t)(dp_du * 1000.0f / (float)s->dur_ms);
}
