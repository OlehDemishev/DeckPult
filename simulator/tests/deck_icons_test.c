// Uploaded icons and read-back in the deck core and store (docs/EDITOR.md "Icons", "Pull"): every golden file in
// tests/icons (good ones stored under their id and read back byte for byte, bad ones refused with nothing left on
// flash), chunk rules (sizes, gaps, restarts, link loss), LayoutState (missing icons, when one is due), clean-up of
// icons the layout does not use, power loss at every flash step of an upload and of a commit, a full flash, and
// LayoutPage / IconRequest answers.
// Usage: deck_icons_test <tests/icons>
#include "deck/deck_core.h"
#include "deck/deck_store.h"

#include "pb_encode.h"
#include "test_util.h"

static const char *g_icons_dir;

// ---- Icon files ---------------------------------------------------------------------------------------------------

typedef struct {
    char id[24];
    char reason[32];  // bad files: what is wrong
    uint8_t *data;
    size_t len;
} icon_file_t;

static icon_file_t g_good[8], g_bad[16];
static int g_good_count, g_bad_count;

// The good file whose id starts with `prefix` ("i-2935" ...).
static const icon_file_t *good(const char *prefix) {
    for (int i = 0; i < g_good_count; i++)
        if (strncmp(g_good[i].id, prefix, strlen(prefix)) == 0) return &g_good[i];
    printf("no good icon %s\n", prefix);
    exit(2);
}

static void load_dir(const char *sub, icon_file_t *out, int *count, int max) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", g_icons_dir, sub);
    DIR *d = opendir(path);
    if (!d) {
        perror(path);
        exit(2);
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL && *count < max) {
        if (e->d_name[0] == '.') continue;
        icon_file_t *f = &out[(*count)++];
        memset(f, 0, sizeof(*f));
        const char *dot = strchr(e->d_name, '.');
        snprintf(f->id, sizeof(f->id), "%.*s", (int)(dot - e->d_name), e->d_name);
        const char *second = strchr(dot + 1, '.');
        if (second) snprintf(f->reason, sizeof(f->reason), "%.*s", (int)(second - dot - 1), dot + 1);
        char file[640];
        snprintf(file, sizeof(file), "%s/%s", path, e->d_name);
        f->data = read_bytes(file, &f->len);
    }
    closedir(d);
}

// ---- Deck on a temp flash -----------------------------------------------------------------------------------------

static int g_icon_changes;
static char g_last_icon[24];

static void changed(void *ctx, deck_change_t what, const char *key_id) {
    (void)ctx;
    if (what != DECK_CHANGED_ICON) return;
    g_icon_changes++;
    snprintf(g_last_icon, sizeof(g_last_icon), "%s", key_id);
}

static const deck_sinks_t k_sinks = {NULL, NULL, NULL, changed, NULL, NULL};
static const deck_screen_t k_screen = {320, 480, false, DECK_SCREEN_MEDIUM};

typedef struct {
    char dir[256];
    deck_fs_posix_t posix;
    deck_fs_t real;
    fault_fs_t fault;
    deck_fs_t fs;  // `real`, or the fault wrapper over it
    deck_store_t store;
    deck_t *deck;
    deckpult_v0_Error error;
} env_t;

static void open_deck(env_t *e) {
    deck_store_open(&e->store, &e->fs);
    e->deck = deck_create(&e->store, &k_screen, &k_sinks);
}

static void close_deck(env_t *e) {
    deck_destroy(e->deck);
    deck_store_close(&e->store);
    e->deck = NULL;
}

static void setup(env_t *e) {
    memset(e, 0, sizeof(*e));
    make_temp_dir(e->dir, sizeof(e->dir));
    deck_fs_posix_init(&e->real, &e->posix, e->dir);
    e->fs = e->real;
    g_quiet_log = true;
    open_deck(e);
}

// Power off and on, with the real flash.
static void restart(env_t *e) {
    close_deck(e);
    e->fs = e->real;
    open_deck(e);
}

// From now on through a failing flash (see test_util.h); the deck is restarted on it.
static void use_fault_fs(env_t *e, int fail_at) {
    close_deck(e);
    fault_fs_init(&e->fs, &e->fault, &e->real, fail_at);
    open_deck(e);
}

static void teardown(env_t *e) {
    close_deck(e);
    rm_tree(e->dir);
}

static bool error_is(env_t *e, deckpult_v0_ErrorCode code) {
    bool same = e->error.code == code;
    if (!same) printf("  error was %d: %s\n", e->error.code, e->error.message);
    memset(&e->error, 0, sizeof(e->error));
    return same;
}

static void icons_on_flash(env_t *e, char *out, size_t size) {
    char path[300];
    snprintf(path, sizeof(path), "%s/icons", e->dir);
    list_dir(path, out, size);
}

// ---- Layouts ------------------------------------------------------------------------------------------------------
// A: page "a" uses the 32x32 and 48x24 icons, a toggle whose "on" look has the 80x80 icon, a built-in symbol, an id
// that is no icon id, the 32x32 icon again; page "b" uses the 128x128 icon. B: one page with the 80x80 icon.

#define Q "i-293571917e56fe95789a"
#define W "i-1bf438c94661d7bfdb53"
#define D80 "i-21bd9cfb530eb09733ae"
#define D128 "i-0422626c057816522ff5"
#define DOT "i-18f8976c2f111a1de5d5"

static deckpult_v0_Tile tile(const char *key, const char *icon) {
    deckpult_v0_Tile t = deckpult_v0_Tile_init_zero;
    snprintf(t.key_id, sizeof(t.key_id), "%s", key);
    snprintf(t.icon_id, sizeof(t.icon_id), "%s", icon);
    t.kind = deckpult_v0_TileKind_TILE_KIND_HOST;
    return t;
}

static deckpult_v0_Page make_page(const char *id, deckpult_v0_Tile *tiles, pb_size_t count) {
    deckpult_v0_Page p = deckpult_v0_Page_init_zero;
    snprintf(p.page_id, sizeof(p.page_id), "%s", id);
    snprintf(p.name, sizeof(p.name), "Page %s", id);
    p.tiles = tiles;
    p.tiles_count = count;
    return p;
}

static deckpult_v0_Tile g_tiles_a[6], g_tiles_b[1], g_tiles_c[1];
static deckpult_v0_ToggleOn g_toggle_on;
static deckpult_v0_Page g_layout_a[2], g_layout_b[1];

static void make_layouts(void) {
    g_tiles_a[0] = tile("q", Q);
    g_tiles_a[1] = tile("w", W);
    g_tiles_a[2] = tile("toggle", "sym:mute");
    g_tiles_a[2].kind = deckpult_v0_TileKind_TILE_KIND_TOGGLE;
    snprintf(g_toggle_on.icon_id, sizeof(g_toggle_on.icon_id), D80);
    g_tiles_a[2].toggle_on = &g_toggle_on;
    g_tiles_a[3] = tile("sym", "sym:play");
    g_tiles_a[4] = tile("other", "not-an-icon");
    g_tiles_a[5] = tile("q2", Q);
    g_tiles_b[0] = tile("big", D128);
    g_tiles_c[0] = tile("disc", D80);
    g_layout_a[0] = make_page("a", g_tiles_a, 6);
    g_layout_a[1] = make_page("b", g_tiles_b, 1);
    g_layout_b[0] = make_page("c", g_tiles_c, 1);
}

static bool upload_layout(env_t *e, const char *id, uint32_t revision, const deckpult_v0_Page *pages, uint32_t count) {
    deckpult_v0_LayoutBegin b = deckpult_v0_LayoutBegin_init_zero;
    snprintf(b.layout_id, sizeof(b.layout_id), "%s", id);
    b.revision = revision;
    b.page_count = count;
    if (!deck_layout_begin(e->deck, &b, &e->error)) return false;
    for (uint32_t i = 0; i < count; i++) {
        deckpult_v0_LayoutPage p = deckpult_v0_LayoutPage_init_zero;
        p.revision = revision;
        p.index = i;
        p.has_page = true;
        p.page = pages[i];  // shallow: the deck does not keep it
        if (!deck_layout_page(e->deck, &p, &e->error)) return false;
    }
    deckpult_v0_LayoutCommit c = {revision};
    return deck_layout_commit(e->deck, &c, &e->error);
}

// ---- Chunks -------------------------------------------------------------------------------------------------------

static bool chunk(env_t *e, const char *id, uint32_t offset, uint32_t total, const uint8_t *data, size_t n) {
    deckpult_v0_IconChunk c = deckpult_v0_IconChunk_init_zero;
    snprintf(c.icon_id, sizeof(c.icon_id), "%s", id);
    c.offset = offset;
    c.total_size = total;
    c.data = malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(n ? n : 1));
    c.data->size = (pb_size_t)n;
    if (n) memcpy(c.data->bytes, data, n);
    bool ok = deck_icon_chunk(e->deck, &c, &e->error);
    free(c.data);
    return ok;
}

// The whole file in chunks of `size`; stops at the first refused chunk.
static bool upload_as(env_t *e, const char *id, const uint8_t *data, size_t len, size_t size) {
    for (size_t at = 0; at < len; at += size) {
        size_t n = len - at < size ? len - at : size;
        if (!chunk(e, id, (uint32_t)at, (uint32_t)len, data + at, n)) return false;
    }
    return len > 0 || chunk(e, id, 0, 0, data, 0);
}

static bool upload(env_t *e, const icon_file_t *f, size_t size) { return upload_as(e, f->id, f->data, f->len, size); }

// The icon as the host reads it back: IconRequest from offset 0 in answers of up to 4 096 bytes.
static bool read_back(env_t *e, const icon_file_t *f) {
    uint8_t *got = malloc(f->len + 4096);
    size_t at = 0;
    bool ok = true;
    for (;;) {
        deckpult_v0_IconRequest r = deckpult_v0_IconRequest_init_zero;
        snprintf(r.icon_id, sizeof(r.icon_id), "%s", f->id);
        r.offset = (uint32_t)at;
        size_t n = 0;
        uint32_t total = 0;
        if (!deck_read_icon(e->deck, &r, got + at, 4096, &n, &total, &e->error)) {
            ok = at == f->len && error_is(e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_ICON);  // past the end
            break;
        }
        ok &= total == f->len && n > 0 && n <= 4096;
        at += n;
        if (!ok || at > f->len) break;
    }
    ok = ok && at == f->len && memcmp(got, f->data, f->len) == 0;
    free(got);
    return ok;
}

static bool stored(env_t *e, const icon_file_t *f) {
    uint8_t *data = NULL;
    size_t len = 0;
    bool ok = deck_icon_file(e->deck, f->id, &data, &len) && len == f->len && memcmp(data, f->data, len) == 0;
    free(data);
    return ok;
}

static bool has_icon(env_t *e, const char *id) {
    deckpult_v0_IconRequest r = deckpult_v0_IconRequest_init_zero;
    snprintf(r.icon_id, sizeof(r.icon_id), "%s", id);
    uint8_t b[1];
    size_t n;
    uint32_t total;
    bool ok = deck_read_icon(e->deck, &r, b, 1, &n, &total, &e->error);
    memset(&e->error, 0, sizeof(e->error));
    return ok;
}

// LayoutState as "layout revision pages: missing,missing".
static void state(env_t *e, char *out, size_t size) {
    deckpult_v0_LayoutState s;
    CHECK(deck_layout_state(e->deck, &s));
    int n = snprintf(out, size, "%s %lu %lu:", s.layout_id, (unsigned long)s.revision, (unsigned long)s.page_count);
    for (pb_size_t i = 0; i < s.missing_icons_count && n > 0 && (size_t)n < size; i++)
        n += snprintf(out + n, size - (size_t)n, "%s%s", i ? "," : "", s.missing_icons[i]);
    pb_release(deckpult_v0_LayoutState_fields, &s);
}

// ---- Tests --------------------------------------------------------------------------------------------------------

static void test_good_icons(void) {
    env_t e;
    setup(&e);
    CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
    CHECK(deck_take_state_due(e.deck));
    const size_t sizes[] = {4096, 1000, 7, 1};
    for (int i = 0; i < g_good_count; i++) {
        const icon_file_t *f = &g_good[i];
        for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {  // the same icon again replaces it
            g_icon_changes = 0;
            CHECK(upload(&e, f, sizes[s]));
            CHECK(g_icon_changes == 1);
            CHECK_STR(g_last_icon, f->id);
            CHECK(deck_take_state_due(e.deck));
            CHECK(!deck_take_state_due(e.deck));  // once
            CHECK(stored(&e, f));
            CHECK(read_back(&e, f));
        }
    }
    char files[512];
    icons_on_flash(&e, files, sizeof(files));
    CHECK_STR(files, D128 "," DOT "," W "," D80 "," Q);  // no temp file; the unused 1x1 icon stays until a commit
    char st[256];
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 5 2:");
    // Read-back past the end, of an unknown or invalid id.
    deckpult_v0_IconRequest r = deckpult_v0_IconRequest_init_zero;
    uint8_t buf[16];
    size_t n;
    uint32_t total;
    snprintf(r.icon_id, sizeof(r.icon_id), Q);
    r.offset = (uint32_t)good(Q)->len;
    CHECK(!deck_read_icon(e.deck, &r, buf, sizeof(buf), &n, &total, &e.error));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_ICON));
    r.offset = 10;
    CHECK(deck_read_icon(e.deck, &r, buf, sizeof(buf), &n, &total, &e.error) && n == 16 && total == good(Q)->len);
    CHECK(memcmp(buf, good(Q)->data + 10, 16) == 0);
    snprintf(r.icon_id, sizeof(r.icon_id), "i-00000000000000000000");
    r.offset = 0;
    CHECK(!deck_read_icon(e.deck, &r, buf, sizeof(buf), &n, &total, &e.error));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_ICON));
    snprintf(r.icon_id, sizeof(r.icon_id), "../manifest");
    CHECK(!deck_read_icon(e.deck, &r, buf, sizeof(buf), &n, &total, &e.error));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_ICON));
    // Kept over a restart.
    restart(&e);
    CHECK(stored(&e, good(Q)) && stored(&e, good(D128)));
    teardown(&e);
}

static void test_bad_icons(void) {
    env_t e;
    setup(&e);
    CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
    deck_take_state_due(e.deck);
    const size_t sizes[] = {4096, 1};
    for (int i = 0; i < g_bad_count; i++) {
        const icon_file_t *f = &g_bad[i];
        for (size_t s = 0; s < 2; s++) {
            g_icon_changes = 0;
            bool ok = upload(&e, f, sizes[s]);
            if (ok) printf("FAIL bad icon %s (%s) accepted\n", f->id, f->reason);
            CHECK(!ok);
            CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
            CHECK(g_icon_changes == 0 && !deck_take_state_due(e.deck));
            CHECK(!has_icon(&e, f->id));
            char files[256];
            icons_on_flash(&e, files, sizeof(files));
            CHECK_STR(files, "");  // not even the temp file
        }
    }
    // The deck still takes a good icon.
    CHECK(upload(&e, good(Q), 4096));
    teardown(&e);
}

static void test_chunk_rules(void) {
    env_t e;
    setup(&e);
    CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
    const icon_file_t *f = good(D80);  // 7 436 bytes
    const uint32_t len = (uint32_t)f->len;
    static uint8_t big[4097];
    const char *bad_ids[] = {"", "sym:play", "i-0422626C057816522FF5", "i-0422626c057816522ff", "x-0422626c057816522ff5",
                             "i-0422626c057816522fg5"};
    for (size_t i = 0; i < sizeof(bad_ids) / sizeof(bad_ids[0]); i++) {
        CHECK(!chunk(&e, bad_ids[i], 0, len, f->data, 100));
        CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    }
    // Sizes: empty and over 4 096 bytes; a total over the largest icon file, also one of 4 GB (checked before any
    // allocation or write).
    CHECK(!chunk(&e, f->id, 0, len, f->data, 0));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    memcpy(big, f->data, sizeof(big));
    CHECK(!chunk(&e, f->id, 0, len, big, sizeof(big)));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    CHECK(!chunk(&e, f->id, 0, 12 + 4 * 256 + 128 * 128 + 1, f->data, 100));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    CHECK(!chunk(&e, f->id, 0, 0xFFFFFFFFu, f->data, 100));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    // A chunk that does not continue an upload, a gap, another total, past the total.
    CHECK(!chunk(&e, f->id, 4096, len, f->data + 4096, 100));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    CHECK(chunk(&e, f->id, 0, len, f->data, 4096));
    CHECK(!chunk(&e, f->id, 4097, len, f->data + 4097, 100));  // gap of one byte
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    CHECK(!chunk(&e, f->id, 4096, len, f->data + 4096, len - 4096));  // the upload was dropped
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    CHECK(chunk(&e, f->id, 0, len, f->data, 4096));
    CHECK(!chunk(&e, f->id, 4096, len + 1, f->data + 4096, 100));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    CHECK(chunk(&e, f->id, 0, len, f->data, 4096));
    CHECK(!chunk(&e, f->id, 4096, len, big, 4096));  // 8 192 > total
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    // Another icon's chunk in the middle drops the first upload.
    CHECK(chunk(&e, f->id, 0, len, f->data, 4096));
    CHECK(!chunk(&e, Q, 100, (uint32_t)good(Q)->len, good(Q)->data + 100, 100));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    CHECK(!chunk(&e, f->id, 4096, len, f->data + 4096, len - 4096));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    // Offset 0 restarts an upload in progress.
    CHECK(chunk(&e, f->id, 0, len, f->data, 4096));
    CHECK(chunk(&e, f->id, 0, len, f->data, 1000));
    CHECK(chunk(&e, f->id, 1000, len, f->data + 1000, 4096));
    CHECK(chunk(&e, f->id, 5096, len, f->data + 5096, len - 5096));
    CHECK(stored(&e, f));
    // Content that does not fit the id: refused after the last chunk, nothing kept.
    CHECK(!upload_as(&e, "i-0123456789abcdef0123", good(Q)->data, good(Q)->len, 4096));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    CHECK(!has_icon(&e, "i-0123456789abcdef0123"));
    teardown(&e);
}

// The link is lost in the middle: the deck drops the upload; the app sends the icon again from offset 0.
static void test_resume_after_link_loss(void) {
    env_t e;
    setup(&e);
    CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
    const icon_file_t *f = good(D128);
    CHECK(chunk(&e, f->id, 0, (uint32_t)f->len, f->data, 4096));
    CHECK(chunk(&e, f->id, 4096, (uint32_t)f->len, f->data + 4096, 4096));
    deck_link_lost(e.deck);
    char files[256];
    icons_on_flash(&e, files, sizeof(files));
    CHECK_STR(files, "");  // the temp file is gone at once
    CHECK(!chunk(&e, f->id, 8192, (uint32_t)f->len, f->data + 8192, 4096));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    char st[256];
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 5 2:" Q "," W "," D80 "," D128);
    CHECK(upload(&e, f, 4096));
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 5 2:" Q "," W "," D80);
    // Power off in the middle of an upload: the temp file is removed at boot.
    CHECK(chunk(&e, Q, 0, (uint32_t)good(Q)->len, good(Q)->data, 500));
    restart(&e);
    icons_on_flash(&e, files, sizeof(files));
    CHECK_STR(files, D128);
    CHECK(!chunk(&e, Q, 500, (uint32_t)good(Q)->len, good(Q)->data + 500, 500));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_ICON_CHUNK));
    teardown(&e);
}

static void test_layout_state(void) {
    env_t e;
    setup(&e);
    char st[256];
    state(&e, st, sizeof(st));
    CHECK_STR(st, "default 0 2:");  // the built-in layout uses built-in icons only
    CHECK(!deck_take_state_due(e.deck));
    // Page order, tile order, the toggle's "on" icon after the tile's own; no duplicates, no built-in or other ids.
    CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
    CHECK(deck_take_state_due(e.deck));
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 5 2:" Q "," W "," D80 "," D128);
    // A failed commit or a refused chunk owes no state.
    deckpult_v0_LayoutCommit c = {9};
    CHECK(!deck_layout_commit(e.deck, &c, &e.error));
    memset(&e.error, 0, sizeof(e.error));
    CHECK(!chunk(&e, Q, 0, 3, good(Q)->data, 3));
    memset(&e.error, 0, sizeof(e.error));
    CHECK(!deck_take_state_due(e.deck));
    CHECK(upload(&e, good(W), 4096));
    CHECK(deck_take_state_due(e.deck));
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 5 2:" Q "," D80 "," D128);
    // An icon the layout does not use is stored, but changes nothing in the list.
    CHECK(upload(&e, good(DOT), 4096));
    CHECK(deck_take_state_due(e.deck));
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 5 2:" Q "," D80 "," D128);
    // After a restart: the same list (icons on flash are found again).
    restart(&e);
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 5 2:" Q "," D80 "," D128);
    // A corrupt icon file is dropped at boot and is missing again.
    char path[320];
    snprintf(path, sizeof(path), "%s/icons/" W, e.dir);
    size_t len;
    uint8_t *data = read_bytes(path, &len);
    data[20] ^= 1;
    write_bytes(path, data, len);
    free(data);
    restart(&e);
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 5 2:" Q "," W "," D80 "," D128);
    teardown(&e);
}

static void test_unused_icons_removed(void) {
    env_t e;
    setup(&e);
    CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
    const char *all[] = {Q, W, D80, D128, DOT};
    for (int i = 0; i < 5; i++) CHECK(upload(&e, good(all[i]), 4096));
    char files[512];
    restart(&e);  // the boot finishes clean-ups: the 1x1 icon is not used
    icons_on_flash(&e, files, sizeof(files));
    CHECK_STR(files, D128 "," W "," D80 "," Q);
    CHECK(upload_layout(&e, "other", 6, g_layout_b, 1));  // uses only the 80x80 icon
    icons_on_flash(&e, files, sizeof(files));
    CHECK_STR(files, D80);
    char st[256];
    state(&e, st, sizeof(st));
    CHECK_STR(st, "other 6 1:");
    CHECK(upload_layout(&e, "icons", 7, g_layout_a, 2));
    state(&e, st, sizeof(st));
    CHECK_STR(st, "icons 7 2:" Q "," W "," D128);
    // A refused layout changes nothing.
    CHECK(upload(&e, good(Q), 4096));
    deckpult_v0_LayoutBegin b = deckpult_v0_LayoutBegin_init_zero;
    snprintf(b.layout_id, sizeof(b.layout_id), "half");
    b.revision = 8;
    b.page_count = 2;
    CHECK(deck_layout_begin(e.deck, &b, &e.error));
    deckpult_v0_LayoutCommit c = {8};
    CHECK(!deck_layout_commit(e.deck, &c, &e.error));
    memset(&e.error, 0, sizeof(e.error));
    icons_on_flash(&e, files, sizeof(files));
    CHECK_STR(files, D80 "," Q);
    teardown(&e);
}

// Power is lost at every flash step of an upload in turn. After the restart the icon is either fully there (and reads
// back right) or not at all; no temp file is left; the layout is unchanged.
static void test_power_loss_during_upload(void) {
    const icon_file_t *f = good(D128);
    int total_steps = 0;
    for (int fail_at = 1; fail_at < 200; fail_at++) {
        env_t e;
        setup(&e);
        CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
        use_fault_fs(&e, fail_at);
        bool done = upload(&e, f, 1000);
        bool failed = e.fault.failed;
        restart(&e);
        char files[256];
        icons_on_flash(&e, files, sizeof(files));
        bool there = strcmp(files, D128) == 0;
        if (!(there || files[0] == 0)) printf("FAIL power loss at step %d: flash holds %s\n", fail_at, files);
        CHECK(there || files[0] == 0);
        if (there) CHECK(stored(&e, f) && read_back(&e, f));
        if (done) CHECK(there);
        CHECK_STR(deck_manifest(e.deck)->layout_id, "icons");
        teardown(&e);
        if (!failed) {
            total_steps = fail_at - 1;
            break;
        }
    }
    // mkdir, 18 writes or appends, the CRC, the rename; plus what opening the store did.
    CHECK(total_steps >= 21);
}

// Power is lost at every flash step of a commit that makes icons unused. After the restart: the old layout with all
// its icons, or the new one; never an icon missing that the active layout had; unused ones gone once the boot is over.
static void test_power_loss_during_clean_up(void) {
    int total_steps = 0;
    for (int fail_at = 1; fail_at < 200; fail_at++) {
        env_t e;
        setup(&e);
        CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
        CHECK(upload(&e, good(Q), 4096) && upload(&e, good(D80), 4096) && upload(&e, good(D128), 4096));
        use_fault_fs(&e, fail_at);
        upload_layout(&e, "other", 6, g_layout_b, 1);
        memset(&e.error, 0, sizeof(e.error));
        bool failed = e.fault.failed;
        restart(&e);
        char files[256];
        icons_on_flash(&e, files, sizeof(files));
        if (strcmp(deck_manifest(e.deck)->layout_id, "icons") == 0) {
            CHECK_STR(files, D128 "," D80 "," Q);
        } else {
            CHECK_STR(deck_manifest(e.deck)->layout_id, "other");
            CHECK_STR(files, D80);
        }
        teardown(&e);
        if (!failed) {
            total_steps = fail_at - 1;
            break;
        }
    }
    CHECK(total_steps > 5);
}

static void test_storage_full(void) {
    env_t e;
    setup(&e);
    CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
    // A small flash: room for the 32x32 icon (1 060 bytes with its CRC), not for the 128x128 one.
    close_deck(&e);
    small_fs_init(&e.fs, &e.fault, &e.real, e.dir, du(e.dir) + 2000);
    open_deck(&e);
    CHECK(!upload(&e, good(D128), 4096));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_STORAGE_FULL));
    CHECK(e.fault.full > 0);
    char files[256];
    icons_on_flash(&e, files, sizeof(files));
    CHECK_STR(files, "");  // the part written is removed again
    CHECK(upload(&e, good(Q), 4096));  // the deck keeps going
    CHECK(stored(&e, good(Q)));
    // A layout page that does not fit: STORAGE_FULL, the active layout stays.
    deckpult_v0_Tile many[60];
    for (int i = 0; i < 60; i++) {
        char key[16];
        snprintf(key, sizeof(key), "k%d", i);
        many[i] = tile(key, D128);
        snprintf(many[i].label, sizeof(many[i].label), "A label long enough to fill the flash %d", i);
    }
    deckpult_v0_Page big_page = make_page("big", many, 60);
    CHECK(!upload_layout(&e, "big", 9, &big_page, 1));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_STORAGE_FULL));
    CHECK_STR(deck_manifest(e.deck)->layout_id, "icons");
    teardown(&e);
}

static void test_page_read_back(void) {
    env_t e;
    setup(&e);
    deckpult_v0_LayoutPageRequest r = deckpult_v0_LayoutPageRequest_init_zero;
    uint8_t *buf;
    size_t len;
    // The default layout (revision 0) can be read back too.
    for (r.index = 0; r.index < 2; r.index++) {
        CHECK(deck_read_page(e.deck, &r, 32, &buf, &len, &e.error));
        deckpult_v0_Page p = deckpult_v0_Page_init_zero;
        pb_istream_t is = pb_istream_from_buffer(buf + 32, len);
        CHECK(pb_decode(&is, deckpult_v0_Page_fields, &p) && p.tiles_count > 0);
        CHECK_STR(p.page_id, deck_manifest(e.deck)->page_ids[r.index]);
        pb_release(deckpult_v0_Page_fields, &p);
        free(buf);
    }
    CHECK(upload_layout(&e, "icons", 5, g_layout_a, 2));
    for (uint32_t i = 0; i < 2; i++) {  // the bytes as they were sent
        r.revision = 5;
        r.index = i;
        CHECK(deck_read_page(e.deck, &r, 32, &buf, &len, &e.error));
        uint8_t want[2048];
        pb_ostream_t os = pb_ostream_from_buffer(want, sizeof(want));
        CHECK(pb_encode(&os, deckpult_v0_Page_fields, &g_layout_a[i]));
        CHECK(len == os.bytes_written && memcmp(buf + 32, want, len) == 0);
        free(buf);
    }
    r.revision = 4;
    r.index = 0;
    CHECK(!deck_read_page(e.deck, &r, 32, &buf, &len, &e.error) && !buf);
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    r.revision = 5;
    r.index = 2;
    CHECK(!deck_read_page(e.deck, &r, 32, &buf, &len, &e.error) && !buf);
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_PAGE));
    r.revision = 4;  // the revision is checked first: the app restarts its pull
    CHECK(!deck_read_page(e.deck, &r, 32, &buf, &len, &e.error));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    teardown(&e);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: deck_icons_test <tests/icons>\n");
        return 2;
    }
    g_icons_dir = argv[1];
    load_dir("good", g_good, &g_good_count, 8);
    load_dir("bad", g_bad, &g_bad_count, 16);
    CHECK(g_good_count == 5 && g_bad_count == 13);
    for (int i = 0; i < g_bad_count; i++) CHECK(g_bad[i].reason[0]);
    make_layouts();
    test_good_icons();
    test_bad_icons();
    test_chunk_rules();
    test_resume_after_link_loss();
    test_layout_state();
    test_unused_icons_removed();
    test_power_loss_during_upload();
    test_power_loss_during_clean_up();
    test_storage_full();
    test_page_read_back();
    for (int i = 0; i < g_good_count; i++) free(g_good[i].data);
    for (int i = 0; i < g_bad_count; i++) free(g_bad[i].data);
    return test_summary("deck_icons_test");
}
