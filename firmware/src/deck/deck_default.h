// Screen classes, automatic page modes and the first-boot layout and settings. Plain C.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck_store.h"
#include "proto/deckpult.pb.h"

#ifdef __cplusplus
extern "C" {
#endif

// Screen classes from docs/BOARDS.md; the board profile's "screen_class" picks one.
typedef enum { DECK_SCREEN_SMALL, DECK_SCREEN_MEDIUM, DECK_SCREEN_LARGE } deck_screen_class_t;

typedef struct {
    int32_t width;
    int32_t height;
    bool round;
    deck_screen_class_t screen_class;
} deck_screen_t;

// What PAGE_MODE_UNSPECIFIED means on this screen: grid on medium and large screens, ring on small round ones,
// carousel on small rectangular ones (docs/BOARDS.md).
deckpult_v0_PageMode deck_auto_mode(const deck_screen_t *screen);
// Default grid when a page leaves cols/rows at 0: 5x3 on large screens, 4x3 or 3x2 on medium ones (by the short side),
// 3x2 on small ones; the longer screen axis gets the larger count.
void deck_auto_grid(const deck_screen_t *screen, uint32_t *cols, uint32_t *rows);

// First-boot layout: page "home" (Cmd/Win+Space, previous, play/pause, next, a folder) and page "volume"
// (volume down, mute, volume up, back). Labels come from i18n/en.json at build time (deck_strings.h).
#define DECK_DEFAULT_LAYOUT_ID "default"
void deck_default_manifest(deck_manifest_t *out);  // page_ids malloc'd; free with deck_manifest_free
// Fills `out` like a decoded page (heap fields), so pb_release(deckpult_v0_Page_fields, out) frees it.
bool deck_default_page(uint16_t index, const deck_screen_t *screen, deckpult_v0_Page *out);

void deck_default_settings(deckpult_v0_SettingsUpdate *out);

#ifdef __cplusplus
}
#endif
