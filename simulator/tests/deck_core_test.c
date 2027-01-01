// Deck core (firmware/src/deck/deck_core.c) against the cases of tools/virtual-deck/test/session.test.ts, plus what
// only the device has: flash, the default layout, presses that outlive a page change.
// Usage: deck_core_test <tests/protocol-fixtures/pb>
#include "deck/deck_calendar.h"
#include "deck/deck_core.h"
#include "deck_strings.h"

#include "test_util.h"

// ---- Recording sinks --------------------------------------------------------------------------------------------------

typedef struct {
    char key_id[24];
    pb_size_t count;
    pb_size_t kinds[4];
    uint32_t delays[4];
    pb_size_t delays_count;
    deckpult_v0_HidAction first;
} hid_record_t;

static hid_record_t g_hid[32];
static int g_hid_count;
static deckpult_v0_KeyEvent g_keys[32];
static int g_key_count;
static char g_screen[8];
static int g_weather_changes, g_side_changes, g_page_changes, g_tile_changes, g_settings_changes, g_other_page_changes;
static char g_other_page_id[24];

static void run_hid(void *ctx, const char *page_id, const char *key_id, const deckpult_v0_HidAction *actions,
                    pb_size_t count, const uint32_t *delays, pb_size_t delays_count) {
    (void)ctx;
    (void)page_id;
    hid_record_t *r = &g_hid[g_hid_count++ % 32];
    memset(r, 0, sizeof(*r));
    snprintf(r->key_id, sizeof(r->key_id), "%s", key_id);
    r->count = count;
    r->first = actions[0];
    r->delays_count = delays_count;
    for (pb_size_t i = 0; i < count && i < 4; i++) r->kinds[i] = actions[i].which_kind;
    for (pb_size_t i = 0; i < delays_count && i < 4; i++) r->delays[i] = delays[i];
}

static void send_key_event(void *ctx, const deckpult_v0_KeyEvent *event) {
    (void)ctx;
    g_keys[g_key_count++ % 32] = *event;
}

static deckpult_v0_EncoderEvent g_encs[32];
static size_t g_enc_count;

static void send_encoder_event(void *ctx, const deckpult_v0_EncoderEvent *event) {
    (void)ctx;
    g_encs[g_enc_count++ % 32] = *event;
}

static deckpult_v0_QuestionAnswer g_answers[8];
static int g_answer_count, g_question_changes;

static void send_question_answer(void *ctx, const deckpult_v0_QuestionAnswer *answer) {
    (void)ctx;
    g_answers[g_answer_count++ % 8] = *answer;
}

static void changed(void *ctx, deck_change_t what, const char *key_id) {
    (void)ctx;
    (void)key_id;
    if (what == DECK_CHANGED_PAGE) g_page_changes++;
    if (what == DECK_CHANGED_TILE) g_tile_changes++;
    if (what == DECK_CHANGED_SIDE) g_side_changes++;
    if (what == DECK_CHANGED_WEATHER) g_weather_changes++;
    if (what == DECK_CHANGED_SETTINGS) g_settings_changes++;
    if (what == DECK_CHANGED_QUESTION) g_question_changes++;
    if (what == DECK_CHANGED_SCREEN) snprintf(g_screen, sizeof(g_screen), "%s", key_id ? key_id : "");
    if (what == DECK_CHANGED_OTHER_PAGE) {
        g_other_page_changes++;
        snprintf(g_other_page_id, sizeof(g_other_page_id), "%s", key_id ? key_id : "");
    }
}

static const deck_sinks_t k_sinks = {NULL, run_hid, send_key_event, changed, send_encoder_event, send_question_answer};
static const deck_screen_t k_round = {240, 240, true, DECK_SCREEN_SMALL};

// ---- Fixture layout: "desk" revision 42, pages main (HID, widget, folder) and claude (host, toggles, encoder) ----

static deckpult_v0_Envelope g_page_main, g_page_claude;

typedef struct {
    char dir[256];
    deck_fs_posix_t posix;
    deck_fs_t fs;
    deck_store_t store;
    deck_t *deck;
    deckpult_v0_Error error;
} env_t;

static deckpult_v0_LayoutBegin begin_msg(const char *layout_id, uint32_t revision, uint32_t count, const char *start) {
    deckpult_v0_LayoutBegin b = deckpult_v0_LayoutBegin_init_zero;
    snprintf(b.layout_id, sizeof(b.layout_id), "%s", layout_id);
    snprintf(b.start_page_id, sizeof(b.start_page_id), "%s", start);
    b.revision = revision;
    b.page_count = count;
    return b;
}

static bool begin(env_t *e, uint32_t revision, uint32_t count, const char *start) {
    deckpult_v0_LayoutBegin b = begin_msg("next", revision, count, start);
    return deck_layout_begin(e->deck, &b, &e->error);
}

// Page `index` of the fixture layout (0 = main, 1 = claude), sent as LayoutPage{revision, index}.
static bool page(env_t *e, uint32_t revision, uint32_t index) {
    deckpult_v0_LayoutPage p = (index == 0 ? g_page_main : g_page_claude).body.layout_page;  // shallow copy
    p.revision = revision;
    p.index = index;
    return deck_layout_page(e->deck, &p, &e->error);
}

static bool commit(env_t *e, uint32_t revision) {
    deckpult_v0_LayoutCommit c = {revision};
    return deck_layout_commit(e->deck, &c, &e->error);
}

static bool error_is(env_t *e, deckpult_v0_ErrorCode code) {
    bool same = e->error.code == code;
    if (!same) printf("  error was %d: %s\n", e->error.code, e->error.message);
    memset(&e->error, 0, sizeof(e->error));
    return same;
}

static void reset_records(void) {
    g_hid_count = g_key_count = g_page_changes = g_tile_changes = g_settings_changes = g_other_page_changes = 0;
}

// A deck with an empty flash, then (if `upload`) the fixture layout uploaded and committed.
static void setup(env_t *e, bool upload) {
    memset(e, 0, sizeof(*e));
    make_temp_dir(e->dir, sizeof(e->dir));
    deck_fs_posix_init(&e->fs, &e->posix, e->dir);
    g_quiet_log = true;
    deck_store_open(&e->store, &e->fs);
    e->deck = deck_create(&e->store, &k_round, &k_sinks);
    if (upload) {
        deckpult_v0_LayoutBegin b = begin_msg("desk", 42, 2, "main");
        CHECK(deck_layout_begin(e->deck, &b, &e->error));
        CHECK(page(e, 42, 0));
        CHECK(page(e, 42, 1));
        CHECK(commit(e, 42));
    }
    g_quiet_log = false;
    reset_records();
}

static void teardown(env_t *e) {
    deck_destroy(e->deck);
    deck_store_close(&e->store);
    rm_tree(e->dir);
}

static void tap(env_t *e, const char *key_id) {
    CHECK(deck_press(e->deck, key_id, deckpult_v0_PressType_PRESS_TYPE_DOWN));
    CHECK(deck_press(e->deck, key_id, deckpult_v0_PressType_PRESS_TYPE_UP));
}

static const char *current(env_t *e) { return deck_current_page(e->deck)->page_id; }

static deck_tile_view_t view(env_t *e, const char *key_id) {
    const deckpult_v0_Page *p = deck_current_page(e->deck);
    for (pb_size_t i = 0; i < p->tiles_count; i++)
        if (!strcmp(p->tiles[i].key_id, key_id)) return deck_tile_view(e->deck, &p->tiles[i]);
    printf("FAIL: no tile %s on %s\n", key_id, p->page_id);
    exit(1);
}

static bool active_page(env_t *e, const char *page_id) {
    deckpult_v0_ActivePage a = deckpult_v0_ActivePage_init_zero;
    snprintf(a.page_id, sizeof(a.page_id), "%s", page_id);
    return deck_active_page(e->deck, &a, &e->error);
}

static deckpult_v0_TileUpdate tile_update(const char *page_id, const char *key_id) {
    deckpult_v0_TileUpdate u = deckpult_v0_TileUpdate_init_zero;
    snprintf(u.page_id, sizeof(u.page_id), "%s", page_id);
    snprintf(u.key_id, sizeof(u.key_id), "%s", key_id);
    return u;
}

// ---- layout upload -------------------------------------------------------------------------------------------------

static void test_upload_activates_on_commit(void) {
    env_t e;
    setup(&e, true);
    const deck_manifest_t *m = deck_manifest(e.deck);
    CHECK(!deck_is_default_layout(e.deck));
    CHECK(m->page_count == 2);
    CHECK_STR(m->page_ids[0], "main");
    CHECK_STR(m->page_ids[1], "claude");
    CHECK_STR(m->layout_id, "desk");
    CHECK_STR(current(&e), "main");
    teardown(&e);
}

static void test_missing_page_keeps_layout(void) {
    env_t e;
    setup(&e, true);
    CHECK(begin(&e, 43, 2, "main"));
    CHECK(page(&e, 43, 0));
    CHECK(!commit(&e, 43) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    CHECK(deck_manifest(e.deck)->revision == 42);
    CHECK(g_page_changes == 0);
    teardown(&e);
}

static void test_wrong_revision_page(void) {
    env_t e;
    setup(&e, true);
    CHECK(begin(&e, 43, 2, "main"));
    CHECK(page(&e, 43, 0));
    CHECK(!page(&e, 41, 1) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    CHECK(!commit(&e, 43) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));  // page 1 never arrived
    CHECK(deck_manifest(e.deck)->revision == 42);
    teardown(&e);
}

static void test_wrong_revision_commit(void) {
    env_t e;
    setup(&e, true);
    CHECK(begin(&e, 43, 1, "main"));
    CHECK(page(&e, 43, 0));
    CHECK(!commit(&e, 44) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    CHECK(deck_manifest(e.deck)->revision == 42);
    teardown(&e);
}

static void test_index_out_of_range(void) {
    env_t e;
    setup(&e, true);
    CHECK(begin(&e, 43, 1, "main"));
    CHECK(!page(&e, 43, 1) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    teardown(&e);
}

static void test_new_begin_discards_staged(void) {
    env_t e;
    setup(&e, true);
    CHECK(begin(&e, 43, 2, "main"));
    CHECK(page(&e, 43, 0));
    CHECK(page(&e, 43, 1));
    CHECK(begin(&e, 44, 2, "claude"));  // restart midway
    CHECK(page(&e, 44, 1));
    CHECK(!commit(&e, 44) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));  // 43's pages are gone
    CHECK(deck_manifest(e.deck)->revision == 42);

    CHECK(begin(&e, 45, 2, "claude"));
    CHECK(page(&e, 45, 1));
    CHECK(page(&e, 45, 0));
    CHECK(page(&e, 45, 0));  // a repeated index replaces the staged page
    CHECK(commit(&e, 45));
    CHECK_STR(deck_manifest(e.deck)->layout_id, "next");
    CHECK(deck_manifest(e.deck)->revision == 45);
    CHECK_STR(current(&e), "claude");
    CHECK(g_page_changes == 1);
    teardown(&e);
}

static void test_commit_or_page_without_begin(void) {
    env_t e;
    setup(&e, true);
    CHECK(!commit(&e, 42) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    CHECK(!page(&e, 42, 0) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    teardown(&e);
}

static void test_unknown_start_page(void) {
    env_t e;
    setup(&e, true);
    CHECK(begin(&e, 43, 1, "nowhere"));
    CHECK(page(&e, 43, 0));
    CHECK(!commit(&e, 43) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    teardown(&e);
}

static void test_link_lost_discards_staged(void) {
    env_t e;
    setup(&e, true);
    CHECK(begin(&e, 43, 1, "main"));
    CHECK(page(&e, 43, 0));
    deck_link_lost(e.deck);
    CHECK(!commit(&e, 43) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    CHECK(deck_manifest(e.deck)->revision == 42);
    teardown(&e);
}

// Not in the virtual deck: limits and checks of the proto comment that it leaves to its happy path.
static void test_bad_layouts(void) {
    env_t e;
    setup(&e, true);
    CHECK(begin(&e, 43, 0, ""));  // at least one page is required
    CHECK(!commit(&e, 43) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    CHECK(!begin(&e, 43, DECK_MAX_PAGES + 1, "") && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    CHECK(!page(&e, 43, 0) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));  // that begin staged nothing
    CHECK(begin(&e, 43, 2, ""));
    CHECK(page(&e, 43, 0));
    deckpult_v0_LayoutPage dup = g_page_main.body.layout_page;
    dup.revision = 43;
    dup.index = 1;
    CHECK(deck_layout_page(e.deck, &dup, &e.error));
    CHECK(!commit(&e, 43) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));  // duplicate page ids
    deckpult_v0_LayoutPage empty = deckpult_v0_LayoutPage_init_zero;
    CHECK(begin(&e, 44, 1, ""));
    empty.revision = 44;
    CHECK(!deck_layout_page(e.deck, &empty, &e.error) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    CHECK(deck_manifest(e.deck)->revision == 42);

    CHECK(begin(&e, 46, 2, ""));  // empty start page = the first page
    CHECK(page(&e, 46, 1));
    CHECK(page(&e, 46, 0));
    CHECK(commit(&e, 46));
    CHECK_STR(current(&e), "main");
    teardown(&e);
}

// ---- presses -------------------------------------------------------------------------------------------------------

// The fixture pages again, in another order, as layout `id`: what the editor sends after a change.
static void send_again(env_t *e, const char *id, uint32_t revision, bool with_claude) {
    deckpult_v0_LayoutBegin b = begin_msg(id, revision, with_claude ? 2 : 1, "main");
    CHECK(deck_layout_begin(e->deck, &b, &e->error));
    for (uint32_t i = 0; i < b.page_count; i++) {
        deckpult_v0_LayoutPage p = (with_claude && i == 0 ? g_page_claude : g_page_main).body.layout_page;
        p.revision = revision;
        p.index = i;
        CHECK(deck_layout_page(e->deck, &p, &e->error));
    }
    CHECK(commit(e, revision));
}

static void test_edited_layout_keeps_page(void) {
    env_t e;
    setup(&e, true);
    tap(&e, "k4");  // main -> claude
    g_page_changes = 0;
    send_again(&e, "desk", 43, true);
    CHECK_STR(current(&e), "claude");
    CHECK(deck_current_page_index(e.deck) == 0 && deck_back_page(e.deck) == 1);  // the pages changed places
    CHECK(g_page_changes == 1);
    tap(&e, "back");
    CHECK_STR(current(&e), "main");

    tap(&e, "k4");
    send_again(&e, "desk", 44, false);  // the open page is gone
    CHECK_STR(current(&e), "main");
    CHECK(deck_back_page(e.deck) == -1);

    send_again(&e, "desk", 45, true);
    tap(&e, "k4");
    CHECK_STR(current(&e), "claude");
    send_again(&e, "other", 46, true);  // another layout starts at its beginning
    CHECK_STR(current(&e), "main");
    CHECK(deck_back_page(e.deck) == -1);
    teardown(&e);
}

static void test_folder_back(void) {
    env_t e;
    setup(&e, true);
    CHECK(deck_trans_tile(e.deck) == -1 && deck_back_page(e.deck) == -1);
    int main_page = deck_current_page_index(e.deck), folder = -1;
    for (int i = 0; i < (int)deck_current_page(e.deck)->tiles_count; i++)
        if (strcmp(deck_current_page(e.deck)->tiles[i].key_id, "k4") == 0) folder = i;
    tap(&e, "k4");  // main -> claude
    CHECK_STR(current(&e), "claude");
    CHECK(folder >= 0 && deck_trans_tile(e.deck) == folder && deck_back_page(e.deck) == main_page);
    CHECK(deck_take_trans_dir(e.deck) == DECK_TRANS_UP && deck_trans_tile(e.deck) == -1);
    tap(&e, "back");
    CHECK_STR(current(&e), "main");
    CHECK(deck_trans_tile(e.deck) == folder && deck_back_page(e.deck) == -1);  // back into the same tile
    CHECK(deck_take_trans_dir(e.deck) == DECK_TRANS_DOWN);
    tap(&e, "k4");
    deck_take_trans_dir(e.deck);
    deck_side_home(e.deck);  // home closes the folder as well
    CHECK_STR(current(&e), "main");
    CHECK(deck_trans_tile(e.deck) == folder);
    CHECK(active_page(&e, "claude"));
    CHECK(deck_trans_tile(e.deck) == -1);
    CHECK(active_page(&e, "main"));
    CHECK(active_page(&e, "claude"));
    CHECK_STR(current(&e), "claude");
    tap(&e, "back");  // nowhere to go back to
    CHECK_STR(current(&e), "claude");
    CHECK(g_key_count == 0);
    teardown(&e);
}

// A play key is on while the computer plays music, a mute key while its sound is off (D-051's messages).
static void test_media_keys_follow(void) {
    env_t e;
    setup(&e, true);
    deckpult_v0_HidAction media = deckpult_v0_HidAction_init_zero;
    media.which_kind = deckpult_v0_HidAction_media_tag;
    media.kind.media = deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE;
    deckpult_v0_Tile t = deckpult_v0_Tile_init_zero;
    t.kind = deckpult_v0_TileKind_TILE_KIND_HID;
    snprintf(t.key_id, sizeof t.key_id, "play");
    snprintf(t.icon_id, sizeof t.icon_id, "sym:play");
    t.hid_actions = &media;
    t.hid_actions_count = 1;
    CHECK(!deck_tile_view(e.deck, &t).on);
    deckpult_v0_TileUpdate u = deckpult_v0_TileUpdate_init_zero;
    snprintf(u.page_id, sizeof u.page_id, "%s", DECK_SIDE_PAGE);
    snprintf(u.key_id, sizeof u.key_id, "media");
    u.has_value_text = true;
    snprintf(u.value_text, sizeof u.value_text, "playing");
    CHECK(deck_tile_update(e.deck, &u, NULL));
    CHECK(deck_tile_view(e.deck, &t).on);
    CHECK_STR(deck_tile_view(e.deck, &t).icon_id, "sym:pause");
    media.kind.media = deckpult_v0_MediaKey_MEDIA_KEY_MUTE;
    CHECK(!deck_tile_view(e.deck, &t).on);
    snprintf(u.key_id, sizeof u.key_id, "volume");
    u.has_value_text = false;
    u.has_toggle_state = u.toggle_state = true;
    CHECK(deck_tile_update(e.deck, &u, NULL));
    CHECK(deck_tile_view(e.deck, &t).on);
    teardown(&e);
}

static void test_calendar(void) {
    deck_calendar_day_t d;
    CHECK(deck_calendar_parse("month:2026-12-23/0", &d) && d.year == 2026 && d.month == 12 && d.day == 23 && d.first_wday == 0);
    CHECK(!deck_calendar_parse("10:09", &d) && !deck_calendar_parse("", &d) && !deck_calendar_parse("month:2026-02-29/0", &d));
    CHECK(!deck_calendar_parse("month:2026-12-23/7", &d) && !deck_calendar_parse("month:2026-12-23/0x", &d));
    CHECK(deck_calendar_days(2024, 2) == 29 && deck_calendar_days(2100, 2) == 28 && deck_calendar_days(2026, 12) == 31);
    CHECK(deck_calendar_wday(2026, 12, 23) == 2 && deck_calendar_wday(2024, 2, 29) == 3 && deck_calendar_wday(2027, 1, 1) == 4);
    int32_t y = 2026, m = 12;
    deck_calendar_shift(&y, &m, 1);
    CHECK(y == 2027 && m == 1);
    deck_calendar_shift(&y, &m, -13);
    CHECK(y == 2025 && m == 12);
    char name[8];
    deck_calendar_name("one,two,three", 1, name, sizeof(name));
    CHECK_STR(name, "two");
    deck_calendar_name("one,two,three", 5, name, sizeof(name));
    CHECK_STR(name, "");
}

static void test_key_events(void) {
    env_t e;
    setup(&e, true);
    tap(&e, "k4");
    CHECK_STR(current(&e), "claude");
    tap(&e, "stop");
    CHECK(deck_press(e.deck, "stop", deckpult_v0_PressType_PRESS_TYPE_DOWN));
    CHECK(deck_press(e.deck, "stop", deckpult_v0_PressType_PRESS_TYPE_LONG));
    CHECK(deck_press(e.deck, "stop", deckpult_v0_PressType_PRESS_TYPE_UP));
    const deckpult_v0_PressType want[] = {
        deckpult_v0_PressType_PRESS_TYPE_DOWN, deckpult_v0_PressType_PRESS_TYPE_UP,
        deckpult_v0_PressType_PRESS_TYPE_DOWN, deckpult_v0_PressType_PRESS_TYPE_LONG,
        deckpult_v0_PressType_PRESS_TYPE_UP};
    CHECK(g_key_count == 5);
    for (int i = 0; i < 5 && i < g_key_count; i++) {
        CHECK_STR(g_keys[i].page_id, "claude");
        CHECK_STR(g_keys[i].key_id, "stop");
        CHECK(g_keys[i].press == want[i]);
    }
    CHECK(!deck_press(e.deck, "stop", deckpult_v0_PressType_PRESS_TYPE_UP));  // no press active
    teardown(&e);
}

static void test_hid_tiles_run_on_device(void) {
    env_t e;
    setup(&e, true);
    tap(&e, "k2");
    CHECK(g_hid_count == 1);
    CHECK_STR(g_hid[0].key_id, "k2");
    CHECK(g_hid[0].count == 3);
    CHECK(g_hid[0].kinds[0] == deckpult_v0_HidAction_text_tag);
    CHECK(g_hid[0].kinds[1] == deckpult_v0_HidAction_media_tag);
    CHECK(g_hid[0].kinds[2] == deckpult_v0_HidAction_hotkey_tag);
    CHECK(g_hid[0].delays_count == 3 && g_hid[0].delays[0] == 50 && g_hid[0].delays[1] == 0 &&
          g_hid[0].delays[2] == 1000);
    CHECK(g_key_count == 0);
    tap(&e, "k3");  // widget: host-side
    CHECK(g_key_count == 2);
    CHECK_STR(g_keys[0].key_id, "k3");
    teardown(&e);
}

static void test_hid_toggle(void) {
    env_t e;
    setup(&e, true);
    tap(&e, "k4");
    tap(&e, "mute");
    deck_tile_view_t v = view(&e, "mute");
    CHECK(v.on);
    CHECK_STR(v.label, "Muted");
    CHECK(v.bg_color == 0xFF0000);
    tap(&e, "mute");
    v = view(&e, "mute");
    CHECK(!v.on);
    CHECK_STR(v.label, "Mute");
    CHECK(g_hid_count == 2 && g_hid[0].count == 1 && g_hid[1].count == 2);  // on: Tile, off: ToggleOn
    CHECK(g_hid[1].delays_count == 1 && g_hid[1].delays[0] == 20);
    CHECK(g_key_count == 0);  // no KeyEvent from a HID toggle
    CHECK(g_tile_changes == 2);
    tap(&e, "stop");
    CHECK(g_key_count == 2 && !strcmp(g_keys[0].key_id, "stop"));
    teardown(&e);
}

static void test_host_toggle(void) {
    env_t e;
    setup(&e, true);
    tap(&e, "k4");
    tap(&e, "mic");
    CHECK(g_key_count == 2 && !strcmp(g_keys[0].key_id, "mic"));
    CHECK(!view(&e, "mic").on);
    deckpult_v0_TileUpdate u = tile_update("claude", "mic");
    u.has_toggle_state = true;
    u.toggle_state = true;
    CHECK(deck_tile_update(e.deck, &u, &e.error));
    deck_tile_view_t v = view(&e, "mic");
    CHECK(v.on);
    CHECK_STR(v.label, "Mic on");
    CHECK_STR(v.icon_id, "ic-mic");
    CHECK(v.bg_color == 0x00FF00);
    teardown(&e);
}

static void test_press_not_on_current_page(void) {
    env_t e;
    setup(&e, true);
    CHECK(!deck_press(e.deck, "stop", deckpult_v0_PressType_PRESS_TYPE_DOWN));
    CHECK(!deck_pressing(e.deck));
    CHECK(g_key_count == 0 && g_hid_count == 0);
    teardown(&e);
}

// Device only: UP reaches the tile that got DOWN, even if the host switched the page meanwhile.
static void test_up_after_page_change(void) {
    env_t e;
    setup(&e, true);
    CHECK(active_page(&e, "claude"));
    CHECK(deck_press(e.deck, "stop", deckpult_v0_PressType_PRESS_TYPE_DOWN));
    CHECK(active_page(&e, "main"));
    CHECK(deck_press(e.deck, "stop", deckpult_v0_PressType_PRESS_TYPE_UP));
    CHECK(g_key_count == 2 && !strcmp(g_keys[1].page_id, "claude") &&
          g_keys[1].press == deckpult_v0_PressType_PRESS_TYPE_UP);
    // A folder pressed before the page changed does nothing on release; a cancelled press sends UP.
    CHECK(deck_press(e.deck, "k4", deckpult_v0_PressType_PRESS_TYPE_DOWN));
    CHECK(active_page(&e, "claude"));
    CHECK(active_page(&e, "main"));
    CHECK(deck_press(e.deck, "k4", deckpult_v0_PressType_PRESS_TYPE_UP));
    CHECK_STR(current(&e), "main");
    CHECK(active_page(&e, "claude"));
    CHECK(deck_press(e.deck, "stop", deckpult_v0_PressType_PRESS_TYPE_DOWN));
    deck_press_cancel(e.deck);
    CHECK(!deck_pressing(e.deck) && g_key_count == 4 && g_keys[3].press == deckpult_v0_PressType_PRESS_TYPE_UP);
    teardown(&e);
}

// ---- host updates ---------------------------------------------------------------------------------------------------

static void test_tile_update_absent_and_cleared(void) {
    env_t e;
    setup(&e, true);
    deckpult_v0_TileUpdate u = tile_update("main", "k1");
    u.has_value_text = true;
    strcpy(u.value_text, "73%");
    u.has_progress = true;
    u.progress = 0.73f;
    CHECK(deck_tile_update(e.deck, &u, &e.error));
    deck_tile_view_t v = view(&e, "k1");
    CHECK_STR(v.label, "Spotlight");
    CHECK_STR(v.icon_id, "ic-search");
    CHECK_STR(v.value_text, "73%");
    CHECK(v.progress > 0.72f && v.progress < 0.74f);
    u = tile_update("main", "k1");
    u.has_label = true;
    strcpy(u.label, "CPU");
    CHECK(deck_tile_update(e.deck, &u, &e.error));
    v = view(&e, "k1");
    CHECK_STR(v.label, "CPU");
    CHECK_STR(v.value_text, "73%");
    u = tile_update("main", "k1");
    u.has_label = u.has_value_text = u.has_progress = u.has_bg_color = u.has_icon_id = true;
    u.progress = -1;
    CHECK(deck_tile_update(e.deck, &u, &e.error));
    v = view(&e, "k1");
    CHECK_STR(v.label, "");
    CHECK_STR(v.value_text, "");
    CHECK(v.progress < 0);
    CHECK(v.bg_color == 0);
    CHECK_STR(v.icon_id, "");
    CHECK(g_tile_changes == 3);
    // A tile on another page: checked against that page on flash, no redraw now, shown when the page opens.
    u = tile_update("claude", "stop");
    u.has_value_text = true;
    strcpy(u.value_text, "busy");
    CHECK(deck_tile_update(e.deck, &u, &e.error));
    CHECK(g_tile_changes == 3);
    // ... but the picture of that page is stale: the UI is told which page.
    CHECK(g_other_page_changes == 1);
    CHECK_STR(g_other_page_id, "claude");
    CHECK(active_page(&e, "claude"));
    CHECK_STR(view(&e, "stop").value_text, "busy");
    teardown(&e);
}

static void test_unknown_page_or_tile(void) {
    env_t e;
    setup(&e, true);
    deckpult_v0_TileUpdate u = tile_update("nope", "k1");
    CHECK(!deck_tile_update(e.deck, &u, &e.error) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_PAGE));
    u = tile_update("main", "nope");
    CHECK(!deck_tile_update(e.deck, &u, &e.error) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_TILE));
    u = tile_update("claude", "nope");
    CHECK(!deck_tile_update(e.deck, &u, &e.error) && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_TILE));
    CHECK(!active_page(&e, "nope") && error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_PAGE));
    teardown(&e);
}

static void test_active_page(void) {
    env_t e;
    setup(&e, true);
    CHECK(active_page(&e, "claude"));
    CHECK_STR(current(&e), "claude");
    CHECK(g_page_changes == 1);
    teardown(&e);
}

static void test_settings_merge(void) {
    env_t e;
    setup(&e, true);
    deckpult_v0_SettingsUpdate s = deckpult_v0_SettingsUpdate_init_zero;
    s.has_brightness = true;
    s.brightness = 0;
    s.has_screensaver = true;
    strcpy(s.screensaver, "clock");
    s.has_language = true;
    strcpy(s.language, "uk");
    s.has_light = s.light = true;
    CHECK(!deck_settings(e.deck)->light);  // default: dark
    CHECK(deck_settings_update(e.deck, &s, &e.error));
    s = (deckpult_v0_SettingsUpdate)deckpult_v0_SettingsUpdate_init_zero;
    s.has_brightness = true;
    s.brightness = 80;
    CHECK(deck_settings_update(e.deck, &s, &e.error));
    const deckpult_v0_SettingsUpdate *now = deck_settings(e.deck);
    CHECK(now->brightness == 80);
    CHECK_STR(now->screensaver, "clock");
    CHECK_STR(now->language, "uk");
    CHECK(now->sleep_after_s == 0);  // default: never
    CHECK_STR(now->host_switch_mode, "tile");
    CHECK(g_settings_changes == 2);

    // Unchanged values: no flash write, no redraw.
    uint32_t writes = e.store.writes;
    CHECK(deck_settings_update(e.deck, &s, &e.error));
    CHECK(e.store.writes == writes);
    CHECK(g_settings_changes == 2);
    s.brightness = 250;  // clamped
    CHECK(deck_settings_update(e.deck, &s, &e.error));
    CHECK(deck_settings(e.deck)->brightness == 100);

    // The time of day is not a setting: told, kept in memory only, gone after a reboot.
    CHECK(deck_clock(e.deck) == -1);
    writes = e.store.writes;
    int changes = g_settings_changes;
    deckpult_v0_SettingsUpdate clock = deckpult_v0_SettingsUpdate_init_zero;
    clock.has_clock_s = true;
    clock.clock_s = 86400 + 3600;  // out of range: wraps into the day
    CHECK(deck_settings_update(e.deck, &clock, &e.error));
    CHECK(deck_clock(e.deck) == 3600);
    CHECK(e.store.writes == writes && g_settings_changes == changes);

    // Kept across a reboot.
    deck_destroy(e.deck);
    deck_store_close(&e.store);
    deck_store_open(&e.store, &e.fs);
    e.deck = deck_create(&e.store, &k_round, &k_sinks);
    CHECK(deck_settings(e.deck)->brightness == 100);
    CHECK_STR(deck_settings(e.deck)->language, "uk");
    CHECK(deck_settings(e.deck)->light);
    CHECK(strstr(DECK_STR_PAIRING_TITLE, "Bluetooth") != NULL);

    // The firmware's own texts follow the language, also after the reboot; one it does not have means English.
    char uk[200], de[200];
    snprintf(uk, sizeof(uk), "%s", DECK_STR_UPDATE_TITLE);
    s = (deckpult_v0_SettingsUpdate)deckpult_v0_SettingsUpdate_init_zero;
    s.has_language = true;
    strcpy(s.language, "de");
    CHECK(deck_settings_update(e.deck, &s, &e.error));
    snprintf(de, sizeof(de), "%s", DECK_STR_UPDATE_TITLE);
    strcpy(s.language, "xx");
    CHECK(deck_settings_update(e.deck, &s, &e.error));
    CHECK(strcmp(uk, de) != 0 && strcmp(uk, DECK_STR_UPDATE_TITLE) != 0 && strcmp(de, DECK_STR_UPDATE_TITLE) != 0);
    CHECK_STR(DECK_STR_UPDATE_TITLE, "Updating");
    teardown(&e);
}

// ---- device only ----------------------------------------------------------------------------------------------------

static void test_layout_survives_reboot(void) {
    env_t e;
    setup(&e, true);
    tap(&e, "k4");
    deck_destroy(e.deck);
    deck_store_close(&e.store);
    deck_store_open(&e.store, &e.fs);
    e.deck = deck_create(&e.store, &k_round, &k_sinks);
    CHECK(!deck_is_default_layout(e.deck));
    CHECK_STR(deck_manifest(e.deck)->layout_id, "desk");
    CHECK_STR(current(&e), "main");  // the start page
    CHECK(deck_current_page(e.deck)->tiles_count == 4);
    teardown(&e);
}

static void test_default_layout(void) {
    env_t e;
    setup(&e, false);
    CHECK(deck_is_default_layout(e.deck));
    CHECK_STR(deck_manifest(e.deck)->layout_id, DECK_DEFAULT_LAYOUT_ID);
    CHECK_STR(current(&e), "home");
    tap(&e, "search");  // Cmd/Win + Space: the Phase 1 hardware gate
    CHECK(g_hid_count == 1 && g_hid[0].count == 1 && g_hid[0].kinds[0] == deckpult_v0_HidAction_hotkey_tag);
    CHECK(g_hid[0].first.kind.hotkey.modifiers == 8);
    CHECK(g_hid[0].first.kind.hotkey.keycodes_count == 1 && g_hid[0].first.kind.hotkey.keycodes[0] == 0x2C);
    tap(&e, "play");
    CHECK(g_hid[1].first.which_kind == deckpult_v0_HidAction_media_tag &&
          g_hid[1].first.kind.media == deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE);
    tap(&e, "volume");
    CHECK_STR(current(&e), "volume");
    tap(&e, "mute");
    CHECK(g_hid[2].first.kind.media == deckpult_v0_MediaKey_MEDIA_KEY_MUTE);
    tap(&e, "back");
    CHECK_STR(current(&e), "home");
    // Every default page fits its screen's automatic grid.
    const deck_screen_t screens[] = {{1024, 600, false, DECK_SCREEN_LARGE}, {320, 480, false, DECK_SCREEN_MEDIUM},
                                     {240, 240, true, DECK_SCREEN_SMALL}, {480, 320, false, DECK_SCREEN_MEDIUM}};
    for (unsigned s = 0; s < sizeof(screens) / sizeof(screens[0]); s++) {
        uint32_t cols, rows;
        deck_auto_grid(&screens[s], &cols, &rows);
        for (uint16_t p = 0; p < 2; p++) {
            deckpult_v0_Page page;
            CHECK(deck_default_page(p, &screens[s], &page));
            for (pb_size_t t = 0; t < page.tiles_count; t++) CHECK(page.tiles[t].col < cols && page.tiles[t].row < rows);
            pb_release(deckpult_v0_Page_fields, &page);
        }
    }
    teardown(&e);
}

static void test_envelope_dispatch(void) {
    env_t e;
    setup(&e, false);
    deckpult_v0_Envelope env;
    const char *names[] = {"layout_begin", "layout_page_first", "layout_page_toggles", "layout_commit"};
    for (int i = 0; i < 4; i++) {
        load_fixture(names[i], &env);
        CHECK(deck_handle_host_message(e.deck, &env, &e.error));
        pb_release(deckpult_v0_Envelope_fields, &env);
    }
    CHECK_STR(deck_manifest(e.deck)->layout_id, "desk");
    // The screen goes off and on at the host's word; nothing about it is stored.
    g_settings_changes = 0;
    load_fixture("screen_power_off", &env);
    CHECK(deck_handle_host_message(e.deck, &env, &e.error));
    CHECK_STR(g_screen, "off");
    load_fixture("screen_power_on", &env);
    CHECK(deck_handle_host_message(e.deck, &env, &e.error));
    CHECK_STR(g_screen, "on");
    CHECK(g_settings_changes == 0);
    load_fixture("ping", &env);
    CHECK(!deck_handle_host_message(e.deck, &env, &e.error) &&
          error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE));
    pb_release(deckpult_v0_Envelope_fields, &env);
    teardown(&e);
}

// The host's question (D-071): one answer per message, and it opens by itself on its pages until the user closes it.
static void test_question(void) {
    env_t e;
    setup(&e, true);
    g_answer_count = g_question_changes = 0;
    deckpult_v0_Envelope env;
    load_fixture("question", &env);
    CHECK(deck_handle_host_message(e.deck, &env, &e.error));
    CHECK(g_question_changes == 1);
    const deckpult_v0_Question *q = deck_question(e.deck);
    CHECK(q && q->answers_count == 2 && strcmp(q->id, "q7") == 0);
    CHECK(!deck_question_here(e.deck));  // the current page is "main"
    CHECK(!deck_question_press(e.deck, deckpult_v0_QuestionAction_QUESTION_ACTION_OPEN));
    CHECK(deck_question_press(e.deck, deckpult_v0_QuestionAction_QUESTION_ACTION_SECOND));
    CHECK(deck_question_waiting(e.deck));
    CHECK(!deck_question_press(e.deck, deckpult_v0_QuestionAction_QUESTION_ACTION_FIRST));
    CHECK(g_answer_count == 1 && g_answers[0].action == deckpult_v0_QuestionAction_QUESTION_ACTION_SECOND);
    CHECK_STR(g_answers[0].id, "q7");

    deckpult_v0_ActivePage to = {"claude"};
    CHECK(deck_active_page(e.deck, &to, &e.error));
    CHECK(deck_question_here(e.deck));
    CHECK(deck_question_press(e.deck, deckpult_v0_QuestionAction_QUESTION_ACTION_CLOSE));
    CHECK(!deck_question_here(e.deck) && deck_question(e.deck));
    env.body.question->show = false;
    CHECK(deck_handle_host_message(e.deck, &env, &e.error));
    CHECK(!deck_question_here(e.deck) && !deck_question_waiting(e.deck));  // closed stays closed
    env.body.question->show = true;
    CHECK(deck_handle_host_message(e.deck, &env, &e.error));
    CHECK(deck_question_here(e.deck));

    env.body.question->id[0] = 0;
    CHECK(deck_handle_host_message(e.deck, &env, &e.error));
    CHECK(!deck_question(e.deck) && !deck_question_press(e.deck, deckpult_v0_QuestionAction_QUESTION_ACTION_CLOSE));
    pb_release(deckpult_v0_Envelope_fields, &env);
    teardown(&e);
}

// The layout says how the deck stands: size and automatic grid follow, across a restart too.
static void test_rotation(void) {
    env_t e;
    setup(&e, false);
    deck_destroy(e.deck);
    const deck_screen_t tall = {320, 480, false, DECK_SCREEN_MEDIUM};
    e.deck = deck_create(&e.store, &tall, &k_sinks);
    CHECK(deck_rotation(e.deck) == 0);
    deckpult_v0_LayoutBegin b = begin_msg("desk", 1, 2, "main");
    const uint32_t bad[] = {1, 45, 360, 0xFFFFFFFFu};
    for (int i = 0; i < 4; i++) {
        b.rotation = bad[i];
        CHECK(!deck_layout_begin(e.deck, &b, &e.error));
        CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_BAD_LAYOUT));
    }
    b.rotation = 270;
    CHECK(deck_layout_begin(e.deck, &b, &e.error) && page(&e, 1, 0) && page(&e, 1, 1));
    CHECK(deck_rotation(e.deck) == 0);  // not before the commit
    CHECK(commit(&e, 1));
    for (int boot = 0; boot < 2; boot++) {
        CHECK(deck_rotation(e.deck) == 270);
        CHECK(deck_screen(e.deck)->width == 480 && deck_screen(e.deck)->height == 320);
        uint32_t cols, rows;
        deck_auto_grid(deck_screen(e.deck), &cols, &rows);
        CHECK(cols == 4 && rows == 3);
        deckpult_v0_LayoutState s;
        CHECK(deck_layout_state(e.deck, &s) && s.rotation == 270);
        pb_release(deckpult_v0_LayoutState_fields, &s);
        deck_destroy(e.deck);  // power off and on
        deck_store_close(&e.store);
        deck_store_open(&e.store, &e.fs);
        e.deck = deck_create(&e.store, &tall, &k_sinks);
    }
    b.revision = 2;
    b.rotation = 0;
    CHECK(deck_layout_begin(e.deck, &b, &e.error) && page(&e, 2, 0) && page(&e, 2, 1) && commit(&e, 2));
    CHECK(deck_screen(e.deck)->width == 320 && deck_screen(e.deck)->height == 480);
    teardown(&e);
}

static void test_virtual_encoder(void) {
    env_t e;
    setup(&e, true);
    deckpult_v0_ActivePage ap = deckpult_v0_ActivePage_init_zero;
    snprintf(ap.page_id, sizeof(ap.page_id), "claude");
    CHECK(deck_active_page(e.deck, &ap, &e.error));
    g_enc_count = 0;

    CHECK(deck_encoder(e.deck, "vol", 1, false));
    CHECK(g_enc_count == 1);
    CHECK(strcmp(g_encs[0].encoder_id, "vol") == 0);
    CHECK(g_encs[0].delta == 1 && g_encs[0].layer == 0 && !g_encs[0].pressed);

    CHECK(deck_encoder(e.deck, "vol", 0, true));
    CHECK(g_enc_count == 2);
    CHECK(g_encs[1].delta == 0 && g_encs[1].layer == 1 && g_encs[1].pressed);

    CHECK(deck_encoder(e.deck, "vol", -2, false));
    CHECK(g_enc_count == 3);
    CHECK(g_encs[2].delta == -2 && g_encs[2].layer == 1 && !g_encs[2].pressed);

    // Non-encoder tile is ignored.
    CHECK(!deck_encoder(e.deck, "mute", 1, false));
    teardown(&e);
}

static bool side(env_t *e, const char *key, float progress, int muted, const char *text) {
    deckpult_v0_TileUpdate u = deckpult_v0_TileUpdate_init_zero;
    snprintf(u.page_id, sizeof(u.page_id), "%s", DECK_SIDE_PAGE);
    snprintf(u.key_id, sizeof(u.key_id), "%s", key);
    if (text) {
        u.has_value_text = true;
        snprintf(u.value_text, sizeof(u.value_text), "%s", text);
    } else {
        u.has_progress = true;
        u.progress = progress;
    }
    u.has_toggle_state = true;
    u.toggle_state = muted != 0;
    return deck_tile_update(e->deck, &u, &e->error);
}

static bool weather(env_t *e, const char *key, const char *label, const char *value) {
    deckpult_v0_TileUpdate u = deckpult_v0_TileUpdate_init_zero;
    strcpy(u.page_id, DECK_WEATHER_PAGE);
    strcpy(u.key_id, key);
    u.has_label = u.has_value_text = true;
    strcpy(u.label, label);
    strcpy(u.value_text, value);
    return deck_tile_update(e->deck, &u, &e->error);
}

static void test_panels(void) {
    env_t e;
    setup(&e, true);
    const deck_weather_t *w = deck_weather(e.deck);
    g_weather_changes = 0;
    CHECK(!w->now.value[0]);
    CHECK(weather(&e, "now", "Berlin", "5\xC2\xB0") && weather(&e, "h1", "15", "4") && weather(&e, "h5", "19", "1"));
    CHECK(g_weather_changes == 0);  // not complete yet
    CHECK(weather(&e, "time", "Updated 14:05", "") && g_weather_changes == 1);
    CHECK(strcmp(w->now.label, "Berlin") == 0 && strcmp(w->hours[0].value, "4") == 0 && strcmp(w->hours[4].value, "1") == 0);
    CHECK(!weather(&e, "h0", "", "") && !weather(&e, "h6", "", "") && !weather(&e, "h11", "", "") && !weather(&e, "x", "", ""));

    uint16_t start = deck_current_page_index(e.deck), other = start == 0 ? 1 : 0;
    g_page_changes = 0;
    CHECK(!deck_open_page(e.deck, start) && !deck_open_page(e.deck, deck_manifest(e.deck)->page_count) && g_page_changes == 0);
    CHECK(deck_open_page(e.deck, other) && g_page_changes == 1 && deck_current_page_index(e.deck) == other);
    teardown(&e);
}

static void test_side_strips(void) {
    env_t e;
    setup(&e, true);
    const deck_side_t *s = deck_side(e.deck);
    g_side_changes = 0;
    g_enc_count = 0;
    CHECK(!s->host && s->volume < 0 && s->media == DECK_MEDIA_NONE);
    deck_side_volume(e.deck, 5);  // no computer: nothing to turn
    CHECK(g_enc_count == 0);

    CHECK(side(&e, "volume", 0.5f, true, NULL));
    CHECK(s->host && s->volume == 0.5f && s->muted && g_side_changes == 1);
    CHECK(side(&e, "volume", 0.5f, true, NULL) && g_side_changes == 1);  // the same again: no redraw
    CHECK(side(&e, "media", 0, 0, "playing") && s->media == DECK_MEDIA_PLAYING);
    CHECK(side(&e, "media", 0, 0, "paused") && s->media == DECK_MEDIA_PAUSED);
    CHECK(side(&e, "media", 0, 0, "") && s->media == DECK_MEDIA_NONE);
    CHECK(!side(&e, "other", 0, 0, ""));
    CHECK(error_is(&e, deckpult_v0_ErrorCode_ERROR_CODE_UNKNOWN_TILE));

    deck_side_volume(e.deck, 80);  // clamped here; the computer gets the turn as it was
    CHECK(s->volume == 1 && !s->muted && g_enc_count == 1);
    CHECK(strcmp(g_encs[0].page_id, "@side") == 0 && strcmp(g_encs[0].encoder_id, "volume") == 0);
    CHECK(g_encs[0].delta == 80 && !g_encs[0].pressed);
    deck_side_mute(e.deck);
    CHECK(g_enc_count == 2 && g_encs[1].delta == 0 && g_encs[1].pressed);

    g_key_count = g_hid_count = 0;
    deck_side_lock(e.deck);
    CHECK(g_key_count == 2 && strcmp(g_keys[0].page_id, "@side") == 0 && strcmp(g_keys[0].key_id, "lock") == 0);
    CHECK(g_keys[0].press == deckpult_v0_PressType_PRESS_TYPE_DOWN);
    CHECK(g_keys[1].press == deckpult_v0_PressType_PRESS_TYPE_UP);
    g_key_count = 0;
    deck_side_light(e.deck, true);  // changed here at once, and the computer hears what was chosen
    CHECK(deck_settings(e.deck)->light && g_key_count == 2 && strcmp(g_keys[0].key_id, "light") == 0);
    deck_side_light(e.deck, false);
    CHECK(!deck_settings(e.deck)->light && g_key_count == 4 && strcmp(g_keys[2].key_id, "dark") == 0);
    CHECK(strcmp(g_keys[2].page_id, "@side") == 0);
    deck_side_media(e.deck, deckpult_v0_MediaKey_MEDIA_KEY_NEXT);
    CHECK(g_hid_count == 1 && g_hid[0].first.kind.media == deckpult_v0_MediaKey_MEDIA_KEY_NEXT);
    CHECK(side(&e, "media", 0, true, "playing") && s->media_host);  // the host takes the music keys
    g_key_count = 0;
    deck_side_media(e.deck, deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE);
    deck_side_media(e.deck, deckpult_v0_MediaKey_MEDIA_KEY_NEXT);
    CHECK(g_hid_count == 1 && g_key_count == 4);
    CHECK(strcmp(g_keys[0].key_id, "play") == 0 && strcmp(g_keys[2].key_id, "next") == 0);
    CHECK(strcmp(g_keys[2].page_id, "@side") == 0);

    deckpult_v0_ActivePage ap = deckpult_v0_ActivePage_init_zero;
    snprintf(ap.page_id, sizeof(ap.page_id), "claude");
    CHECK(deck_active_page(e.deck, &ap, &e.error));
    g_page_changes = 0;
    deck_side_home(e.deck);
    CHECK(strcmp(deck_current_page(e.deck)->page_id, "main") == 0 && g_page_changes == 1);
    deck_side_home(e.deck);
    CHECK(g_page_changes == 1);

    CHECK(side(&e, "volume", -1, false, NULL) && s->host && s->volume < 0);  // an output without volume control
    deck_link_lost(e.deck);
    CHECK(!s->host && s->volume < 0);
    teardown(&e);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: deck_core_test <tests/protocol-fixtures/pb>\n");
        return 2;
    }
    g_fixtures_dir = argv[1];
    load_fixture("layout_page_first", &g_page_main);
    load_fixture("layout_page_toggles", &g_page_claude);

    test_upload_activates_on_commit();
    test_missing_page_keeps_layout();
    test_wrong_revision_page();
    test_wrong_revision_commit();
    test_index_out_of_range();
    test_new_begin_discards_staged();
    test_commit_or_page_without_begin();
    test_unknown_start_page();
    test_link_lost_discards_staged();
    test_bad_layouts();
    test_side_strips();
    test_panels();
    test_edited_layout_keeps_page();
    test_folder_back();
    test_media_keys_follow();
    test_calendar();
    test_key_events();
    test_hid_tiles_run_on_device();
    test_hid_toggle();
    test_host_toggle();
    test_press_not_on_current_page();
    test_up_after_page_change();
    test_tile_update_absent_and_cleared();
    test_unknown_page_or_tile();
    test_active_page();
    test_settings_merge();
    test_layout_survives_reboot();
    test_default_layout();
    test_envelope_dispatch();
    test_question();
    test_rotation();
    test_virtual_encoder();

    pb_release(deckpult_v0_Envelope_fields, &g_page_main);
    pb_release(deckpult_v0_Envelope_fields, &g_page_claude);
    return test_summary("deck_core_test");
}
