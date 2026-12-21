#pragma once

#include <lvgl.h>
#include <stdbool.h>
#include <stdint.h>

// Builds one of the built-in procedural abstract wallpapers ("wp:<name>") inside `layer` sized w x h.
// On boards with PSRAM (and in the desktop simulator) the wallpaper is rasterised once into a flat RGB565 image buffer
// matching the display's byte order so page transitions blit it at full frame rate; boards without PSRAM fall back to
// lightweight LVGL vector objects. Returns true if a wallpaper was applied, false for empty/unknown id (solid dark).
bool deck_wallpaper_build(lv_obj_t *layer, const char *id, int32_t w, int32_t h);

// Releases the cached wallpaper pixel buffer, if any (call before destroying the screen/layer).
void deck_wallpaper_free(void);

// Returns the cached RGB565 wallpaper image descriptor if one is currently built, else NULL.
const lv_image_dsc_t *deck_wallpaper_image(void);
