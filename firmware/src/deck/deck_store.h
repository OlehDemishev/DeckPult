// Layout and settings storage on flash (LittleFS on the device, a temp directory in tests). Plain C.
//
// Files under the store root:
//   layout          manifest of the active layout: generation, layout id, revision, start page, page ids (+ CRC32)
//   l<gen>/p<i>     page i of generation <gen>: an encoded deckpult.v0.Page (+ CRC32)
//   settings        an encoded deckpult.v0.SettingsUpdate with every field set (+ CRC32)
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

typedef char deck_page_id_t[DECK_ID_SIZE];

typedef struct {
    char layout_id[40];
    uint32_t revision;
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
} deck_store_t;

// Recovers from an interrupted upload, loads and checks the manifest and every page of the active layout. Never fails:
// without a usable layout, gen stays 0.
void deck_store_open(deck_store_t *s, const deck_fs_t *fs);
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

void deck_manifest_free(deck_manifest_t *m);

#ifdef __cplusplus
}
#endif
