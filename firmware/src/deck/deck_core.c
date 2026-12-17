#include "deck_core.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hw/log.h"
#include "pb_decode.h"  // pb_release

#define BACK_DEPTH 8     // folder levels remembered for "back"; deeper nesting forgets the oldest
#define LIVE_MAX 64      // tiles with live values (TileUpdate, toggle state) across all pages
#define GRID_MAX_COLS 8  // docs/EDITOR.md: cols and rows 1 to 8 each (8x5 landscape, 5x8 portrait, docs/SPEC.md)
#define GRID_MAX_ROWS 8

// Live values of one tile, set by TileUpdate or a HID toggle press. A new layout clears them all.
typedef struct {
    uint16_t page;
    bool on;
    bool has_label, has_icon_id, has_bg_color, has_value_text, has_progress;
    char key_id[DECK_ID_SIZE];
    char label[48];
    char icon_id[24];
    char value_text[32];
    uint32_t bg_color;
    float progress;
} live_t;

struct deck {
    deck_store_t *store;
    deck_screen_t screen;
    deck_sinks_t sinks;

    bool use_default;  // the store has no layout: pages come from deck_default_page()
    deck_manifest_t default_manifest;
    uint16_t current;
    deckpult_v0_Page page;  // the current page, the only one decoded
    uint16_t back[BACK_DEPTH];
    uint8_t back_count;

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

static void open_start_page(deck_t *d) {
    int start = find_page(d, manifest(d)->start_page_id);
    d->back_count = 0;
    open_page(d, start > 0 ? (uint16_t)start : 0);
}

static void use_default_layout(deck_t *d) {
    d->use_default = true;
    clear_live(d);
    open_start_page(d);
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
}

// ---- Create / destroy ----------------------------------------------------------------------------------------------

deck_t *deck_create(deck_store_t *store, const deck_screen_t *screen, const deck_sinks_t *sinks) {
    deck_t *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    d->store = store;
    d->screen = *screen;
    d->sinks = *sinks;
    deck_default_manifest(&d->default_manifest);
    deck_default_settings(&d->settings);
    deckpult_v0_SettingsUpdate stored;
    // Merged, so a file written by an older firmware with fewer fields still leaves every field set.
    if (deck_store_load_settings(store, &stored)) merge_settings(&d->settings, &stored);
    d->use_default = store->gen == 0;
    if (d->use_default) deck_log("deck: no stored layout; using the default layout");
    open_start_page(d);
    return d;
}

static void drop_staged(deck_t *d) {
    if (d->staged.active) deck_store_stage_abort(d->store);
    free(d->staged.received);
    free(d->staged.ids);
    memset(&d->staged, 0, sizeof(d->staged));
}

void deck_destroy(deck_t *d) {
    if (!d) return;
    drop_staged(d);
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
    size_t n = msg->page_count ? msg->page_count : 1;
    d->staged.received = calloc(n, sizeof(bool));
    d->staged.ids = calloc(n, sizeof(deck_page_id_t));
    if (!d->staged.received || !d->staged.ids || !deck_store_stage_begin(d->store)) {
        drop_staged(d);
        return fail(error, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT, "cannot prepare flash for the layout");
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
        return fail(error, bad, "cannot store page %lu on flash", (unsigned long)msg->index);
    }
    d->staged.received[msg->index] = true;  // a repeated index replaces the staged page
    COPY(d->staged.ids[msg->index], msg->page.page_id);
    return true;
}

bool deck_layout_commit(deck_t *d, const deckpult_v0_LayoutCommit *msg, deckpult_v0_Error *error) {
    const deckpult_v0_ErrorCode bad = deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT;
    if (!d->staged.active) return fail(error, bad, "LayoutCommit without LayoutBegin");
    const deckpult_v0_LayoutBegin *b = &d->staged.begin;
    deck_manifest_t m = {.revision = b->revision, .page_count = (uint16_t)b->page_count, .page_ids = d->staged.ids};
    COPY(m.layout_id, b->layout_id);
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
        if (ok && !deck_store_commit(d->store, &m)) ok = fail(error, bad, "cannot store the layout on flash");
    }
    if (ok) d->staged.active = false;  // the store owns the staged files now
    drop_staged(d);
    if (!ok) return false;

    deck_log("deck: layout '%s' revision %lu active, %u pages", m.layout_id, (unsigned long)m.revision,
             m.page_count);
    d->press.folder = false;  // a folder pressed in the old layout does nothing on release
    d->use_default = false;
    clear_live(d);
    open_start_page(d);
    notify(d, DECK_CHANGED_PAGE, NULL);
    return true;
}

void deck_link_lost(deck_t *d) { drop_staged(d); }

// ---- Live updates from the host ------------------------------------------------------------------------------------

bool deck_tile_update(deck_t *d, const deckpult_v0_TileUpdate *u, deckpult_v0_Error *error) {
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
    if (page == d->current) notify(d, DECK_CHANGED_TILE, u->key_id);
    return true;
}

static bool settings_equal(const deckpult_v0_SettingsUpdate *a, const deckpult_v0_SettingsUpdate *b) {
    return a->brightness == b->brightness && a->sleep_after_s == b->sleep_after_s &&
           strcmp(a->screensaver, b->screensaver) == 0 && strcmp(a->host_switch_mode, b->host_switch_mode) == 0 &&
           strcmp(a->language, b->language) == 0;
}

bool deck_settings_update(deck_t *d, const deckpult_v0_SettingsUpdate *s, deckpult_v0_Error *error) {
    (void)error;
    deckpult_v0_SettingsUpdate next = d->settings;  // every field is set
    merge_settings(&next, s);
    if (settings_equal(&next, &d->settings)) return true;  // no flash write, no redraw
    d->settings = next;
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
        open_page(d, (uint16_t)page);
        notify(d, DECK_CHANGED_PAGE, NULL);
    }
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

static void open_folder(deck_t *d, const char *target) {
    if (!target[0]) {  // back to the page this one was opened from; nowhere to go = stay
        if (d->back_count == 0) return;
        open_page(d, d->back[--d->back_count]);
        notify(d, DECK_CHANGED_PAGE, NULL);
        return;
    }
    int page = find_page(d, target);
    if (page < 0) {
        deck_log("deck: folder points to unknown page %s", target);
        return;
    }
    if (d->back_count == BACK_DEPTH) memmove(d->back, d->back + 1, sizeof(d->back[0]) * --d->back_count);
    d->back[d->back_count++] = d->current;
    open_page(d, (uint16_t)page);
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
    if (d->press.folder) open_folder(d, d->press.target);
    return true;
}

void deck_press_cancel(deck_t *d) {
    if (!d->press.active) return;
    d->press.folder = false;
    deck_press(d, d->press.event.key_id, deckpult_v0_PressType_PRESS_TYPE_UP);
}

bool deck_pressing(const deck_t *d) { return d->press.active; }

// ---- State ---------------------------------------------------------------------------------------------------------

const deckpult_v0_Page *deck_current_page(const deck_t *d) { return &d->page; }
const deck_manifest_t *deck_manifest(const deck_t *d) { return manifest(d); }
const deckpult_v0_SettingsUpdate *deck_settings(const deck_t *d) { return &d->settings; }
const deck_screen_t *deck_screen(const deck_t *d) { return &d->screen; }
bool deck_is_default_layout(const deck_t *d) { return d->use_default; }

deck_tile_view_t deck_tile_view(const deck_t *d, const deckpult_v0_Tile *t) {
    const live_t *live = find_live(d, d->current, t->key_id);
    bool on = live && live->on;
    const deckpult_v0_ToggleOn *alt = on ? t->toggle_on : NULL;
    deck_tile_view_t v = {
        .tile = t,
        .label = live && live->has_label ? live->label : alt ? alt->label : t->label,
        .icon_id = live && live->has_icon_id ? live->icon_id : alt ? alt->icon_id : t->icon_id,
        .bg_color = live && live->has_bg_color ? live->bg_color : alt ? alt->bg_color : t->bg_color,
        .value_text = live && live->has_value_text ? live->value_text : "",
        .progress = live && live->has_progress ? live->progress : -1.0f,
        .on = on,
    };
    return v;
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
