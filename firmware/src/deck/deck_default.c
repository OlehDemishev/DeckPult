#include "deck_default.h"

#include <stdlib.h>
#include <string.h>

#include "pb_decode.h"
#include "deck_strings.h"  // generated from i18n/en.json by firmware/scripts/gen_strings.py

deckpult_v0_PageMode deck_auto_mode(const deck_screen_t *screen) {
    if (screen->screen_class != DECK_SCREEN_SMALL) return deckpult_v0_PageMode_PAGE_MODE_GRID;
    return screen->round ? deckpult_v0_PageMode_PAGE_MODE_RING : deckpult_v0_PageMode_PAGE_MODE_CAROUSEL;
}

void deck_auto_grid(const deck_screen_t *screen, uint32_t *cols, uint32_t *rows) {
    uint32_t major = 3, minor = 2;
    if (screen->screen_class == DECK_SCREEN_LARGE) {
        major = 5;
        minor = 3;
    } else if (screen->screen_class == DECK_SCREEN_MEDIUM && (screen->width < screen->height ? screen->width : screen->height) >= 320) {
        major = 4;
        minor = 3;
    }
    bool landscape = screen->width >= screen->height;
    *cols = landscape ? major : minor;
    *rows = landscape ? minor : major;
}

// ---- Default layout ------------------------------------------------------------------------------------------------

#define HID_GUI 8         // Hotkey.modifiers bit for Cmd / Win
#define HID_KEY_SPACE 0x2C

typedef struct {
    const char *key_id;
    const char *label;
    const char *icon_id;
    deckpult_v0_TileKind kind;
    deckpult_v0_MediaKey media;   // HID tile: a media key, or
    uint32_t modifiers, keycode;  // a hotkey
    const char *target_page_id;   // FOLDER ("" = back)
} default_tile_t;

#define MEDIA(key, label, icon, media) {key, label, icon, deckpult_v0_TileKind_TILE_KIND_HID, media, 0, 0, NULL}
#define FOLDER(key, label, icon, target) \
    {key, label, icon, deckpult_v0_TileKind_TILE_KIND_FOLDER, deckpult_v0_MediaKey_MEDIA_KEY_UNSPECIFIED, 0, 0, target}

static const default_tile_t k_home[] = {
    {"search", DECK_STR_TILE_SEARCH, "sym:keyboard", deckpult_v0_TileKind_TILE_KIND_HID,
     deckpult_v0_MediaKey_MEDIA_KEY_UNSPECIFIED, HID_GUI, HID_KEY_SPACE, NULL},
    MEDIA("prev", DECK_STR_TILE_PREVIOUS, "sym:prev", deckpult_v0_MediaKey_MEDIA_KEY_PREV),
    MEDIA("play", DECK_STR_TILE_PLAY_PAUSE, "sym:play", deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE),
    MEDIA("next", DECK_STR_TILE_NEXT, "sym:next", deckpult_v0_MediaKey_MEDIA_KEY_NEXT),
    FOLDER("volume", DECK_STR_TILE_VOLUME, "sym:volume_max", "volume"),
};

static const default_tile_t k_volume[] = {
    MEDIA("vol_down", DECK_STR_TILE_VOLUME_DOWN, "sym:volume_mid", deckpult_v0_MediaKey_MEDIA_KEY_VOLUME_DOWN),
    MEDIA("mute", DECK_STR_TILE_MUTE, "sym:mute", deckpult_v0_MediaKey_MEDIA_KEY_MUTE),
    MEDIA("vol_up", DECK_STR_TILE_VOLUME_UP, "sym:volume_max", deckpult_v0_MediaKey_MEDIA_KEY_VOLUME_UP),
    FOLDER("back", DECK_STR_TILE_BACK, "sym:left", ""),
};

static const struct {
    const char *page_id;
    const char *name;
    const default_tile_t *tiles;
    uint16_t count;
} k_pages[] = {
    {"home", DECK_STR_PAGE_HOME, k_home, sizeof(k_home) / sizeof(k_home[0])},
    {"volume", DECK_STR_TILE_VOLUME, k_volume, sizeof(k_volume) / sizeof(k_volume[0])},
};
#define PAGE_COUNT (sizeof(k_pages) / sizeof(k_pages[0]))

#define COPY(dst, src) strncpy(dst, src, sizeof(dst) - 1)

void deck_default_manifest(deck_manifest_t *out) {
    memset(out, 0, sizeof(*out));
    COPY(out->layout_id, DECK_DEFAULT_LAYOUT_ID);
    COPY(out->start_page_id, k_pages[0].page_id);
    out->page_ids = calloc(PAGE_COUNT, sizeof(deck_page_id_t));
    if (!out->page_ids) return;  // page_count stays 0: the caller treats it as "no pages"
    out->page_count = PAGE_COUNT;
    for (uint16_t i = 0; i < PAGE_COUNT; i++) COPY(out->page_ids[i], k_pages[i].page_id);
}

bool deck_default_page(uint16_t index, const deck_screen_t *screen, deckpult_v0_Page *out) {
    memset(out, 0, sizeof(*out));
    if (index >= PAGE_COUNT) return false;
    uint32_t cols, rows;
    deck_auto_grid(screen, &cols, &rows);
    COPY(out->page_id, k_pages[index].page_id);
    COPY(out->name, k_pages[index].name);
    out->mode = deckpult_v0_PageMode_PAGE_MODE_UNSPECIFIED;  // grid, ring or carousel by screen class
    out->tiles = calloc(k_pages[index].count, sizeof(deckpult_v0_Tile));
    if (!out->tiles) return false;
    out->tiles_count = k_pages[index].count;
    for (uint16_t i = 0; i < k_pages[index].count; i++) {
        const default_tile_t *d = &k_pages[index].tiles[i];
        deckpult_v0_Tile *t = &out->tiles[i];
        COPY(t->key_id, d->key_id);
        COPY(t->label, d->label);
        COPY(t->icon_id, d->icon_id);
        t->col = i % cols;
        t->row = i / cols;
        t->col_span = t->row_span = 1;
        t->kind = d->kind;
        if (d->target_page_id) COPY(t->target_page_id, d->target_page_id);
        if (d->kind != deckpult_v0_TileKind_TILE_KIND_HID) continue;
        t->hid_actions = calloc(1, sizeof(deckpult_v0_HidAction));
        if (!t->hid_actions) {
            pb_release(deckpult_v0_Page_fields, out);
            return false;
        }
        t->hid_actions_count = 1;
        if (d->media) {
            t->hid_actions->which_kind = deckpult_v0_HidAction_media_tag;
            t->hid_actions->kind.media = d->media;
        } else {
            t->hid_actions->which_kind = deckpult_v0_HidAction_hotkey_tag;
            t->hid_actions->kind.hotkey.modifiers = d->modifiers;
            t->hid_actions->kind.hotkey.keycodes_count = 1;
            t->hid_actions->kind.hotkey.keycodes[0] = d->keycode;
        }
    }
    return true;
}

void deck_default_settings(deckpult_v0_SettingsUpdate *out) {
    *out = (deckpult_v0_SettingsUpdate)deckpult_v0_SettingsUpdate_init_zero;
    out->has_brightness = true;
    out->brightness = 100;
    out->has_sleep_after_s = true;
    out->sleep_after_s = 0;  // never
    out->has_screensaver = true;
    COPY(out->screensaver, "off");
    out->has_host_switch_mode = true;
    COPY(out->host_switch_mode, "tile");
    out->has_language = true;
    COPY(out->language, "en");
    out->has_light = true;
    out->light = false;
}
