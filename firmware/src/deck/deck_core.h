// Deck core: the device side of the layout protocol, without LVGL, Arduino or ESP-IDF (unit-tested on the host).
//
// Holds the active layout's manifest and only the current page decoded (the ESP32-C3 has no PSRAM, risk R2); every
// other page stays on flash until it is opened. Applies LayoutBegin / LayoutPage / LayoutCommit, TileUpdate,
// SettingsUpdate and ActivePage exactly as proto/deckpult.proto describes (tools/virtual-deck is the reference), keeps
// folders' back stack, toggle states and live tile values, and turns presses into sink calls: HID actions run on the
// device, KeyEvents go to the host.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck_default.h"
#include "deck_store.h"
#include "proto/deckpult.pb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DECK_CHANGED_PAGE,      // another page (or layout) is current: rebuild everything
    DECK_CHANGED_TILE,      // one tile of the current page shows something else (key_id given)
    DECK_CHANGED_SETTINGS,  // settings changed (brightness, sleep, ...)
    DECK_CHANGED_CLOCK,     // the host told the time (deck_clock)
    DECK_CHANGED_ICON,      // an uploaded icon was stored (key_id = its icon id): tiles showing it can draw it now
    DECK_CHANGED_OTHER_PAGE,  // a tile of a page that is NOT shown changed (key_id = that page's id): its picture is stale
    DECK_CHANGED_SIDE,      // the side strips show something else (volume, mute, music, computer gone)
    DECK_CHANGED_WEATHER,   // the host sent a new weather report
    DECK_CHANGED_SCREEN,    // the host turns the screen off (key_id "off") or wakes it ("on"); nothing is stored
    DECK_CHANGED_QUESTION,  // the host sent a question, changed it or ended it (key_id "show": open it now)
} deck_change_t;

typedef struct {
    void *ctx;
    // Run `count` HID actions of tile page_id/key_id on the device, waiting delays_ms[i] (if present) after action i.
    // Next PR: USB / BLE HID.
    void (*run_hid)(void *ctx, const char *page_id, const char *key_id, const deckpult_v0_HidAction *actions,
                    pb_size_t count, const uint32_t *delays_ms, pb_size_t delays_count);
    // Send a KeyEvent to the host. Phase 2: transports.
    void (*send_key_event)(void *ctx, const deckpult_v0_KeyEvent *event);
    // Something the UI shows changed. May be called from inside deck_press(); the UI must not rebuild synchronously.
    void (*changed)(void *ctx, deck_change_t what, const char *key_id);
    // Send an EncoderEvent (virtual encoder drag/tap) to the host (Phase 4). May be NULL.
    void (*send_encoder_event)(void *ctx, const deckpult_v0_EncoderEvent *event);
    // Send a QuestionAnswer to the host (D-071). May be NULL.
    void (*send_question_answer)(void *ctx, const deckpult_v0_QuestionAnswer *answer);
} deck_sinks_t;

// What a tile shows now: layout values, the toggle's "on" state and the host's live values combined.
typedef struct {
    const deckpult_v0_Tile *tile;
    const char *label;
    const char *icon_id;
    uint32_t bg_color;       // 0 = default tile colour
    bool live_color;         // the host sent bg_color with a TileUpdate; it is not the layout's
    const char *value_text;  // "" = none
    float progress;          // < 0 = hidden
    bool on;                 // toggle state
    uint8_t encoder_layer;   // 0..2 for virtual encoders
} deck_tile_view_t;

// ---- Side strips (D-051, docs/ARCHITECTURE.md "Side strips"): controls beside the grid, the same on every page. They are
// not part of the layout. Their messages use the reserved page id DECK_SIDE_PAGE, which no layout page can have ('@').
#define DECK_SIDE_PAGE "@side"

typedef enum { DECK_MEDIA_NONE, DECK_MEDIA_PAUSED, DECK_MEDIA_PLAYING } deck_media_t;

typedef struct {
    bool host;     // a computer that serves the strips is linked: it sent its state
    float volume;  // 0..1, < 0 = the computer's output has no volume control
    bool muted;
    deck_media_t media;
    bool media_host;  // the computer takes the music keys itself; otherwise they are HID media keys
} deck_side_t;

// ---- Weather for the panel that a swipe down opens (D-052, docs/ARCHITECTURE.md "Panels"). The host sends ready-made
// texts as updates of the reserved page DECK_WEATHER_PAGE. Kept until the deck restarts, also without the host.
#define DECK_WEATHER_PAGE "@weather"
#define DECK_WEATHER_HOURS 5

typedef struct {
    char label[48];
    char value[24];
    char icon[16];  // clear, night, partly, partly_night, cloud, fog, rain, snow, storm
} deck_weather_item_t;

typedef struct {
    deck_weather_item_t now;       // city, temperature, icon; no value = no weather
    deck_weather_item_t text;      // label: "Light rain"
    deck_weather_item_t feel;      // label: "Feels like 1°, wind 5 m/s"
    deck_weather_item_t hours[DECK_WEATHER_HOURS];  // "15", "4°", icon
    deck_weather_item_t tomorrow;  // "Tomorrow", "-1° – 5°", icon
    deck_weather_item_t time;      // label: "Updated 14:05"; sent last
} deck_weather_t;

typedef struct deck deck_t;

// `store` must be opened; the deck uses its layout, or the default layout if it has none, and its settings.
deck_t *deck_create(deck_store_t *store, const deck_screen_t *screen, const deck_sinks_t *sinks);
void deck_destroy(deck_t *deck);

// ---- Host messages. Each returns true, or false with `error` filled (code + message; the transport sets
// in_reply_to). Callers keep ownership of the message and release it.
bool deck_layout_begin(deck_t *deck, const deckpult_v0_LayoutBegin *msg, deckpult_v0_Error *error);
bool deck_layout_page(deck_t *deck, const deckpult_v0_LayoutPage *msg, deckpult_v0_Error *error);
bool deck_layout_commit(deck_t *deck, const deckpult_v0_LayoutCommit *msg, deckpult_v0_Error *error);
bool deck_tile_update(deck_t *deck, const deckpult_v0_TileUpdate *msg, deckpult_v0_Error *error);
bool deck_settings_update(deck_t *deck, const deckpult_v0_SettingsUpdate *msg, deckpult_v0_Error *error);
bool deck_active_page(deck_t *deck, const deckpult_v0_ActivePage *msg, deckpult_v0_Error *error);
// One chunk of an uploaded icon (docs/EDITOR.md "Icons"): checked byte by byte as it arrives and written straight to
// flash, never collected in RAM. Offset 0 (re)starts an icon; the last chunk stores it if the content fits the id.
// BAD_ICON_CHUNK for a bad id, size, gap or content (the upload is dropped), STORAGE_FULL when the flash is full.
bool deck_icon_chunk(deck_t *deck, const deckpult_v0_IconChunk *msg, deckpult_v0_Error *error);
// Dispatches the bodies above; any other body is ERROR_CODE_UNEXPECTED_MESSAGE (Hello, Ping, ... are the transport's).
bool deck_handle_host_message(deck_t *deck, const deckpult_v0_Envelope *msg, deckpult_v0_Error *error);
// The link to the host is gone: a half-sent layout and a half-sent icon are discarded.
void deck_link_lost(deck_t *deck);

// ---- The host's question (D-071, docs/CLAUDE-QUESTIONS.md). In RAM only, and only while a computer is linked.
// The question to show, NULL = none.
const deckpult_v0_Question *deck_question(const deck_t *deck);
// The question opens by itself on the current page: the host named that page and the user has not closed this question.
bool deck_question_here(const deck_t *deck);
// A key was pressed and the host has not answered yet: only CLOSE works.
bool deck_question_waiting(const deck_t *deck);
// A key of the question. False if the question has no such key now.
bool deck_question_press(deck_t *deck, deckpult_v0_QuestionAction action);
// No computer is linked any more: the question goes.
void deck_question_drop(deck_t *deck);

// ---- Answers for the host (the link manager sends them, docs/EDITOR.md)
// LayoutState of the active layout (missing_icons heap-allocated: release with pb_release). False if out of memory.
bool deck_layout_state(const deck_t *deck, deckpult_v0_LayoutState *out);
// True once after a LayoutCommit took effect or an icon was stored: a LayoutState is due on the link that sent it.
bool deck_take_state_due(deck_t *deck);
// LayoutPageRequest: the encoded page in a malloc'd buffer with `headroom` free bytes in front (for the envelope's
// header) and 4 spare bytes at the end; *len = the page's bytes. BAD_LAYOUT for another revision, UNKNOWN_PAGE for an
// index that does not exist.
bool deck_read_page(const deck_t *deck, const deckpult_v0_LayoutPageRequest *req, size_t headroom, uint8_t **buf,
                    size_t *len, deckpult_v0_Error *error);
// IconRequest: up to `max` bytes of the icon from req->offset into `out`; *total = the icon file's size.
// UNKNOWN_ICON if there is no such icon or the offset is at or past its end.
bool deck_read_icon(const deck_t *deck, const deckpult_v0_IconRequest *req, uint8_t *out, size_t max, size_t *n,
                    uint32_t *total, deckpult_v0_Error *error);
// For the UI: the stored icon file (malloc'd, checked: header and length fit). False if not stored.
bool deck_icon_file(const deck_t *deck, const char *icon_id, uint8_t **data, size_t *len);

// ---- Presses on the current page. Every press is DOWN ... UP, with LONG in between for a long press.
// HID tiles and HID toggles act on DOWN, folders on UP; host tiles (HOST, WIDGET, ENCODER, host toggles) send a
// KeyEvent for each of DOWN, LONG and UP. UP always goes to the tile that got DOWN, even if the page changed since.
// Returns false if `key_id` is not on the current page (DOWN) or no press is active (LONG, UP).
bool deck_press(deck_t *deck, const char *key_id, deckpult_v0_PressType press);
// Ends an active press as if the finger was lifted elsewhere (UP to the host, no folder change). No-op otherwise.
void deck_press_cancel(deck_t *deck);
bool deck_pressing(const deck_t *deck);
// Virtual encoder gesture on the current page: delta != 0 for drag steps, pressed = true for tap (cycles layer 0..2).
bool deck_encoder(deck_t *deck, const char *key_id, int32_t delta, bool pressed);
// Side strips. Volume and lock go to the computer; home, play/pause, next and the colours are done on the device.
const deck_side_t *deck_side(const deck_t *deck);
void deck_side_volume(deck_t *deck, int32_t delta_percent);  // also ends mute; shown at once, the host corrects it
void deck_side_mute(deck_t *deck);
void deck_side_lock(deck_t *deck);
void deck_side_media(deck_t *deck, deckpult_v0_MediaKey key);
void deck_side_home(deck_t *deck);  // opens the start page
// Dark or light colours: changed and kept here at once; the computer learns what was chosen (key "light" or "dark").
void deck_side_light(deck_t *deck, bool light);
const deck_weather_t *deck_weather(const deck_t *deck);
// Opens page `index` and forgets the way back. False if it is the current one or does not exist.
bool deck_open_page(deck_t *deck, uint16_t index);
// Whether the current page itself says what a swipe in `direction` does (also if that is nothing).
bool deck_swipe_bound(const deck_t *deck, deckpult_v0_SwipeDirection direction);
// Runs the swipe action configured for `direction` on the current page (or the default: LEFT -> next page, RIGHT ->
// previous page, UP/DOWN -> none). Returns true if the swipe did something.
bool deck_swipe(deck_t *deck, deckpult_v0_SwipeDirection direction);
// Resolves what `direction` would do on the current page without executing it. If it switches to another page, writes
// its index into `*target_page` (else -1). Returns the effective SwipeAction (NONE if nothing would happen).
deckpult_v0_SwipeAction deck_swipe_preview(const deck_t *deck, deckpult_v0_SwipeDirection direction,
                                           int32_t *target_page);
// Loads a copy of page `index` for interactive swipe preview (release with pb_release(deckpult_v0_Page_fields, out)).
bool deck_load_page_preview(const deck_t *deck, uint16_t index, deckpult_v0_Page *out);

// ---- State for the UI and tests
const deckpult_v0_Page *deck_current_page(const deck_t *deck);
uint16_t deck_current_page_index(const deck_t *deck);
deck_tile_view_t deck_tile_view(const deck_t *deck, const deckpult_v0_Tile *tile);
deck_tile_view_t deck_tile_view_for_page(const deck_t *deck, uint16_t page_index, const deckpult_v0_Tile *tile);
const deck_manifest_t *deck_manifest(const deck_t *deck);  // of the layout in use (default layout included)
const deckpult_v0_SettingsUpdate *deck_settings(const deck_t *deck);  // every field set
// The time of day the host told last, in seconds since midnight; -1 before it told one. The UI counts on from there.
int32_t deck_clock(const deck_t *deck);
const deck_screen_t *deck_screen(const deck_t *deck);  // as it stands now: width and height follow deck_rotation()
typedef enum {
    DECK_TRANS_NONE = 0,
    DECK_TRANS_LEFT,   // next page / swipe left (incoming enters from right)
    DECK_TRANS_RIGHT,  // previous page / swipe right (incoming enters from left)
    DECK_TRANS_UP,     // open folder / swipe up (incoming glides up)
    DECK_TRANS_DOWN,   // back / swipe down (incoming glides down)
} deck_trans_dir_t;

// 0, 90, 180 or 270: how far the active layout wants the deck turned clockwise.
uint16_t deck_rotation(const deck_t *deck);
const char *deck_wallpaper(const deck_t *deck);
deckpult_v0_PageTransition deck_transition(const deck_t *deck);
deck_trans_dir_t deck_take_trans_dir(deck_t *deck);
// The folder tile behind the last page switch, as an index into the tiles of the page it is on (the one that was left for
// DECK_TRANS_UP, the one shown now for DECK_TRANS_DOWN). -1 = none. Valid until the direction is taken.
int deck_trans_tile(const deck_t *deck);
// Page that "back" leads to, -1 = none.
int deck_back_page(const deck_t *deck);
bool deck_is_default_layout(const deck_t *deck);
// Page mode and grid after automatic choices and clamping (3x2 ... 8x5 per docs/SPEC.md).
deckpult_v0_PageMode deck_page_mode(const deck_t *deck, const deckpult_v0_Page *page);
void deck_page_grid(const deck_t *deck, const deckpult_v0_Page *page, uint32_t *cols, uint32_t *rows);

#ifdef __cplusplus
}
#endif
