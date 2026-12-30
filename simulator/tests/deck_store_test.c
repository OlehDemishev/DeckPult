// Layout store (firmware/src/deck/deck_store.c): power loss at every flash step of an upload and of a settings save,
// then a reboot; corrupt and leftover files. Usage: deck_store_test <tests/protocol-fixtures/pb>
#include "deck/deck_core.h"

#include "test_util.h"

static deckpult_v0_Envelope g_page_main, g_page_claude;
static const deck_screen_t k_screen = {320, 480, false, DECK_SCREEN_MEDIUM};
static const deck_sinks_t k_no_sinks = {0};

typedef struct {
    char dir[256];
    deck_fs_posix_t posix;
    deck_fs_t fs;
} flash_t;

static void flash_init(flash_t *f) {
    make_temp_dir(f->dir, sizeof(f->dir));
    deck_fs_posix_init(&f->fs, &f->posix, f->dir);
}

static void path_in(const flash_t *f, const char *name, char *out, size_t size) {
    snprintf(out, size, "%s/%s", f->dir, name);
}

// Uploads the fixture layout as `layout_id` (pages main + claude) through the deck core. Returns true if committed.
static bool upload(deck_t *deck, const char *layout_id, uint32_t revision) {
    deckpult_v0_Error error;
    deckpult_v0_LayoutBegin b = deckpult_v0_LayoutBegin_init_zero;
    snprintf(b.layout_id, sizeof(b.layout_id), "%s", layout_id);
    b.revision = revision;
    b.page_count = 2;
    deckpult_v0_LayoutPage p0 = g_page_main.body.layout_page, p1 = g_page_claude.body.layout_page;
    p0.revision = p1.revision = revision;
    deckpult_v0_LayoutCommit c = {revision};
    return deck_layout_begin(deck, &b, &error) && deck_layout_page(deck, &p0, &error) &&
           deck_layout_page(deck, &p1, &error) && deck_layout_commit(deck, &c, &error);
}

// What a reboot finds: the layout id in use ("default" if none) and every page loadable.
static void reboot_and_check(const flash_t *f, char *layout_id, size_t size) {
    deck_store_t store;
    deck_store_open(&store, &f->fs);
    deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
    snprintf(layout_id, size, "%s", deck_manifest(deck)->layout_id);
    for (uint16_t i = 0; i < store.manifest.page_count; i++) {
        deckpult_v0_Page page;
        CHECK(deck_store_load_page(&store, i, &page));
        pb_release(deckpult_v0_Page_fields, &page);
    }
    deck_destroy(deck);
    deck_store_close(&store);
}

static void test_power_loss_during_upload(void) {
    int total_steps = -1;
    for (int fail_at = 1; fail_at < 100; fail_at++) {
        flash_t f;
        flash_init(&f);
        g_quiet_log = true;
        {  // layout "old" is on flash
            deck_store_t store;
            deck_store_open(&store, &f.fs);
            deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
            CHECK(upload(deck, "old", 1));
            deck_destroy(deck);
            deck_store_close(&store);
        }
        // Upload "new" and lose power at step fail_at.
        deck_fs_t fs;
        fault_fs_t fault;
        fault_fs_init(&fs, &fault, &f.fs, fail_at);
        deck_store_t store;
        deck_store_open(&store, &fs);
        deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
        bool committed = upload(deck, "new", 2);
        deck_destroy(deck);
        deck_store_close(&store);

        char layout_id[40], files[256], want[64];
        reboot_and_check(&f, layout_id, sizeof(layout_id));
        g_quiet_log = false;
        // Before the manifest rename the old layout is active, from it on the new one; never anything else.
        if (strcmp(layout_id, "old") != 0 && strcmp(layout_id, "new") != 0) {
            printf("FAIL power loss at step %d: layout after reboot is '%s'\n", fail_at, layout_id);
            g_failures++;
        }
        if (committed) CHECK_STR(layout_id, "new");
        // The reboot removed every leftover: one manifest and one generation directory.
        list_dir(f.dir, files, sizeof(files));
        snprintf(want, sizeof(want), "l%d/,layout", strcmp(layout_id, "new") == 0 ? 2 : 1);
        if (strcmp(files, want) != 0) {
            printf("FAIL power loss at step %d: flash holds %s, expected %s\n", fail_at, files, want);
            g_failures++;
        }
        rm_tree(f.dir);
        if (!fault.failed) {  // the upload finished without reaching step fail_at: every step has been tried
            total_steps = fail_at - 1;
            break;
        }
    }
    printf("upload: power loss tested at each of its %d flash steps\n", total_steps);
    CHECK(total_steps >= 6);
}

static void test_power_loss_during_settings_save(void) {
    int total_steps = -1;
    for (int fail_at = 1; fail_at < 20; fail_at++) {
        flash_t f;
        flash_init(&f);
        deck_store_t store;
        deckpult_v0_SettingsUpdate s;
        deck_default_settings(&s);
        s.brightness = 40;
        deck_store_open(&store, &f.fs);
        CHECK(deck_store_save_settings(&store, &s));
        deck_store_close(&store);

        deck_fs_t fs;
        fault_fs_t fault;
        fault_fs_init(&fs, &fault, &f.fs, fail_at);
        deck_store_open(&store, &fs);
        s.brightness = 70;
        bool saved = deck_store_save_settings(&store, &s);
        deck_store_close(&store);

        g_quiet_log = true;
        deck_store_open(&store, &f.fs);  // reboot
        g_quiet_log = false;
        deckpult_v0_SettingsUpdate loaded;
        CHECK(deck_store_load_settings(&store, &loaded));
        CHECK(loaded.brightness == 40 || loaded.brightness == 70);
        if (saved) CHECK(loaded.brightness == 70);
        deck_store_close(&store);
        char files[128];
        list_dir(f.dir, files, sizeof(files));
        CHECK_STR(files, "settings");
        rm_tree(f.dir);
        if (!fault.failed) {
            total_steps = fail_at - 1;
            break;
        }
    }
    printf("settings: power loss tested at each of its %d flash steps\n", total_steps);
    CHECK(total_steps == 4);  // boot: remove two temp files; save: write settings.tmp, rename
}

// A flash write that fails while the device keeps running (flash full, worn out): the old layout stays.
static void test_write_failure_without_reboot(void) {
    for (int fail_at = 1; fail_at < 20; fail_at++) {
        flash_t f;
        flash_init(&f);
        deck_store_t store;
        deck_store_open(&store, &f.fs);
        deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
        g_quiet_log = true;
        CHECK(upload(deck, "old", 1));
        deck_destroy(deck);
        deck_store_close(&store);

        deck_fs_t fs;
        fault_fs_t fault;
        fault_fs_init(&fs, &fault, &f.fs, 0);
        deck_store_open(&store, &fs);
        deck = deck_create(&store, &k_screen, &k_no_sinks);
        fault.fail_at = fault.steps + fail_at;
        fault.once = true;
        bool committed = upload(deck, "new", 2);
        g_quiet_log = false;
        CHECK_STR(deck_manifest(deck)->layout_id, committed ? "new" : "old");
        CHECK(deck_current_page(deck)->tiles_count == 4);  // the page in use is intact either way
        deck_destroy(deck);
        deck_store_close(&store);
        rm_tree(f.dir);
        if (!fault.failed) break;
    }
}

static void corrupt_byte(const flash_t *f, const char *name, long offset) {
    char path[512];
    size_t len = 0;
    path_in(f, name, path, sizeof(path));
    uint8_t *buf = read_bytes(path, &len);
    CHECK(buf && len > 0);
    if (!buf) return;
    buf[(size_t)(offset < 0 ? (long)len + offset : offset) % len] ^= 0x5A;
    write_bytes(path, buf, len);
    free(buf);
}

static void truncate_file(const flash_t *f, const char *name, size_t keep) {
    char path[512];
    size_t len = 0;
    path_in(f, name, path, sizeof(path));
    uint8_t *buf = read_bytes(path, &len);
    write_bytes(path, buf, keep < len ? keep : len);
    free(buf);
}

static void with_old_layout(flash_t *f) {
    flash_init(f);
    deck_store_t store;
    deck_store_open(&store, &f->fs);
    deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
    CHECK(upload(deck, "old", 1));
    deck_destroy(deck);
    deck_store_close(&store);
}

static void test_corrupt_files(void) {
    char layout_id[40], files[256];
    const struct {
        const char *what;
        const char *file;
        long offset;  // byte to flip; LONG_MIN = truncate to 3 bytes
    } cases[] = {
        {"manifest payload", "layout", 6},
        {"manifest CRC", "layout", -1},
        {"page payload", "l1/p1", 10},
        {"page CRC", "l1/p0", -2},
        {"truncated manifest", "layout", -1000},
        {"truncated page", "l1/p0", -1000},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        flash_t f;
        with_old_layout(&f);
        if (cases[i].offset == -1000) {
            truncate_file(&f, cases[i].file, 3);
        } else {
            corrupt_byte(&f, cases[i].file, cases[i].offset);
        }
        printf("corrupt %s (expect a log line):\n", cases[i].what);
        reboot_and_check(&f, layout_id, sizeof(layout_id));
        CHECK_STR(layout_id, DECK_DEFAULT_LAYOUT_ID);
        list_dir(f.dir, files, sizeof(files));
        CHECK_STR(files, "");  // the broken layout was removed: next boot is clean
        rm_tree(f.dir);
    }

    // A page file missing entirely.
    flash_t f;
    with_old_layout(&f);
    char path[512];
    path_in(&f, "l1/p1", path, sizeof(path));
    unlink(path);
    printf("missing page (expect a log line):\n");
    reboot_and_check(&f, layout_id, sizeof(layout_id));
    CHECK_STR(layout_id, DECK_DEFAULT_LAYOUT_ID);
    rm_tree(f.dir);

    // Corrupt settings: defaults, the layout is unaffected.
    with_old_layout(&f);
    deck_store_t store;
    deck_store_open(&store, &f.fs);
    deckpult_v0_SettingsUpdate s;
    deck_default_settings(&s);
    s.brightness = 33;
    CHECK(deck_store_save_settings(&store, &s));
    deck_store_close(&store);
    corrupt_byte(&f, "settings", 1);
    printf("corrupt settings (expect a log line):\n");
    deck_store_open(&store, &f.fs);
    deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
    CHECK(deck_settings(deck)->brightness == 100);
    CHECK_STR(deck_manifest(deck)->layout_id, "old");
    deck_destroy(deck);
    deck_store_close(&store);

    // Settings with a valid CRC whose payload does not decode.
    uint8_t garbage[] = {0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
    uint32_t crc = 0xFFFFFFFFu;
    for (int i = 0; i < 4; i++) {
        crc ^= garbage[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    crc = ~crc;
    for (int i = 0; i < 4; i++) garbage[4 + i] = (uint8_t)(crc >> (8 * i));
    path_in(&f, "settings", path, sizeof(path));
    write_bytes(path, garbage, sizeof(garbage));
    printf("undecodable settings (expect a log line):\n");
    deck_store_open(&store, &f.fs);
    CHECK(!deck_store_load_settings(&store, &s));
    deck_store_close(&store);
    rm_tree(f.dir);
}

static void test_leftovers_removed(void) {
    flash_t f;
    with_old_layout(&f);
    char path[512], files[256];
    path_in(&f, "l7", path, sizeof(path));
    mkdir(path, 0755);
    path_in(&f, "l7/p0", path, sizeof(path));
    write_bytes(path, "x", 1);
    path_in(&f, "layout.tmp", path, sizeof(path));
    write_bytes(path, "half", 4);
    path_in(&f, "settings.tmp", path, sizeof(path));
    write_bytes(path, "half", 4);
    deck_store_t store;
    deck_store_open(&store, &f.fs);
    CHECK_STR(store.manifest.layout_id, "old");
    deck_store_close(&store);
    list_dir(f.dir, files, sizeof(files));
    CHECK_STR(files, "l1/,layout");
    rm_tree(f.dir);
}

// A firmware on trial opens the store read-only: what it cannot use stays for the firmware before it.
static void test_read_only(void) {
    char files[256], before[256];
    for (int broken = 0; broken < 3; broken++) {
        flash_t f;
        with_old_layout(&f);
        if (broken == 1) corrupt_byte(&f, "layout", 6);
        if (broken == 2) corrupt_byte(&f, "l1/p1", 10);
        list_dir(f.dir, before, sizeof(before));
        deck_fs_t fs = f.fs;
        deck_fs_read_only(&fs);
        deck_store_t store;
        deck_store_open(&store, &fs);
        CHECK(deck_store_unusable(&store) == (broken != 0));
        deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
        CHECK_STR(deck_manifest(deck)->layout_id, broken ? DECK_DEFAULT_LAYOUT_ID : "old");
        CHECK(!upload(deck, "new", 2));
        deck_destroy(deck);
        deck_store_close(&store);
        list_dir(f.dir, files, sizeof(files));
        CHECK_STR(files, before);
        rm_tree(f.dir);
    }
    flash_t f;
    flash_init(&f);
    deck_fs_t fs = f.fs;
    deck_fs_read_only(&fs);
    deck_store_t store;
    deck_store_open(&store, &fs);
    CHECK(!deck_store_unusable(&store));  // a deck without a layout is not broken
    deck_store_close(&store);
    rm_tree(f.dir);
}

static void test_wallpaper_and_transition_persist(void) {
    flash_t f;
    flash_init(&f);
    {
        deck_store_t store;
        deck_store_open(&store, &f.fs);
        deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
        deckpult_v0_Error error;
        deckpult_v0_LayoutBegin b = deckpult_v0_LayoutBegin_init_zero;
        snprintf(b.layout_id, sizeof(b.layout_id), "wp-test");
        b.revision = 3;
        b.page_count = 2;
        b.rotation = 90;
        snprintf(b.wallpaper, sizeof(b.wallpaper), "wp:cyber_rings");
        b.transition = deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM;
        deckpult_v0_LayoutPage p0 = g_page_main.body.layout_page, p1 = g_page_claude.body.layout_page;
        p0.revision = p1.revision = 3;
        deckpult_v0_LayoutCommit c = {3};
        CHECK(deck_layout_begin(deck, &b, &error));
        CHECK(deck_layout_page(deck, &p0, &error));
        CHECK(deck_layout_page(deck, &p1, &error));
        CHECK(deck_layout_commit(deck, &c, &error));
        CHECK_STR(deck_wallpaper(deck), "wp:cyber_rings");
        CHECK(deck_transition(deck) == deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM);
        deck_destroy(deck);
        deck_store_close(&store);
    }
    // Reboot and verify wallpaper + transition survived flash persistence and appear in LayoutState.
    {
        deck_store_t store;
        deck_store_open(&store, &f.fs);
        deck_t *deck = deck_create(&store, &k_screen, &k_no_sinks);
        deckpult_v0_LayoutState st;
        deck_layout_state(deck, &st);
        CHECK_STR(st.layout_id, "wp-test");
        CHECK(st.rotation == 90);
        CHECK_STR(st.wallpaper, "wp:cyber_rings");
        CHECK(st.transition == deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM);
        CHECK_STR(deck_wallpaper(deck), "wp:cyber_rings");
        CHECK(deck_transition(deck) == deckpult_v0_PageTransition_PAGE_TRANSITION_ZOOM);
        deck_destroy(deck);
        deck_store_close(&store);
    }
    rm_tree(f.dir);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: deck_store_test <tests/protocol-fixtures/pb>\n");
        return 2;
    }
    g_fixtures_dir = argv[1];
    load_fixture("layout_page_first", &g_page_main);
    load_fixture("layout_page_toggles", &g_page_claude);

    test_power_loss_during_upload();
    test_power_loss_during_settings_save();
    test_write_failure_without_reboot();
    test_corrupt_files();
    test_leftovers_removed();
    test_read_only();
    test_wallpaper_and_transition_persist();

    pb_release(deckpult_v0_Envelope_fields, &g_page_main);
    pb_release(deckpult_v0_Envelope_fields, &g_page_claude);
    return test_summary("deck_store_test");
}
