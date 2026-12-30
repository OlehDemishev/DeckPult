// The colours of the deck's own UI, dark or light (D-058). Tiles mix theirs from these in deck_ui.c. The editor's
// colors.ts has those its preview needs (colors.test.ts compares them).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool light;
    uint32_t bg;
    uint32_t tile;        // a tile without a colour, cards, side strips
    uint32_t tint_base;   // what a tile's colour is mixed into while the tile is at rest
    uint32_t text;
    uint32_t muted;
    uint32_t caption;     // under the time or another text of a neutral tile
    uint32_t dot;         // pages that are not shown, in the status bar
    uint32_t fill;        // the volume in its strip
    uint32_t box;         // hints, the track of the update bar
    uint32_t accent;      // links, the current page in the overview
    uint32_t warn;
    uint32_t red;         // today
    uint32_t question, question_edge, question_text;  // the card of the host's question
    uint32_t cloud, moon, flake;                      // weather signs, on `tile`
} deck_theme_t;

extern const deck_theme_t *deck_theme;  // never NULL; dark until set

void deck_theme_set(bool light);

// The background as RGB565, native byte order.
uint16_t deck_theme_bg565(void);

#ifdef __cplusplus
}
#endif
