/* LVGL configuration shared by the firmware (PlatformIO) and the desktop simulator (CMake).
 * Only the options DeckPult changes are listed; everything else keeps the default from lv_conf_internal.h.
 * The simulator defines DECKPULT_SIM_SDL when it is built with an SDL window. */
#ifndef LV_CONF_H
#define LV_CONF_H

/* RGB565: what the Tier 1 panels take, and half the buffer size of 32-bit colour (matters on the ESP32-C3). */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565
/* 60 Hz refresh cadence for smooth page transitions (LVGL default is 33 ms / 30 Hz). */
#define LV_DEF_REFR_PERIOD 16
/* Flat page snapshots in PSRAM let S3 boards run 60 FPS cross-slide/fade transitions with zero widget redraws. */
#define LV_USE_SNAPSHOT 1

/* Use the C library heap. On the S3 boards Arduino routes large malloc()s to PSRAM; the C3 has no PSRAM and uses the
 * internal heap (risk R2 in docs/SPEC.md). */
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CUSTOM /* src/ui/lv_mem_psram.c: keeps internal RAM free for Bluetooth */
#else
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#endif
#define LV_USE_STDLIB_STRING LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_CLIB

#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 0 /* firmware and simulator register their own print callback */
/* Tile labels that need two lines may also wrap after a slash ("Play/Pause"). */
#define LV_TXT_BREAK_CHARS " ,.;:-_)]}/"

/* Fonts used by src/ui/deck_ui.c (tile icons, titles, status bar). Montserrat includes the LV_SYMBOL_* glyphs. */
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_48 1

#ifdef DECKPULT_SIM_SDL
#define LV_USE_SDL 1
#define LV_SDL_INCLUDE_PATH "SDL2/SDL.h"
#endif

#endif /* LV_CONF_H */
