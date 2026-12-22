// Layout and settings storage on flash (LittleFS on the device, a temp directory in tests). Plain C.
//
// Files under the store root:
//   layout          manifest of the active layout: generation, layout id, revision, start page, page ids,
//                   quarter turns if turned (+ CRC32)
//   l<gen>/p<i>     page i of generation <gen>: an encoded deckpult.v0.Page (+ CRC32)
//   settings        an encoded deckpult.v0.SettingsUpdate with every field set (+ CRC32)
//   icons/<id>      an uploaded icon file, docs/EDITOR.md "Icons" (+ CRC32); <id> is "i-" + 20 hex digits
//   icons/upload.tmp  the icon being uploaded, written chunk by chunk, renamed to icons/<id> once complete and checked
//   *.tmp           written first, then renamed over the real file
// A new layout is staged into the next generation's directory; it becomes active in one atomic step, the rename of
// layout.tmp to layout. Power loss at any moment leaves either the old or the new layout. deck_store_open() deletes
// what an interrupted upload left behind; a corrupt manifest, page or settings file is logged and ignored (the caller
// then uses the default layout or settings).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck_fs.h"
#include "proto/deckpult.pb.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DECK_MAX_PAGES 32           // pages per layout (each page id lives in RAM: 24 bytes)
#define DECK_MAX_PAGE_FILE 32768    // bytes; an encoded page larger than this is rejected
#define DECK_ID_SIZE 24             // = sizeof(Page.page_id), proto/deckpult.options
#define DECK_ICON_ID_LEN 22         // "i-" + 20 lowercase hex digits
#define DECK_ICON_HEADER 12         // docs/EDITOR.md "Icons": magic, width, height, colours, 0
#define DECK_ICON_MAX_FILE (DECK_ICON_HEADER + 4 * 256 + 128 * 128)  // 17 420 bytes

typedef char deck_page_id_t[DECK_ID_SIZE];

typedef struct {
    char layout_id[40];
    uint32_t revision;
    uint16_t rotation;                 // 0, 90, 180 or 270: how far the deck is turned clockwise
    uint8_t transition;                // deckpult_v0_PageTransition (0 = default slide)
    char wallpaper[DECK_ID_SIZE];      // "" = solid dark, or "wp:<name>"
    char start_page_id[DECK_ID_SIZE];  // never empty in a stored manifest
    uint16_t page_count;
    deck_page_id_t *page_ids;          // malloc'd, page_count entries
} deck_manifest_t;

typedef struct {
    const deck_fs_t *fs;
    uint32_t gen;              // generation of the active layout, 0 = none stored
    deck_manifest_t manifest;  // the active layout's manifest when gen != 0
    uint32_t stage_gen;        // generation being staged, 0 = none
    uint32_t writes;           // files written since open (lets tests check that nothing needless is written)
    uint32_t icon_crc;         // running CRC of icons/upload.tmp
} deck_store_t;

// Recovers from an interrupted upload, loads and checks the manifest and every page of the active layout. Never fails:
// without a usable layout, gen stays 0.
void deck_store_open(deck_store_t *s, const deck_fs_t *fs);
// There is a layout on flash that this firmware could not use, and it is still there: only on a file system that is read-only
// (deck_fs_read_only), because open() deletes it otherwise.
bool deck_store_unusable(const deck_store_t *s);
void deck_store_close(deck_store_t *s);

// Decodes page `index` of the active layout into `out` (zeroed first; release with pb_release on success).
bool deck_store_load_page(const deck_store_t *s, uint16_t index, deckpult_v0_Page *out);

// Staging: begin discards anything staged before. A failed step leaves the active layout untouched.
bool deck_store_stage_begin(deck_store_t *s);
bool deck_store_stage_page(deck_store_t *s, uint16_t index, const deckpult_v0_Page *page);
void deck_store_stage_abort(deck_store_t *s);
// Makes the staged pages the active layout (manifest copied). On failure the old layout stays active.
bool deck_store_commit(deck_store_t *s, const deck_manifest_t *m);

// Settings: load returns false (and leaves `out` alone) if there is no usable file.
bool deck_store_load_settings(deck_store_t *s, deckpult_v0_SettingsUpdate *out);
bool deck_store_save_settings(deck_store_t *s, const deckpult_v0_SettingsUpdate *settings);

// Read-back of the active layout (LayoutPageRequest): the encoded page as stored. `out` needs len + 4 bytes (the CRC is
// read and checked there too).
bool deck_store_page_size(const deck_store_t *s, uint16_t index, size_t *len);
bool deck_store_page_read(const deck_store_t *s, uint16_t index, uint8_t *out, size_t len);

// ---- Icons
bool deck_icon_id_valid(const char *id);  // exactly "i-" + 20 lowercase hex digits
// Upload: `first` creates icons/upload.tmp, later calls append. False if the flash refused (full).
bool deck_store_icon_write(deck_store_t *s, bool first, const uint8_t *data, size_t len);
// The upload is complete and checked: CRC appended, renamed to icons/<id> (replacing an equal file). False if the flash
// refused; the temp file is then removed.
bool deck_store_icon_commit(deck_store_t *s, const char *id);
void deck_store_icon_abort(deck_store_t *s);
// Up to `max` bytes of icon `id` from `offset`; *total = the icon file's size (without the CRC). False if there is no
// such icon or offset >= *total.
bool deck_store_icon_read(const deck_store_t *s, const char *id, size_t offset, uint8_t *out, size_t max, size_t *n,
                          size_t *total);
// The whole icon file (malloc'd, CRC checked, without the CRC). False if missing, corrupt or out of memory.
bool deck_store_icon_load(const deck_store_t *s, const char *id, uint8_t **data, size_t *len);
// Calls `cb` for every stored icon id. Removing icons is allowed afterwards, not from inside `cb`.
typedef void (*deck_icon_cb)(void *arg, const char *id);
void deck_store_icons(const deck_store_t *s, deck_icon_cb cb, void *arg);
void deck_store_icon_remove(deck_store_t *s, const char *id);

void deck_manifest_free(deck_manifest_t *m);

#ifdef __cplusplus
}
#endif
