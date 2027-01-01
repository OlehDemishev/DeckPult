#include "deck_core.h"
#include "deck_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deck_alloc.h"
#include "deck_sha256.h"
#include "hw/log.h"
#include "pb_decode.h"  // pb_release
#include "pb_encode.h"

#define BACK_DEPTH 8     // folder levels remembered for "back"; deeper nesting forgets the oldest
#define LIVE_MAX 64      // tiles with live values (TileUpdate, toggle state) across all pages
#define GRID_MAX_COLS 8  // docs/EDITOR.md: cols and rows 1 to 8 each (8x5 landscape, 5x8 portrait, docs/SPEC.md)
#define GRID_MAX_ROWS 8
// Distinct uploaded icons of one layout that the deck tracks (11 bytes of RAM each). A layout with more still works,
// but unused icons are then not deleted (the scan cannot tell used from unused) and LayoutState lists the first ones.
#define USED_ICONS_MAX 256
#define MISSING_MAX 64   // LayoutState.missing_icons
#define ICON_CHUNK_MAX 4096

// Live values of one tile, set by TileUpdate or a HID toggle press. A new layout clears them all.
typedef struct {
    uint16_t page;
    bool on;
    uint8_t layer;
    bool has_label, has_icon_id, has_bg_color, has_value_text, has_progress;
    char key_id[DECK_ID_SIZE];
    char label[48];
    char icon_id[24];
    char value_text[32];
    uint32_t bg_color;
    float progress;
} live_t;

typedef struct {
    char id[DECK_ICON_ID_LEN + 1];
    bool present;  // stored on flash
} used_icon_t;

struct deck {
    deck_store_t *store;
    deck_screen_t native;  // as built
    deck_screen_t screen;  // as the active layout turns it
    deck_sinks_t sinks;

    bool use_default;  // the store has no layout: pages come from deck_default_page()
    deck_manifest_t default_manifest;
    uint16_t current;
    deckpult_v0_Page page;  // the current page, the only one decoded
    uint16_t back[BACK_DEPTH];
    int16_t back_tile[BACK_DEPTH];  // the folder tile on that page, -1 = opened another way
    uint8_t back_count;
    deck_trans_dir_t trans_dir;  // direction of the last page switch (consumed by UI)
    int16_t trans_tile;          // deck_trans_tile()

    live_t *live;
    uint16_t live_count, live_cap;

    struct {
        bool active;
        deckpult_v0_LayoutBegin begin;
        bool *received;
        deck_page_id_t *ids;
    } staged;

    struct {
        bool active;
        bool host;    // KeyEvents for DOWN / LONG / UP
        bool folder;  // navigate on UP
        deckpult_v0_KeyEvent event;
        char target[DECK_ID_SIZE];
    } press;

    deckpult_v0_SettingsUpdate settings;
    int32_t clock_s;  // what the host told last, -1 = nothing yet
    deck_side_t side;
    deck_weather_t weather;
    struct {
        deckpult_v0_Question q;  // id "" = none
        bool waiting;
        char closed[DECK_ID_SIZE];  // the question the user closed: it does not open by itself again
    } question;

    // Uploaded icons the active layout uses, in the order of their first use (computed at boot and at each commit).
    used_icon_t *used;
    uint16_t used_count, used_cap;
    bool used_complete;  // every page was read and the list did not overflow: unused icons may be deleted
    bool state_due;      // a LayoutState is owed (commit took effect, icon stored)

    // The icon being uploaded: checked byte by byte, hashed and written to flash chunk by chunk.
    struct {
        bool active;
        char id[DECK_ICON_ID_LEN + 1];
        uint32_t total, received;
        uint8_t header[DECK_ICON_HEADER];
        uint32_t colors;
        deck_sha256_t *sha;
    } icon;
};

#define COPY(dst, src) snprintf(dst, sizeof(dst), "%s", src)

static bool fail(deckpult_v0_Error *error, deckpult_v0_ErrorCode code, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    error->code = code;
    vsnprintf(error->message, sizeof(error->message), fmt, args);
    va_end(args);
    error->in_reply_to = 0;
    return false;
}

static void notify(deck_t *d, deck_change_t what, const char *key_id) {
    if (d->sinks.changed) d->sinks.changed(d->sinks.ctx, what, key_id);
}

// ---- Pages ---------------------------------------------------------------------------------------------------------

static const deck_manifest_t *manifest(const deck_t *d) {
    return d->use_default ? &d->default_manifest : &d->store->manifest;
}

static int find_page(const deck_t *d, const char *page_id) {
    const deck_manifest_t *m = manifest(d);
    for (uint16_t i = 0; i < m->page_count; i++)
        if (strcmp(m->page_ids[i], page_id) == 0) return i;
    return -1;
}

static const deckpult_v0_Tile *find_tile(const deckpult_v0_Page *page, const char *key_id) {
    for (pb_size_t i = 0; i < page->tiles_count; i++)
        if (strcmp(page->tiles[i].key_id, key_id) == 0) return &page->tiles[i];
    return NULL;
}

static bool load_page(const deck_t *d, uint16_t index, deckpult_v0_Page *out) {
    return d->use_default ? deck_default_page(index, &d->screen, out) : deck_store_load_page(d->store, index, out);
}

static void use_default_layout(deck_t *d);

// Makes page `index` current; the previous page is released first, so only one page is decoded at a time.
static void open_page(deck_t *d, uint16_t index) {
    pb_release(deckpult_v0_Page_fields, &d->page);
    memset(&d->page, 0, sizeof(d->page));
    d->current = index;
    d->trans_tile = -1;  // the caller knows better if a folder was opened or closed
    if (load_page(d, index, &d->page)) return;
    if (!d->use_default) {
        deck_log("deck: cannot load page %u; switching to the default layout", index);
        use_default_layout(d);
        return;
    }
    deck_log("deck: cannot build default page %u (out of memory?)", index);  // shows an empty page
}

static void clear_live(deck_t *d) {
    free(d->live);
    d->live = NULL;
    d->live_count = d->live_cap = 0;
}

// The active layout decides how the deck stands; a quarter turn swaps width and height.
static void take_orientation(deck_t *d) {
    d->screen = d->native;
    if (manifest(d)->rotation % 180) {
        d->screen.width = d->native.height;
        d->screen.height = d->native.width;
    }
}

static void open_start_page(deck_t *d) {
    take_orientation(d);
    int start = find_page(d, manifest(d)->start_page_id);
    d->back_count = 0;
    open_page(d, start > 0 ? (uint16_t)start : 0);
}

static void use_default_layout(deck_t *d) {
    d->use_default = true;
    clear_live(d);
    open_start_page(d);
}

// ---- Uploaded icons the layout uses --------------------------------------------------------------------------------

static used_icon_t *find_used(const deck_t *d, const char *id) {
    for (uint16_t i = 0; i < d->used_count; i++)
        if (strcmp(d->used[i].id, id) == 0) return &d->used[i];
    return NULL;
}

static void add_used(deck_t *d, const char *id) {
    if (!deck_icon_id_valid(id) || find_used(d, id)) return;
    if (d->used_count == d->used_cap) {  // grows as needed: the list stays small on the ESP32-C3 (risk R2)
        uint16_t cap = d->used_cap ? (uint16_t)(d->used_cap * 2) : 8;
        used_icon_t *grown = cap <= USED_ICONS_MAX ? realloc(d->used, cap * sizeof(used_icon_t)) : NULL;
        if (!grown) {
            if (d->used_complete) deck_log("deck: cannot list more than %u uploaded icons", (unsigned)d->used_count);
            d->used_complete = false;  // unused icons are then kept, never a used one deleted
            return;
        }
        d->used = grown;
        d->used_cap = cap;
    }
    COPY(d->used[d->used_count].id, id);
    d->used[d->used_count++].present = false;
}

static void mark_present(void *arg, const char *id) {
    used_icon_t *u = find_used(arg, id);
    if (u) u->present = true;
}

// Reads every page of the active layout once (one decoded page at a time) and lists the uploaded icons it uses.
static void collect_used_icons(deck_t *d) {
    free(d->used);
    d->used = NULL;
    d->used_count = d->used_cap = 0;
    d->used_complete = true;
    if (d->use_default) return;  // the default layout has built-in icons only
    for (uint16_t i = 0; i < manifest(d)->page_count; i++) {
        deckpult_v0_Page page;
        if (!load_page(d, i, &page)) {
            d->used_complete = false;
            continue;
        }
        for (pb_size_t t = 0; t < page.tiles_count; t++) {
            add_used(d, page.tiles[t].icon_id);
            if (page.tiles[t].toggle_on) add_used(d, page.tiles[t].toggle_on->icon_id);
        }
        pb_release(deckpult_v0_Page_fields, &page);
    }
    deck_store_icons(d->store, mark_present, d);
}

typedef struct {
    const deck_t *d;
    char (*ids)[DECK_ICON_ID_LEN + 1];
    size_t count, cap;
} unused_t;

static void note_unused(void *arg, const char *id) {
    unused_t *u = arg;
    if (find_used(u->d, id)) return;
    if (u->count == u->cap) {
        size_t cap = u->cap ? u->cap * 2 : 8;
        void *grown = realloc(u->ids, cap * sizeof(u->ids[0]));
        if (!grown) return;  // the rest stays until the next commit or boot
        u->ids = grown;
        u->cap = cap;
    }
    COPY(u->ids[u->count++], id);
}

// Deletes stored icons the active layout does not use. Power loss at any point is harmless: the layout that is active
// on flash is the one whose icons are kept, and the next boot runs this again.
static void remove_unused_icons(deck_t *d) {
    if (!d->used_complete) {
        deck_log("deck: not every page could be read; unused icons are kept");
        return;
    }
    unused_t u = {.d = d};
    deck_store_icons(d->store, note_unused, &u);
    for (size_t i = 0; i < u.count; i++) deck_store_icon_remove(d->store, u.ids[i]);
    if (u.count) deck_log("deck: removed %u icons the layout does not use", (unsigned)u.count);
    free(u.ids);
}

// ---- Live tile values ----------------------------------------------------------------------------------------------

static live_t *find_live(const deck_t *d, uint16_t page, const char *key_id) {
    for (uint16_t i = 0; i < d->live_count; i++)
        if (d->live[i].page == page && strcmp(d->live[i].key_id, key_id) == 0) return &d->live[i];
    return NULL;
}

static live_t *live_entry(deck_t *d, uint16_t page, const char *key_id) {
    live_t *live = find_live(d, page, key_id);
    if (live) return live;
    if (d->live_count == d->live_cap) {
        if (d->live_cap >= LIVE_MAX) return NULL;
        uint16_t cap = d->live_cap + 8;
        live_t *grown = realloc(d->live, sizeof(live_t) * cap);
        if (!grown) return NULL;
        d->live = grown;
        d->live_cap = cap;
    }
    live = &d->live[d->live_count++];
    memset(live, 0, sizeof(*live));
    live->page = page;
    COPY(live->key_id, key_id);
    return live;
}

// ---- Settings: absent = unchanged -----------------------------------------------------------------------------------

static void merge_settings(deckpult_v0_SettingsUpdate *into, const deckpult_v0_SettingsUpdate *s) {
    if (s->has_brightness) into->brightness = s->brightness > 100 ? 100 : s->brightness;
    if (s->has_sleep_after_s) into->sleep_after_s = s->sleep_after_s;
    if (s->has_screensaver) COPY(into->screensaver, s->screensaver);
    if (s->has_host_switch_mode) COPY(into->host_switch_mode, s->host_switch_mode);
    if (s->has_language) COPY(into->language, s->language);
    if (s->has_light) into->light = s->light;
}

// ---- Create / destroy ----------------------------------------------------------------------------------------------

deck_t *deck_create(deck_store_t *store, const deck_screen_t *screen, const deck_sinks_t *sinks) {
    deck_t *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->store = store;
    d->native = *screen;
    d->sinks = *sinks;
    deck_default_manifest(&d->default_manifest);
    deck_default_settings(&d->settings);
    d->clock_s = -1;
    d->side.volume = -1;
    deckpult_v0_SettingsUpdate stored;
    // Merged, so a file written by an older firmware with fewer fields still leaves every field set.
    if (deck_store_load_settings(store, &stored)) merge_settings(&d->settings, &stored);
    deck_text_set_language(d->settings.language);
    d->use_default = store->gen == 0;
    if (d->use_default) deck_log("deck: no stored layout; using the default layout");
    open_start_page(d);
    // Also finishes a clean-up that power loss interrupted after a commit.
    collect_used_icons(d);
    remove_unused_icons(d);
    return d;
}

static void drop_staged(deck_t *d) {
    if (d->staged.active) deck_store_stage_abort(d->store);
    free(d->staged.received);
    free(d->staged.ids);
    memset(&d->staged, 0, sizeof(d->staged));
}

static void drop_icon(deck_t *d) {
    if (d->icon.active) deck_store_icon_abort(d->store);
    deck_sha256_free(d->icon.sha);
    memset(&d->icon, 0, sizeof(d->icon));
}

void deck_destroy(deck_t *d) {
    if (!d) return;
    drop_staged(d);
    drop_icon(d);
    free(d->used);
    pb_release(deckpult_v0_Page_fields, &d->page);
    deck_manifest_free(&d->default_manifest);
    clear_live(d);
    free(d);
}

// ---- Layout upload -------------------------------------------------------------------------------------------------

bool deck_layout_begin(deck_t *d, const deckpult_v0_LayoutBegin *msg, deckpult_v0_Error *error) {
    drop_staged(d);
    if (msg->page_count > DECK_MAX_PAGES) {
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT, "%lu pages, at most %d supported",
                    (unsigned long)msg->page_count, DECK_MAX_PAGES);
    }
    if (msg->rotation % 90 || msg->rotation > 270) {
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT, "rotation %lu", (unsigned long)msg->rotation);
    }
    if (msg->transition > deckpult_v0_PageTransition_PAGE_TRANSITION_NONE) {
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT, "transition %d", (int)msg->transition);
    }
    size_t n = msg->page_count ? msg->page_count : 1;
    d->staged.received = calloc(n, sizeof(bool));
    d->staged.ids = calloc(n, sizeof(deck_page_id_t));
    if (!d->staged.received || !d->staged.ids) {
        drop_staged(d);
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNSPECIFIED, "out of memory");
    }
    if (!deck_store_stage_begin(d->store)) {
        drop_staged(d);
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_STORAGE_FULL, "cannot prepare flash for the layout");
    }
    d->staged.active = true;
    d->staged.begin = *msg;
    return true;
}

bool deck_layout_page(deck_t *d, const deckpult_v0_LayoutPage *msg, deckpult_v0_Error *error) {
    const deckpult_v0_ErrorCode bad = deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT;
    if (!d->staged.active) return fail(error, bad, "LayoutPage without LayoutBegin");
    if (msg->revision != d->staged.begin.revision) {
        return fail(error, bad, "LayoutPage revision %lu, expected %lu", (unsigned long)msg->revision,
                    (unsigned long)d->staged.begin.revision);
    }
    if (msg->index >= d->staged.begin.page_count) {
        return fail(error, bad, "LayoutPage index %lu out of range", (unsigned long)msg->index);
    }
    if (!msg->has_page) return fail(error, bad, "LayoutPage without page");
    if (!deck_store_stage_page(d->store, (uint16_t)msg->index, &msg->page)) {
        drop_staged(d);
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_STORAGE_FULL, "no room for page %lu on flash",
                    (unsigned long)msg->index);
    }
    d->staged.received[msg->index] = true;  // a repeated index replaces the staged page
    COPY(d->staged.ids[msg->index], msg->page.page_id);
    return true;
}

// Where the user is, by page id: the numbers of the pages change with the layout.
typedef struct {
    deck_page_id_t current;
    deck_page_id_t back[BACK_DEPTH];
    uint8_t back_count;
} whereabouts_t;

static whereabouts_t whereabouts(const deck_t *d) {
    const deck_manifest_t *m = manifest(d);
    whereabouts_t w = {.back_count = 0};
    if (d->current < m->page_count) COPY(w.current, m->page_ids[d->current]);
    for (uint8_t i = 0; i < d->back_count; i++)
        if (d->back[i] < m->page_count) COPY(w.back[w.back_count++], m->page_ids[d->back[i]]);
    return w;
}

// An edited layout keeps its open page and the way back, so that pages can be built while looking at them.
static void reopen_page(deck_t *d, const whereabouts_t *w) {
    int page = w->current[0] ? find_page(d, w->current) : -1;
    if (page < 0) {
        open_start_page(d);
        return;
    }
    take_orientation(d);
    d->back_count = 0;
    open_page(d, (uint16_t)page);
    if (d->use_default) return;  // the page could not be read
    for (uint8_t i = 0; i < w->back_count; i++) {
        int back = find_page(d, w->back[i]);
        if (back < 0) continue;
        d->back_tile[d->back_count] = -1;  // the folder may have moved
        d->back[d->back_count++] = (uint16_t)back;
    }
}

bool deck_layout_commit(deck_t *d, const deckpult_v0_LayoutCommit *msg, deckpult_v0_Error *error) {
    const deckpult_v0_ErrorCode bad = deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT;
    if (!d->staged.active) return fail(error, bad, "LayoutCommit without LayoutBegin");
    const deckpult_v0_LayoutBegin *b = &d->staged.begin;
    deck_manifest_t m = {.revision = b->revision,
                         .rotation = (uint16_t)b->rotation,
                         .transition = (uint8_t)b->transition,
                         .page_count = (uint16_t)b->page_count,
                         .page_ids = d->staged.ids};
    COPY(m.layout_id, b->layout_id);
    COPY(m.wallpaper, b->wallpaper);
    whereabouts_t before = {.back_count = 0};
    bool ok = false;
    char missing[64] = "";
    for (uint16_t i = 0; i < m.page_count; i++) {
        size_t len = strlen(missing);
        if (!d->staged.received[i] && len < sizeof(missing) - 8) {
            snprintf(missing + len, sizeof(missing) - len, "%s%u", len ? "," : "", i);
        }
    }
    if (msg->revision != b->revision) {
        fail(error, bad, "LayoutCommit revision %lu, expected %lu", (unsigned long)msg->revision,
             (unsigned long)b->revision);
    } else if (missing[0]) {
        fail(error, bad, "missing pages %s", missing);
    } else if (m.page_count == 0) {
        fail(error, bad, "layout has no pages");
    } else {
        ok = true;
        for (uint16_t i = 0; i < m.page_count && ok; i++)
            for (uint16_t j = 0; j < i && ok; j++)
                if (strcmp(m.page_ids[i], m.page_ids[j]) == 0) ok = fail(error, bad, "duplicate page ids");
        if (ok) {
            COPY(m.start_page_id, b->start_page_id[0] ? b->start_page_id : m.page_ids[0]);
            bool found = false;
            for (uint16_t i = 0; i < m.page_count; i++) found |= strcmp(m.page_ids[i], m.start_page_id) == 0;
            if (!found) ok = fail(error, bad, "unknown start page %s", b->start_page_id);
        }
        // Another layout starts at its beginning.
        if (!d->use_default && strcmp(manifest(d)->layout_id, m.layout_id) == 0) before = whereabouts(d);
        if (ok && !deck_store_commit(d->store, &m)) {
            ok = fail(error, deckpult_v0_ErrorCode_ERROR_CODE_STORAGE_FULL, "cannot store the layout on flash");
        }
    }
    if (ok) d->staged.active = false;  // the store owns the staged files now
    drop_staged(d);
    if (!ok) return false;

    deck_log("deck: layout '%s' revision %lu active, %u pages", m.layout_id, (unsigned long)m.revision,
             m.page_count);
    d->press.folder = false;  // a folder pressed in the old layout does nothing on release
    d->use_default = false;
    d->trans_dir = DECK_TRANS_NONE;
    clear_live(d);
    reopen_page(d, &before);
    collect_used_icons(d);
    remove_unused_icons(d);
    d->state_due = true;
    notify(d, DECK_CHANGED_PAGE, NULL);
    return true;
}

void deck_link_lost(deck_t *d) {
    drop_staged(d);
    if (d->icon.active) deck_log("deck: icon upload %s interrupted", d->icon.id);
    drop_icon(d);
    if (d->side.host) {
        d->side = (deck_side_t){.volume = -1};
        notify(d, DECK_CHANGED_SIDE, NULL);
    }
}

// ---- Icon upload ---------------------------------------------------------------------------------------------------

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

// Checks the bytes of one chunk at their place in the file (docs/EDITOR.md "Icons"). NULL if fine, else why not.
static const char *check_icon_bytes(deck_t *d, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        uint32_t at = d->icon.received + (uint32_t)i;
        if (at < DECK_ICON_HEADER) {
            d->icon.header[at] = data[i];
            if (at + 1 < DECK_ICON_HEADER) continue;
            const uint8_t *h = d->icon.header;
            uint32_t w = u16(h + 4), ht = u16(h + 6), n = u16(h + 8);
            if (memcmp(h, "DPI1", 4) != 0) return "not an icon file";
            if (w < 1 || w > 128 || ht < 1 || ht > 128) return "size out of range";
            if (n < 1 || n > 256) return "colour count out of range";
            if (u16(h + 10) != 0) return "reserved field is not 0";
            if (d->icon.total != DECK_ICON_HEADER + 4 * n + w * ht) return "wrong length";
            d->icon.colors = n;
        } else if (at >= DECK_ICON_HEADER + 4 * d->icon.colors && data[i] >= d->icon.colors) {
            return "pixel outside the palette";
        }
    }
    return NULL;
}

static void hex(char *out, const uint8_t *bytes, size_t n) {
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", bytes[i]);
}

bool deck_icon_chunk(deck_t *d, const deckpult_v0_IconChunk *msg, deckpult_v0_Error *error) {
    const deckpult_v0_ErrorCode bad = deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK;
    size_t size = msg->data ? msg->data->size : 0;
    // Every limit before anything is allocated or written: a total_size of 4 GB costs nothing.
    if (!deck_icon_id_valid(msg->icon_id) || size == 0 || size > ICON_CHUNK_MAX || msg->total_size > DECK_ICON_MAX_FILE) {
        drop_icon(d);
        return fail(error, bad, "bad chunk for %s: id or size", msg->icon_id);
    }
    if (msg->offset == 0) {
        drop_icon(d);
        d->icon.sha = deck_sha256_new();
        if (!d->icon.sha) return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNSPECIFIED, "out of memory");
        d->icon.active = true;
        COPY(d->icon.id, msg->icon_id);
        d->icon.total = msg->total_size;
    }
    if (!d->icon.active || strcmp(d->icon.id, msg->icon_id) != 0 || msg->offset != d->icon.received ||
        msg->total_size != d->icon.total || msg->offset + size > d->icon.total) {
        drop_icon(d);
        return fail(error, bad, "bad chunk for %s at offset %lu", msg->icon_id, (unsigned long)msg->offset);
    }
    const char *problem = check_icon_bytes(d, msg->data->bytes, size);
    if (problem) {
        drop_icon(d);
        return fail(error, bad, "%s: %s", msg->icon_id, problem);
    }
    if (!deck_store_icon_write(d->store, msg->offset == 0, msg->data->bytes, size)) {
        d->icon.active = false;  // the store removed the temp file
        drop_icon(d);
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_STORAGE_FULL, "no room for icon %s", msg->icon_id);
    }
    deck_sha256_update(d->icon.sha, msg->data->bytes, size);
    d->icon.received += (uint32_t)size;
    if (d->icon.received < d->icon.total) return true;

    uint8_t digest[DECK_SHA256_SIZE];
    char id[DECK_ICON_ID_LEN + 1] = "i-";
    bool hashed = deck_sha256_finish(d->icon.sha, digest);
    d->icon.sha = NULL;
    hex(id + 2, digest, 10);
    if (d->icon.received < DECK_ICON_HEADER) problem = "shorter than its header";
    else if (!hashed) problem = "cannot hash";
    else if (strcmp(id, d->icon.id) != 0) problem = "content does not fit the id";
    if (problem) {
        drop_icon(d);
        return fail(error, bad, "%s: %s", msg->icon_id, problem);
    }
    d->icon.active = false;
    if (!deck_store_icon_commit(d->store, msg->icon_id)) {
        drop_icon(d);
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_STORAGE_FULL, "no room for icon %s", msg->icon_id);
    }
    drop_icon(d);
    used_icon_t *u = find_used(d, msg->icon_id);
    if (u) u->present = true;
    deck_log("deck: icon %s stored (%lu bytes)", msg->icon_id, (unsigned long)msg->total_size);
    d->state_due = true;
    notify(d, DECK_CHANGED_ICON, msg->icon_id);
    return true;
}

// ---- Answers -------------------------------------------------------------------------------------------------------

bool deck_layout_state(const deck_t *d, deckpult_v0_LayoutState *out) {
    const deck_manifest_t *m = manifest(d);
    memset(out, 0, sizeof(*out));
    COPY(out->layout_id, m->layout_id);
    out->revision = m->revision;
    out->page_count = m->page_count;
    out->rotation = m->rotation;
    COPY(out->wallpaper, m->wallpaper);
    out->transition = (deckpult_v0_PageTransition)m->transition;
    COPY(out->start_page_id, m->start_page_id);
    pb_size_t missing = 0;
    for (uint16_t i = 0; i < d->used_count; i++) missing += !d->used[i].present;
    if (missing > MISSING_MAX) missing = MISSING_MAX;
    if (!missing) return true;
    out->missing_icons = calloc(missing, sizeof(char *));
    if (!out->missing_icons) return false;
    for (uint16_t i = 0; i < d->used_count && out->missing_icons_count < missing; i++) {
        if (d->used[i].present) continue;
        char *id = malloc(DECK_ICON_ID_LEN + 1);
        if (!id) {
            pb_release(deckpult_v0_LayoutState_fields, out);
            return false;
        }
        memcpy(id, d->used[i].id, DECK_ICON_ID_LEN + 1);
        out->missing_icons[out->missing_icons_count++] = id;
    }
    return true;
}

bool deck_take_state_due(deck_t *d) {
    bool due = d->state_due;
    d->state_due = false;
    return due;
}

bool deck_read_page(const deck_t *d, const deckpult_v0_LayoutPageRequest *req, size_t headroom, uint8_t **buf,
                    size_t *len, deckpult_v0_Error *error) {
    const deck_manifest_t *m = manifest(d);
    *buf = NULL;
    *len = 0;
    if (req->revision != m->revision) {
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT, "revision %lu is active, not %lu",
                    (unsigned long)m->revision, (unsigned long)req->revision);
    }
    if (req->index >= m->page_count) {
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_PAGE, "no page %lu", (unsigned long)req->index);
    }
    uint16_t index = (uint16_t)req->index;
    const char *problem = NULL;
    if (!d->use_default) {  // the stored bytes as they are: no decoding, one buffer
        if (!deck_store_page_size(d->store, index, len)) problem = "cannot be read";
        else if (!(*buf = deck_big_alloc(headroom + *len + 4))) problem = "does not fit in memory";
        else if (!deck_store_page_read(d->store, index, *buf + headroom, *len)) problem = "cannot be read";
    } else {
        deckpult_v0_Page page;
        if (!deck_default_page(index, &d->screen, &page)) {
            problem = "does not fit in memory";
        } else {
            if (!pb_get_encoded_size(len, deckpult_v0_Page_fields, &page) || !(*buf = deck_big_alloc(headroom + *len + 4))) {
                problem = "does not fit in memory";
            } else {
                pb_ostream_t os = pb_ostream_from_buffer(*buf + headroom, *len);
                if (!pb_encode(&os, deckpult_v0_Page_fields, &page)) problem = "cannot be encoded";
            }
            pb_release(deckpult_v0_Page_fields, &page);
        }
    }
    if (!problem) return true;
    free(*buf);
    *buf = NULL;
    return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNSPECIFIED, "page %u %s", index, problem);
}

bool deck_read_icon(const deck_t *d, const deckpult_v0_IconRequest *req, uint8_t *out, size_t max, size_t *n,
                    uint32_t *total, deckpult_v0_Error *error) {
    size_t size = 0;
    if (!deck_store_icon_read(d->store, req->icon_id, req->offset, out, max, n, &size)) {
        *n = 0;
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_ICON, "no icon %s at %lu", req->icon_id,
                    (unsigned long)req->offset);
    }
    *total = (uint32_t)size;
    return true;
}

bool deck_icon_file(const deck_t *d, const char *icon_id, uint8_t **data, size_t *len) {
    if (!deck_store_icon_load(d->store, icon_id, data, len)) return false;
    const uint8_t *h = *data;
    bool ok = *len >= DECK_ICON_HEADER && memcmp(h, "DPI1", 4) == 0 && u16(h + 4) >= 1 && u16(h + 4) <= 128 &&
              u16(h + 6) >= 1 && u16(h + 6) <= 128 && u16(h + 8) >= 1 && u16(h + 8) <= 256 &&
              *len == DECK_ICON_HEADER + 4u * u16(h + 8) + (size_t)u16(h + 4) * u16(h + 6);
    if (!ok) {
        deck_log("deck: icon %s on flash is not a valid icon", icon_id);
        free(*data);
        *data = NULL;
    }
    return ok;
}

// ---- Live updates from the host ------------------------------------------------------------------------------------

// "volume": progress (< 0 = no volume control) and toggle_state (muted). "media": value_text "playing", "paused" or "", and
// toggle_state (the host takes the music keys).
static bool side_update(deck_t *d, const deckpult_v0_TileUpdate *u, deckpult_v0_Error *error) {
    deck_side_t next = d->side;
    if (strcmp(u->key_id, "volume") == 0) {
        if (u->has_progress) next.volume = u->progress < 0 ? -1 : u->progress > 1 ? 1 : u->progress;
        if (u->has_toggle_state) next.muted = u->toggle_state;
    } else if (strcmp(u->key_id, "media") == 0) {
        if (u->has_value_text)
            next.media = strcmp(u->value_text, "playing") == 0  ? DECK_MEDIA_PLAYING
                         : strcmp(u->value_text, "paused") == 0 ? DECK_MEDIA_PAUSED
                                                                : DECK_MEDIA_NONE;
        if (u->has_toggle_state) next.media_host = u->toggle_state;
    } else {
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_TILE, "unknown side control %s", u->key_id);
    }
    next.host = true;
    bool same = d->side.host && next.volume == d->side.volume && next.muted == d->side.muted &&
                next.media == d->side.media && next.media_host == d->side.media_host;
    d->side = next;
    if (!same) notify(d, DECK_CHANGED_SIDE, NULL);
    return true;
}

static bool weather_update(deck_t *d, const deckpult_v0_TileUpdate *u, deckpult_v0_Error *error) {
    deck_weather_t *w = &d->weather;
    deck_weather_item_t *item = NULL;
    if (strcmp(u->key_id, "now") == 0) item = &w->now;
    else if (strcmp(u->key_id, "text") == 0) item = &w->text;
    else if (strcmp(u->key_id, "feel") == 0) item = &w->feel;
    else if (strcmp(u->key_id, "tomorrow") == 0) item = &w->tomorrow;
    else if (strcmp(u->key_id, "time") == 0) item = &w->time;
    else if (u->key_id[0] == 'h' && u->key_id[1] >= '1' && u->key_id[1] < '1' + DECK_WEATHER_HOURS && !u->key_id[2])
        item = &w->hours[u->key_id[1] - '1'];
    if (!item) return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_TILE, "unknown weather field %s", u->key_id);
    if (u->has_label) COPY(item->label, u->label);
    if (u->has_value_text) COPY(item->value, u->value_text);
    if (u->has_icon_id) COPY(item->icon, u->icon_id);
    if (item == &w->time) notify(d, DECK_CHANGED_WEATHER, NULL);  // the report is complete
    return true;
}

bool deck_tile_update(deck_t *d, const deckpult_v0_TileUpdate *u, deckpult_v0_Error *error) {
    if (strcmp(u->page_id, DECK_SIDE_PAGE) == 0) return side_update(d, u, error);
    if (strcmp(u->page_id, DECK_WEATHER_PAGE) == 0) return weather_update(d, u, error);
    int page = find_page(d, u->page_id);
    if (page < 0) return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_PAGE, "unknown page %s", u->page_id);
    bool exists;
    if (page == d->current) {
        exists = find_tile(&d->page, u->key_id) != NULL;
    } else {  // briefly decode that page too, to check the tile exists
        deckpult_v0_Page other;
        exists = load_page(d, (uint16_t)page, &other) && find_tile(&other, u->key_id) != NULL;
        pb_release(deckpult_v0_Page_fields, &other);
    }
    if (!exists) return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_TILE, "unknown tile %s", u->key_id);
    live_t *live = live_entry(d, (uint16_t)page, u->key_id);
    if (!live) {
        deck_log("deck: no room for live values of %s/%s", u->page_id, u->key_id);
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNSPECIFIED, "too many tiles with live values (max %d)",
                    LIVE_MAX);
    }
    // Absent = leave unchanged; present (even empty) = replace.
    if (u->has_label) live->has_label = true, COPY(live->label, u->label);
    if (u->has_icon_id) live->has_icon_id = true, COPY(live->icon_id, u->icon_id);
    if (u->has_bg_color) live->has_bg_color = true, live->bg_color = u->bg_color;
    if (u->has_value_text) live->has_value_text = true, COPY(live->value_text, u->value_text);
    if (u->has_progress) live->has_progress = true, live->progress = u->progress;
    if (u->has_toggle_state) live->on = u->toggle_state;
    notify(d, page == d->current ? DECK_CHANGED_TILE : DECK_CHANGED_OTHER_PAGE,
           page == d->current ? u->key_id : u->page_id);
    return true;
}

static bool settings_equal(const deckpult_v0_SettingsUpdate *a, const deckpult_v0_SettingsUpdate *b) {
    return a->brightness == b->brightness && a->sleep_after_s == b->sleep_after_s &&
           strcmp(a->screensaver, b->screensaver) == 0 && strcmp(a->host_switch_mode, b->host_switch_mode) == 0 &&
           strcmp(a->language, b->language) == 0 && a->light == b->light;
}

bool deck_settings_update(deck_t *d, const deckpult_v0_SettingsUpdate *s, deckpult_v0_Error *error) {
    (void)error;
    if (s->has_clock_s) {  // not a setting: nothing is stored for it
        d->clock_s = (int32_t)(s->clock_s % 86400u);
        notify(d, DECK_CHANGED_CLOCK, NULL);
    }
    deckpult_v0_SettingsUpdate next = d->settings;  // every field is set
    merge_settings(&next, s);
    if (settings_equal(&next, &d->settings)) return true;  // no flash write, no redraw
    d->settings = next;
    deck_text_set_language(next.language);
    if (!deck_store_save_settings(d->store, &next)) deck_log("deck: cannot save settings; they last until reboot");
    notify(d, DECK_CHANGED_SETTINGS, NULL);
    return true;
}

bool deck_active_page(deck_t *d, const deckpult_v0_ActivePage *msg, deckpult_v0_Error *error) {
    int page = find_page(d, msg->page_id);
    if (page < 0) return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_PAGE, "unknown page %s", msg->page_id);
    d->back_count = 0;
    if (page != d->current) {
        d->press.folder = false;
        d->trans_dir = (uint16_t)page > d->current ? DECK_TRANS_LEFT : DECK_TRANS_RIGHT;
        open_page(d, (uint16_t)page);
        notify(d, DECK_CHANGED_PAGE, NULL);
    }
    return true;
}

// ---- The host's question (D-071) -----------------------------------------------------------------------------------

const deckpult_v0_Question *deck_question(const deck_t *d) { return d->question.q.id[0] ? &d->question.q : NULL; }

bool deck_question_waiting(const deck_t *d) { return d->question.waiting; }

bool deck_question_here(const deck_t *d) {
    const deckpult_v0_Question *q = &d->question.q;
    if (!q->id[0] || strcmp(q->id, d->question.closed) == 0) return false;
    for (pb_size_t i = 0; i < q->page_ids_count; i++)
        if (strcmp(q->page_ids[i], d->page.page_id) == 0) return true;
    return false;
}

static bool set_question(deck_t *d, const deckpult_v0_Question *q) {
    if (!q->id[0]) {
        deck_question_drop(d);
        return true;
    }
    d->question.q = *q;
    d->question.waiting = false;
    if (q->show) d->question.closed[0] = 0;
    notify(d, DECK_CHANGED_QUESTION, q->show ? "show" : NULL);
    return true;
}

void deck_question_drop(deck_t *d) {
    if (!d->question.q.id[0]) return;
    memset(&d->question.q, 0, sizeof(d->question.q));
    d->question.waiting = false;
    notify(d, DECK_CHANGED_QUESTION, NULL);
}

bool deck_question_press(deck_t *d, deckpult_v0_QuestionAction action) {
    const deckpult_v0_Question *q = &d->question.q;
    bool close = action == deckpult_v0_QuestionAction_QUESTION_ACTION_CLOSE, has = false;
    if (!q->id[0] || (d->question.waiting && !close)) return false;
    switch (action) {
        case deckpult_v0_QuestionAction_QUESTION_ACTION_FIRST: has = q->answers_count > 0; break;
        case deckpult_v0_QuestionAction_QUESTION_ACTION_SECOND: has = q->answers_count > 1; break;
        case deckpult_v0_QuestionAction_QUESTION_ACTION_OPEN: has = q->answers_count == 0 && q->open[0]; break;
        case deckpult_v0_QuestionAction_QUESTION_ACTION_NEXT: has = q->next[0] != 0; break;
        case deckpult_v0_QuestionAction_QUESTION_ACTION_CLOSE: has = true; break;
        default: break;
    }
    if (!has) return false;
    deckpult_v0_QuestionAnswer a = deckpult_v0_QuestionAnswer_init_zero;
    COPY(a.id, q->id);
    a.action = action;
    if (close) COPY(d->question.closed, q->id);
    else d->question.waiting = true;
    if (d->sinks.send_question_answer) d->sinks.send_question_answer(d->sinks.ctx, &a);
    return true;
}

bool deck_handle_host_message(deck_t *d, const deckpult_v0_Envelope *msg, deckpult_v0_Error *error) {
    switch (msg->which_body) {
        case deckpult_v0_Envelope_layout_begin_tag: return deck_layout_begin(d, &msg->body.layout_begin, error);
        case deckpult_v0_Envelope_layout_page_tag: return deck_layout_page(d, &msg->body.layout_page, error);
        case deckpult_v0_Envelope_layout_commit_tag: return deck_layout_commit(d, &msg->body.layout_commit, error);
        case deckpult_v0_Envelope_tile_update_tag: return deck_tile_update(d, &msg->body.tile_update, error);
        case deckpult_v0_Envelope_settings_update_tag:
            return deck_settings_update(d, &msg->body.settings_update, error);
        case deckpult_v0_Envelope_active_page_tag: return deck_active_page(d, &msg->body.active_page, error);
        case deckpult_v0_Envelope_icon_chunk_tag: return deck_icon_chunk(d, &msg->body.icon_chunk, error);
        case deckpult_v0_Envelope_screen_power_tag:
            notify(d, DECK_CHANGED_SCREEN, msg->body.screen_power.on ? "on" : "off");
            return true;
        case deckpult_v0_Envelope_question_tag: return msg->body.question && set_question(d, msg->body.question);
        default:
            return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE, "unexpected message %u",
                        (unsigned)msg->which_body);
    }
}

// ---- Presses -------------------------------------------------------------------------------------------------------

static bool is_hid_toggle(const deckpult_v0_Tile *t) {
    return t->hid_actions_count > 0 || (t->toggle_on && t->toggle_on->hid_actions_count > 0);
}

static void run_hid(deck_t *d, const deckpult_v0_HidAction *actions, pb_size_t count, const uint32_t *delays,
                    pb_size_t delays_count) {
    if (count > 0 && d->sinks.run_hid) {
        d->sinks.run_hid(d->sinks.ctx, d->press.event.page_id, d->press.event.key_id, actions, count, delays,
                         delays_count);
    }
}

static void send_key_event(deck_t *d, deckpult_v0_PressType press) {
    d->press.event.press = press;
    if (d->sinks.send_key_event) d->sinks.send_key_event(d->sinks.ctx, &d->press.event);
}

static int tile_index(const deckpult_v0_Page *page, const char *key_id) {
    for (pb_size_t i = 0; key_id && i < page->tiles_count; i++)
        if (strcmp(page->tiles[i].key_id, key_id) == 0) return (int)i;
    return -1;
}

// `key_id`: the tile that was tapped, NULL = opened by a swipe.
static void open_folder(deck_t *d, const char *target, const char *key_id) {
    if (!target[0]) {  // back to the page this one was opened from; nowhere to go = stay
        if (d->back_count == 0) return;
        d->trans_dir = DECK_TRANS_DOWN;
        d->back_count--;
        open_page(d, d->back[d->back_count]);
        d->trans_tile = d->back_tile[d->back_count];
        notify(d, DECK_CHANGED_PAGE, NULL);
        return;
    }
    int page = find_page(d, target);
    if (page < 0) {
        deck_log("deck: folder points to unknown page %s", target);
        return;
    }
    if (d->back_count == BACK_DEPTH) {
        d->back_count--;
        memmove(d->back, d->back + 1, sizeof(d->back[0]) * d->back_count);
        memmove(d->back_tile, d->back_tile + 1, sizeof(d->back_tile[0]) * d->back_count);
    }
    d->trans_dir = DECK_TRANS_UP;
    int16_t tile = (int16_t)tile_index(deck_current_page(d), key_id);
    d->back_tile[d->back_count] = tile;
    d->back[d->back_count++] = d->current;
    open_page(d, (uint16_t)page);
    d->trans_tile = tile;
    notify(d, DECK_CHANGED_PAGE, NULL);
}

bool deck_press(deck_t *d, const char *key_id, deckpult_v0_PressType press) {
    if (press == deckpult_v0_PressType_PRESS_TYPE_DOWN) {
        deck_press_cancel(d);
        const deckpult_v0_Tile *t = find_tile(&d->page, key_id);
        if (!t) return false;
        d->press.active = true;
        d->press.host = false;
        d->press.folder = false;
        COPY(d->press.event.page_id, d->page.page_id);
        COPY(d->press.event.key_id, t->key_id);
        if (t->kind == deckpult_v0_TileKind_TILE_KIND_HID) {
            run_hid(d, t->hid_actions, t->hid_actions_count, t->delays_ms, t->delays_ms_count);
        } else if (t->kind == deckpult_v0_TileKind_TILE_KIND_FOLDER) {
            d->press.folder = true;
            COPY(d->press.target, t->target_page_id);
        } else if (t->kind == deckpult_v0_TileKind_TILE_KIND_TOGGLE && is_hid_toggle(t)) {
            // Switching on runs Tile.hid_actions, switching off ToggleOn.hid_actions; the device flips the state.
            live_t *live = live_entry(d, d->current, t->key_id);
            if (!live) {
                deck_log("deck: no room for the state of toggle %s", t->key_id);
                return true;
            }
            if (live->on && t->toggle_on) {
                run_hid(d, t->toggle_on->hid_actions, t->toggle_on->hid_actions_count, t->toggle_on->delays_ms,
                        t->toggle_on->delays_ms_count);
            } else if (!live->on) {
                run_hid(d, t->hid_actions, t->hid_actions_count, t->delays_ms, t->delays_ms_count);
            }
            live->on = !live->on;
            notify(d, DECK_CHANGED_TILE, t->key_id);
        } else {  // HOST, WIDGET, ENCODER, host toggles (and unknown kinds): the host decides
            d->press.host = true;
            send_key_event(d, press);
        }
        return true;
    }
    if (!d->press.active) return false;
    if (press == deckpult_v0_PressType_PRESS_TYPE_LONG) {
        if (d->press.host) send_key_event(d, press);
        return true;
    }
    if (press != deckpult_v0_PressType_PRESS_TYPE_UP) return false;
    d->press.active = false;
    if (d->press.host) send_key_event(d, press);
    if (d->press.folder) open_folder(d, d->press.target, d->press.event.key_id);
    return true;
}

void deck_press_cancel(deck_t *d) {
    if (!d->press.active) return;
    d->press.folder = false;
    deck_press(d, d->press.event.key_id, deckpult_v0_PressType_PRESS_TYPE_UP);
}

bool deck_pressing(const deck_t *d) { return d->press.active; }

bool deck_encoder(deck_t *d, const char *key_id, int32_t delta, bool pressed) {
    const deckpult_v0_Tile *t = find_tile(&d->page, key_id);
    if (!t || t->kind != deckpult_v0_TileKind_TILE_KIND_ENCODER) return false;
    live_t *live = live_entry(d, d->current, t->key_id);
    uint8_t layer = live ? live->layer : 0;
    if (pressed) {
        layer = (uint8_t)((layer + 1) % 3);
        if (live) live->layer = layer;
        notify(d, DECK_CHANGED_TILE, t->key_id);
    }
    if (d->sinks.send_encoder_event) {
        deckpult_v0_EncoderEvent ev = deckpult_v0_EncoderEvent_init_zero;
        COPY(ev.page_id, d->page.page_id);
        COPY(ev.encoder_id, t->key_id);
        ev.delta = delta;
        ev.layer = layer;
        ev.pressed = pressed;
        d->sinks.send_encoder_event(d->sinks.ctx, &ev);
    }
    return true;
}

// ---- Side strips ---------------------------------------------------------------------------------------------------

const deck_side_t *deck_side(const deck_t *d) { return &d->side; }

static void side_volume_event(deck_t *d, int32_t delta, bool pressed) {
    if (!d->sinks.send_encoder_event) return;
    deckpult_v0_EncoderEvent ev = deckpult_v0_EncoderEvent_init_zero;
    COPY(ev.page_id, DECK_SIDE_PAGE);
    COPY(ev.encoder_id, "volume");
    ev.delta = delta;
    ev.pressed = pressed;
    d->sinks.send_encoder_event(d->sinks.ctx, &ev);
}

void deck_side_volume(deck_t *d, int32_t delta_percent) {
    if (d->side.volume < 0 || delta_percent == 0) return;
    float v = d->side.volume + (float)delta_percent / 100;
    d->side.volume = v < 0 ? 0 : v > 1 ? 1 : v;
    d->side.muted = false;
    side_volume_event(d, delta_percent, false);
    notify(d, DECK_CHANGED_SIDE, NULL);
}

void deck_side_mute(deck_t *d) { side_volume_event(d, 0, true); }  // the host answers with the new state

static void side_key(deck_t *d, const char *key) {
    if (!d->sinks.send_key_event) return;
    deckpult_v0_KeyEvent ev = deckpult_v0_KeyEvent_init_zero;
    COPY(ev.page_id, DECK_SIDE_PAGE);
    COPY(ev.key_id, key);
    ev.press = deckpult_v0_PressType_PRESS_TYPE_DOWN;
    d->sinks.send_key_event(d->sinks.ctx, &ev);
    ev.press = deckpult_v0_PressType_PRESS_TYPE_UP;
    d->sinks.send_key_event(d->sinks.ctx, &ev);
}

void deck_side_lock(deck_t *d) { side_key(d, "lock"); }

void deck_side_light(deck_t *d, bool light) {
    deckpult_v0_SettingsUpdate s = deckpult_v0_SettingsUpdate_init_zero;
    s.has_light = true;
    s.light = light;
    deck_settings_update(d, &s, NULL);
    side_key(d, light ? "light" : "dark");
}

void deck_side_media(deck_t *d, deckpult_v0_MediaKey key) {
    if (d->side.media_host) {
        side_key(d, key == deckpult_v0_MediaKey_MEDIA_KEY_NEXT ? "next" : "play");
        return;
    }
    if (!d->sinks.run_hid) return;
    deckpult_v0_HidAction action = deckpult_v0_HidAction_init_zero;
    action.which_kind = deckpult_v0_HidAction_media_tag;
    action.kind.media = key;
    d->sinks.run_hid(d->sinks.ctx, DECK_SIDE_PAGE, "media", &action, 1, NULL, 0);
}

void deck_side_home(deck_t *d) {
    int start = find_page(d, manifest(d)->start_page_id);
    int tile = d->back_count && d->back[0] == start ? d->back_tile[0] : -1;  // home closes the folder as well
    d->back_count = 0;
    if (start < 0 || start == d->current) return;
    d->trans_dir = DECK_TRANS_DOWN;
    open_page(d, (uint16_t)start);
    d->trans_tile = (int16_t)tile;
    notify(d, DECK_CHANGED_PAGE, NULL);
}

const deck_weather_t *deck_weather(const deck_t *d) { return &d->weather; }

bool deck_open_page(deck_t *d, uint16_t index) {
    if (index >= manifest(d)->page_count || index == d->current) return false;
    deck_press_cancel(d);
    d->back_count = 0;
    open_page(d, index);
    notify(d, DECK_CHANGED_PAGE, NULL);
    return true;
}

bool deck_swipe_bound(const deck_t *d, deckpult_v0_SwipeDirection dir) {
    for (pb_size_t i = 0; i < d->page.swipes_count; i++)
        if (d->page.swipes[i].direction == dir)
            return d->page.swipes[i].action != deckpult_v0_SwipeAction_SWIPE_ACTION_UNSPECIFIED;
    return false;
}

static const char *swipe_key_name(deckpult_v0_SwipeDirection dir) {
    switch (dir) {
        case deckpult_v0_SwipeDirection_SWIPE_DIRECTION_LEFT: return "swipe_left";
        case deckpult_v0_SwipeDirection_SWIPE_DIRECTION_RIGHT: return "swipe_right";
        case deckpult_v0_SwipeDirection_SWIPE_DIRECTION_UP: return "swipe_up";
        case deckpult_v0_SwipeDirection_SWIPE_DIRECTION_DOWN: return "swipe_down";
        default: return "swipe";
    }
}

static deckpult_v0_SwipeAction default_swipe_action(deckpult_v0_SwipeDirection dir) {
    switch (dir) {
        case deckpult_v0_SwipeDirection_SWIPE_DIRECTION_LEFT: return deckpult_v0_SwipeAction_SWIPE_ACTION_NEXT_PAGE;
        case deckpult_v0_SwipeDirection_SWIPE_DIRECTION_RIGHT: return deckpult_v0_SwipeAction_SWIPE_ACTION_PREV_PAGE;
        default: return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
    }
}

bool deck_swipe(deck_t *d, deckpult_v0_SwipeDirection dir) {
    if (dir < deckpult_v0_SwipeDirection_SWIPE_DIRECTION_LEFT || dir > deckpult_v0_SwipeDirection_SWIPE_DIRECTION_DOWN)
        return false;
    const deckpult_v0_SwipeBinding *b = NULL;
    for (pb_size_t i = 0; i < d->page.swipes_count; i++) {
        if (d->page.swipes[i].direction == dir) {
            b = &d->page.swipes[i];
            break;
        }
    }
    deckpult_v0_SwipeAction action =
        (b && b->action != deckpult_v0_SwipeAction_SWIPE_ACTION_UNSPECIFIED) ? b->action : default_swipe_action(dir);
    uint16_t count = manifest(d)->page_count;
    switch (action) {
        case deckpult_v0_SwipeAction_SWIPE_ACTION_NEXT_PAGE:
            if (count <= 1) return false;
            deck_press_cancel(d);
            d->back_count = 0;
            d->trans_dir = DECK_TRANS_LEFT;
            open_page(d, (uint16_t)((d->current + 1) % count));
            notify(d, DECK_CHANGED_PAGE, NULL);
            return true;
        case deckpult_v0_SwipeAction_SWIPE_ACTION_PREV_PAGE:
            if (count <= 1) return false;
            deck_press_cancel(d);
            d->back_count = 0;
            d->trans_dir = DECK_TRANS_RIGHT;
            open_page(d, (uint16_t)((d->current + count - 1) % count));
            notify(d, DECK_CHANGED_PAGE, NULL);
            return true;
        case deckpult_v0_SwipeAction_SWIPE_ACTION_BACK:
            if (d->back_count > 0) {
                deck_press_cancel(d);
                open_folder(d, "", NULL);
                return true;
            }
            if (count > 1) {
                int start = find_page(d, manifest(d)->start_page_id);
                if (start >= 0 && (uint16_t)start != d->current) {
                    deck_press_cancel(d);
                    d->trans_dir = DECK_TRANS_DOWN;
                    open_page(d, (uint16_t)start);
                    notify(d, DECK_CHANGED_PAGE, NULL);
                    return true;
                }
            }
            return false;
        case deckpult_v0_SwipeAction_SWIPE_ACTION_OPEN_PAGE: {
            if (!b || !b->target_page_id[0]) return false;
            int target = find_page(d, b->target_page_id);
            if (target < 0 || (uint16_t)target == d->current) return false;
            deck_press_cancel(d);
            open_folder(d, b->target_page_id, NULL);
            if (dir == deckpult_v0_SwipeDirection_SWIPE_DIRECTION_LEFT) d->trans_dir = DECK_TRANS_LEFT;
            else if (dir == deckpult_v0_SwipeDirection_SWIPE_DIRECTION_RIGHT) d->trans_dir = DECK_TRANS_RIGHT;
            else if (dir == deckpult_v0_SwipeDirection_SWIPE_DIRECTION_DOWN) d->trans_dir = DECK_TRANS_DOWN;
            else d->trans_dir = DECK_TRANS_UP;
            return true;
        }
        case deckpult_v0_SwipeAction_SWIPE_ACTION_HID:
            if (!b || b->hid_actions_count == 0) return false;
            deck_press_cancel(d);
            if (d->sinks.run_hid) {
                d->sinks.run_hid(d->sinks.ctx, d->page.page_id, swipe_key_name(dir), b->hid_actions,
                                 b->hid_actions_count, b->delays_ms, b->delays_ms_count);
            }
            return true;
        default: return false;
    }
}

deckpult_v0_SwipeAction deck_swipe_preview(const deck_t *d, deckpult_v0_SwipeDirection dir, int32_t *target_page) {
    if (target_page) *target_page = -1;
    if (dir < deckpult_v0_SwipeDirection_SWIPE_DIRECTION_LEFT || dir > deckpult_v0_SwipeDirection_SWIPE_DIRECTION_DOWN)
        return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
    const deckpult_v0_SwipeBinding *b = NULL;
    for (pb_size_t i = 0; i < d->page.swipes_count; i++) {
        if (d->page.swipes[i].direction == dir) {
            b = &d->page.swipes[i];
            break;
        }
    }
    deckpult_v0_SwipeAction action =
        (b && b->action != deckpult_v0_SwipeAction_SWIPE_ACTION_UNSPECIFIED) ? b->action : default_swipe_action(dir);
    uint16_t count = manifest(d)->page_count;
    switch (action) {
        case deckpult_v0_SwipeAction_SWIPE_ACTION_NEXT_PAGE:
            if (count <= 1) return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
            if (target_page) *target_page = (int32_t)((d->current + 1) % count);
            return action;
        case deckpult_v0_SwipeAction_SWIPE_ACTION_PREV_PAGE:
            if (count <= 1) return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
            if (target_page) *target_page = (int32_t)((d->current + count - 1) % count);
            return action;
        case deckpult_v0_SwipeAction_SWIPE_ACTION_BACK:
            if (d->back_count > 0) {
                if (target_page) *target_page = (int32_t)d->back[d->back_count - 1];
                return action;
            }
            if (count > 1) {
                int start = find_page(d, manifest(d)->start_page_id);
                if (start >= 0 && (uint16_t)start != d->current) {
                    if (target_page) *target_page = start;
                    return action;
                }
            }
            return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
        case deckpult_v0_SwipeAction_SWIPE_ACTION_OPEN_PAGE: {
            if (!b || !b->target_page_id[0]) return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
            int target = find_page(d, b->target_page_id);
            if (target < 0 || (uint16_t)target == d->current) return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
            if (target_page) *target_page = target;
            return action;
        }
        case deckpult_v0_SwipeAction_SWIPE_ACTION_HID:
            return (b && b->hid_actions_count > 0) ? action : deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
        default: return deckpult_v0_SwipeAction_SWIPE_ACTION_NONE;
    }
}

bool deck_load_page_preview(const deck_t *d, uint16_t index, deckpult_v0_Page *out) {
    memset(out, 0, sizeof(*out));
    if (index >= manifest(d)->page_count) return false;
    if (d->use_default) {
        return deck_default_page(index, &d->screen, out);
    }
    return deck_store_load_page(d->store, index, out);
}

// ---- State ---------------------------------------------------------------------------------------------------------

const deckpult_v0_Page *deck_current_page(const deck_t *d) { return &d->page; }
uint16_t deck_current_page_index(const deck_t *d) { return d->current; }
const deck_manifest_t *deck_manifest(const deck_t *d) { return manifest(d); }
const deckpult_v0_SettingsUpdate *deck_settings(const deck_t *d) { return &d->settings; }
int32_t deck_clock(const deck_t *d) { return d->clock_s; }
const deck_screen_t *deck_screen(const deck_t *d) { return &d->screen; }

uint16_t deck_rotation(const deck_t *d) { return manifest(d)->rotation; }
const char *deck_wallpaper(const deck_t *d) { return manifest(d)->wallpaper; }
deckpult_v0_PageTransition deck_transition(const deck_t *d) {
    return (deckpult_v0_PageTransition)manifest(d)->transition;
}
int deck_trans_tile(const deck_t *d) { return d->trans_dir == DECK_TRANS_NONE ? -1 : d->trans_tile; }

int deck_back_page(const deck_t *d) { return d->back_count ? d->back[d->back_count - 1] : -1; }

deck_trans_dir_t deck_take_trans_dir(deck_t *d) {
    deck_trans_dir_t dir = d->trans_dir;
    d->trans_dir = DECK_TRANS_NONE;
    d->trans_tile = -1;
    return dir;
}
bool deck_is_default_layout(const deck_t *d) { return d->use_default; }

deck_tile_view_t deck_tile_view_for_page(const deck_t *d, uint16_t page_index, const deckpult_v0_Tile *t) {
    const live_t *live = find_live(d, page_index, t->key_id);
    bool on = live && live->on;
    const deckpult_v0_ToggleOn *alt = on ? t->toggle_on : NULL;
    deck_tile_view_t v = {
        .tile = t,
        .label = live && live->has_label ? live->label : alt ? alt->label : t->label,
        .icon_id = live && live->has_icon_id ? live->icon_id : alt ? alt->icon_id : t->icon_id,
        .bg_color = live && live->has_bg_color ? live->bg_color : alt ? alt->bg_color : t->bg_color,
        .live_color = live && live->has_bg_color,
        .value_text = live && live->has_value_text ? live->value_text : "",
        .progress = live && live->has_progress ? live->progress : -1.0f,
        .on = on,
        .encoder_layer = live ? live->layer : 0,
    };
    // A play or mute key shows what the computer says about its music and sound (D-051): it is on while music plays, or
    // while the sound is off.
    if (!live && d->side.host && t->kind == deckpult_v0_TileKind_TILE_KIND_HID && t->hid_actions_count == 1 &&
        t->hid_actions[0].which_kind == deckpult_v0_HidAction_media_tag) {
        deckpult_v0_MediaKey key = t->hid_actions[0].kind.media;
        if (key == deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE && d->side.media == DECK_MEDIA_PLAYING) {
            v.on = true;
            if (strcmp(v.icon_id, "sym:play") == 0) v.icon_id = "sym:pause";
        } else if (key == deckpult_v0_MediaKey_MEDIA_KEY_MUTE && d->side.muted) {
            v.on = true;
        }
    }
    return v;
}

deck_tile_view_t deck_tile_view(const deck_t *d, const deckpult_v0_Tile *t) {
    return deck_tile_view_for_page(d, d->current, t);
}

deckpult_v0_PageMode deck_page_mode(const deck_t *d, const deckpult_v0_Page *page) {
    switch (page->mode) {
        case deckpult_v0_PageMode_PAGE_MODE_GRID:
        case deckpult_v0_PageMode_PAGE_MODE_RING:
        case deckpult_v0_PageMode_PAGE_MODE_CAROUSEL:
        case deckpult_v0_PageMode_PAGE_MODE_SINGLE_WIDGET: return page->mode;
        default: return deck_auto_mode(&d->screen);
    }
}

void deck_page_grid(const deck_t *d, const deckpult_v0_Page *page, uint32_t *cols, uint32_t *rows) {
    deck_auto_grid(&d->screen, cols, rows);
    if (page->cols) *cols = page->cols > GRID_MAX_COLS ? GRID_MAX_COLS : page->cols;
    if (page->rows) *rows = page->rows > GRID_MAX_ROWS ? GRID_MAX_ROWS : page->rows;
}
