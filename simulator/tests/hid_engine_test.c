// HID engine (firmware/src/hid/hid_engine.c): report sequences and timing, stuck-key safety (link lost mid-press,
// cancel, full queue, a link that takes nothing), invalid layout data, US text mapping, link choice.
#include "hid/hid_engine.h"
#include "test_util.h"

// ---- Fake links -----------------------------------------------------------------------------------------------------
// Each report is recorded as "<link> kb <mods> [<keys>] @<ms>" or "<link> cc <usage> @<ms>".

#define MAX_REPORTS 1200
static char g_log[MAX_REPORTS][48];
static int g_n;
static int g_budget[HID_LINK_COUNT];  // reports the link still takes; < 0 = unlimited
static uint32_t g_now;
static bool g_polled;  // the engine was polled at g_now already

static bool fake_send(void *ctx, hid_link_t link, const hid_report_t *r) {
    (void)ctx;
    if (g_budget[link] == 0) return false;
    if (g_budget[link] > 0) g_budget[link]--;
    char *out = g_log[g_n < MAX_REPORTS ? g_n++ : MAX_REPORTS - 1];
    int len = snprintf(out, 48, "%s ", link == HID_LINK_USB ? "usb" : "ble");
    if (r->kind == HID_REPORT_CONSUMER) {
        len += snprintf(out + len, 48 - len, "cc %04x", r->usage);
    } else {
        len += snprintf(out + len, 48 - len, "kb %02x", r->modifiers);
        for (int i = 0; i < 6 && r->keys[i]; i++) len += snprintf(out + len, 48 - len, "%s%02x", i ? "," : " ", r->keys[i]);
    }
    snprintf(out + len, 48 - len, " @%u", (unsigned)g_now);
    return true;
}

static hid_engine_t e;

static void reset(bool usb, bool ble) {
    const hid_sink_t sink = {NULL, fake_send};
    hid_engine_init(&e, &sink);
    hid_engine_set_links(&e, usb, ble);
    g_n = 0;
    g_now = 0;
    g_polled = false;
    g_budget[HID_LINK_USB] = g_budget[HID_LINK_BLE] = -1;
}

// Polls once per millisecond from the next unpolled millisecond up to `ms`.
static void poll_until(uint32_t ms) {
    if (g_polled && g_now < ms) g_now++;
    for (;;) {
        hid_engine_poll(&e, g_now);
        g_polled = true;
        if (g_now >= ms) break;
        g_now++;
    }
}

// Checks the recorded reports against a NULL-terminated list and clears the record.
static void expect_reports(int line, const char *const *want) {
    int i = 0;
    for (; want[i]; i++) {
        g_checks++;
        if (i >= g_n || strcmp(g_log[i], want[i]) != 0) {
            g_failures++;
            printf("FAIL line %d: report %d is \"%s\", expected \"%s\"\n", line, i, i < g_n ? g_log[i] : "(none)", want[i]);
            break;
        }
    }
    g_checks++;
    if (!want[i] && g_n != i) {
        g_failures++;
        printf("FAIL line %d: %d reports, expected %d (next: \"%s\")\n", line, g_n, i, g_log[i]);
    }
    g_n = 0;
}
#define EXPECT_REPORTS(...)                                     \
    do {                                                        \
        const char *const want_[] = {__VA_ARGS__, NULL};        \
        expect_reports(__LINE__, want_);                        \
    } while (0)
#define EXPECT_NO_REPORTS() CHECK(g_n == 0)

static deckpult_v0_HidAction hotkey(uint32_t mods, int n, const uint32_t *keys) {
    deckpult_v0_HidAction a = deckpult_v0_HidAction_init_zero;
    a.which_kind = deckpult_v0_HidAction_hotkey_tag;
    a.kind.hotkey.modifiers = mods;
    a.kind.hotkey.keycodes_count = (pb_size_t)n;
    for (int i = 0; i < n && i < 6; i++) a.kind.hotkey.keycodes[i] = keys[i];
    return a;
}

static deckpult_v0_HidAction text(const char *s) {
    deckpult_v0_HidAction a = deckpult_v0_HidAction_init_zero;
    a.which_kind = deckpult_v0_HidAction_text_tag;
    a.kind.text = (char *)s;
    return a;
}

static deckpult_v0_HidAction media(deckpult_v0_MediaKey key) {
    deckpult_v0_HidAction a = deckpult_v0_HidAction_init_zero;
    a.which_kind = deckpult_v0_HidAction_media_tag;
    a.kind.media = key;
    return a;
}

static hid_run_result_t run1(deckpult_v0_HidAction a) { return hid_engine_run(&e, "t/k", &a, 1, NULL, 0); }

static const uint32_t SPACE[] = {0x2C};

// ---- Sequences ----------------------------------------------------------------------------------------------------

static void test_hotkey_sequence(void) {
    reset(true, false);
    CHECK(run1(hotkey(8, 1, SPACE)) == HID_RUN_QUEUED);
    poll_until(0);
    // Cmd first, then Cmd+Space, Space up, Cmd up.
    EXPECT_REPORTS("usb kb 08 @0", "usb kb 08 2c @0", "usb kb 08 @0", "usb kb 00 @0");
    CHECK(hid_engine_idle(&e));

    const uint32_t f5[] = {0x3E};
    CHECK(run1(hotkey(0, 1, f5)) == HID_RUN_QUEUED);
    poll_until(1);
    EXPECT_REPORTS("usb kb 00 3e @1", "usb kb 00 @1");

    // Modifier usages in keycodes become modifier bits; zeros and repeats are dropped.
    const uint32_t mixed[] = {0xE1, 0, 0x04, 0x04, 0xE3};
    CHECK(run1(hotkey(1, 5, mixed)) == HID_RUN_QUEUED);
    poll_until(2);
    EXPECT_REPORTS("usb kb 0b @2", "usb kb 0b 04 @2", "usb kb 0b @2", "usb kb 00 @2");

    const uint32_t shift_only[] = {0xE1};
    CHECK(run1(hotkey(0, 1, shift_only)) == HID_RUN_QUEUED);
    poll_until(3);
    EXPECT_REPORTS("usb kb 02 @3", "usb kb 00 @3");

    const uint32_t six[] = {0x04, 0x05, 0x06, 0x07, 0x08, 0x09};
    CHECK(run1(hotkey(0, 6, six)) == HID_RUN_QUEUED);
    poll_until(4);
    EXPECT_REPORTS("usb kb 00 04,05,06,07,08,09 @4", "usb kb 00 @4");
}

static void test_media(void) {
    reset(false, true);
    static const struct {
        deckpult_v0_MediaKey key;
        const char *down;
    } keys[] = {
        {deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE, "ble cc 00cd @0"},
        {deckpult_v0_MediaKey_MEDIA_KEY_NEXT, "ble cc 00b5 @0"},
        {deckpult_v0_MediaKey_MEDIA_KEY_PREV, "ble cc 00b6 @0"},
        {deckpult_v0_MediaKey_MEDIA_KEY_VOLUME_UP, "ble cc 00e9 @0"},
        {deckpult_v0_MediaKey_MEDIA_KEY_VOLUME_DOWN, "ble cc 00ea @0"},
        {deckpult_v0_MediaKey_MEDIA_KEY_MUTE, "ble cc 00e2 @0"},
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        CHECK(run1(media(keys[i].key)) == HID_RUN_QUEUED);
        poll_until(0);
        EXPECT_REPORTS(keys[i].down, "ble cc 0000 @0");
    }
}

static void test_delays_and_timing(void) {
    reset(true, false);
    const uint32_t a_key[] = {0x04};
    deckpult_v0_HidAction actions[] = {hotkey(0, 1, a_key), text("b"), media(deckpult_v0_MediaKey_MEDIA_KEY_MUTE)};
    const uint32_t delays[] = {100, 0, 250};
    CHECK(hid_engine_run(&e, "t/k", actions, 3, delays, 3) == HID_RUN_QUEUED);
    poll_until(99);
    EXPECT_REPORTS("usb kb 00 04 @0", "usb kb 00 @0");
    poll_until(100);
    EXPECT_REPORTS("usb kb 00 05 @100", "usb kb 00 @100", "usb cc 00e2 @100", "usb cc 0000 @100");
    // The delay after the last action holds back the next press.
    CHECK(run1(text("c")) == HID_RUN_QUEUED);
    poll_until(349);
    EXPECT_NO_REPORTS();
    poll_until(350);
    EXPECT_REPORTS("usb kb 00 06 @350", "usb kb 00 @350");

    // delays_count shorter or longer than the actions: missing delays are 0, extra ones ignored.
    const uint32_t many[] = {10, 20, 30};
    CHECK(hid_engine_run(&e, "t/k", actions, 1, many, 3) == HID_RUN_QUEUED);
    poll_until(360);
    EXPECT_REPORTS("usb kb 00 04 @351", "usb kb 00 @351");

    // Delays above HID_MAX_DELAY_MS are clamped.
    reset(true, false);
    const uint32_t huge[] = {600000};
    g_quiet_log = true;
    CHECK(hid_engine_run(&e, "t/k", actions, 2, huge, 1) == HID_RUN_QUEUED);
    g_quiet_log = false;
    poll_until(HID_MAX_DELAY_MS - 1);
    EXPECT_REPORTS("usb kb 00 04 @0", "usb kb 00 @0");
    poll_until(HID_MAX_DELAY_MS);
    EXPECT_REPORTS("usb kb 00 05 @10000", "usb kb 00 @10000");
}

// ---- Text ---------------------------------------------------------------------------------------------------------

static void test_us_layout(void) {
    int typeable = 0;
    for (int c = 0x20; c <= 0x7E; c++) {
        uint8_t usage, mods;
        if (hid_us_key((char)c, &usage, &mods)) typeable++;
    }
    CHECK(typeable == 95);  // every printable ASCII character
    static const struct {
        char c;
        uint8_t usage, mods;
    } cases[] = {
        {'a', 0x04, 0}, {'z', 0x1D, 0}, {'A', 0x04, 2}, {'Z', 0x1D, 2}, {'1', 0x1E, 0}, {'0', 0x27, 0},
        {'!', 0x1E, 2}, {')', 0x27, 2}, {' ', 0x2C, 0}, {'\n', 0x28, 0}, {'\t', 0x2B, 0}, {'-', 0x2D, 0},
        {'_', 0x2D, 2}, {'=', 0x2E, 0}, {'+', 0x2E, 2}, {'[', 0x2F, 0}, {'}', 0x30, 2}, {'\\', 0x31, 0},
        {'|', 0x31, 2}, {';', 0x33, 0}, {':', 0x33, 2}, {'\'', 0x34, 0}, {'"', 0x34, 2}, {'`', 0x35, 0},
        {'~', 0x35, 2}, {',', 0x36, 0}, {'<', 0x36, 2}, {'.', 0x37, 0}, {'>', 0x37, 2}, {'/', 0x38, 0},
        {'?', 0x38, 2}, {'@', 0x1F, 2}, {'^', 0x23, 2},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t usage = 0, mods = 0xFF;
        CHECK(hid_us_key(cases[i].c, &usage, &mods));
        if (usage != cases[i].usage || mods != cases[i].mods) {
            g_failures++;
            printf("FAIL '%c': usage 0x%02x mods %u, expected 0x%02x %u\n", cases[i].c, usage, mods, cases[i].usage,
                   cases[i].mods);
        }
    }
    uint8_t usage, mods;
    CHECK(!hid_us_key('\x7F', &usage, &mods));
    CHECK(!hid_us_key('\x01', &usage, &mods));
}

static void test_text(void) {
    reset(true, false);
    CHECK(run1(text("Hi!\n\t")) == HID_RUN_QUEUED);
    poll_until(0);
    EXPECT_REPORTS("usb kb 02 0b @0", "usb kb 00 @0", "usb kb 00 0c @0", "usb kb 00 @0", "usb kb 02 1e @0",
                   "usb kb 00 @0", "usb kb 00 28 @0", "usb kb 00 @0", "usb kb 00 2b @0", "usb kb 00 @0");

    // Repeated letters are separate presses; "\r\n" and a lone "\r" are one Enter each.
    CHECK(run1(text("oo\r\nx\r")) == HID_RUN_QUEUED);
    poll_until(1);
    EXPECT_REPORTS("usb kb 00 12 @1", "usb kb 00 @1", "usb kb 00 12 @1", "usb kb 00 @1", "usb kb 00 28 @1",
                   "usb kb 00 @1", "usb kb 00 1b @1", "usb kb 00 @1", "usb kb 00 28 @1", "usb kb 00 @1");

    // Characters a US layout cannot type are skipped (UTF-8 sequences count as one character each).
    g_quiet_log = true;
    CHECK(run1(text("\xC3\xA4x\xE2\x82\xAC\xF0\x9F\x98\x80y\xFF")) == HID_RUN_QUEUED);  // ä x € 😀 y, a stray byte
    g_quiet_log = false;
    poll_until(2);
    EXPECT_REPORTS("usb kb 00 1b @2", "usb kb 00 @2", "usb kb 00 1c @2", "usb kb 00 @2");

    // Nothing typeable, empty text, no actions: nothing to send (not an error).
    g_quiet_log = true;
    CHECK(run1(text("\xD0\x96")) == HID_RUN_EMPTY);  // Ж
    g_quiet_log = false;
    CHECK(run1(text("")) == HID_RUN_EMPTY);
    CHECK(hid_engine_run(&e, "t/k", NULL, 0, NULL, 0) == HID_RUN_EMPTY);
    deckpult_v0_HidAction null_text = text(NULL);
    CHECK(run1(null_text) == HID_RUN_EMPTY);
    poll_until(3);
    EXPECT_NO_REPORTS();
}

// ---- Invalid layout data ------------------------------------------------------------------------------------------

static void test_invalid(void) {
    reset(true, false);
    g_quiet_log = true;
    deckpult_v0_HidAction seven = hotkey(0, 1, SPACE);
    seven.kind.hotkey.keycodes_count = 7;  // nanopb caps it at 6, but the engine must not trust that
    CHECK(run1(seven) == HID_RUN_INVALID);
    CHECK(run1(hotkey(0x10, 1, SPACE)) == HID_RUN_INVALID);  // unknown modifier bit
    CHECK(run1(hotkey(0x80000000u, 1, SPACE)) == HID_RUN_INVALID);
    const uint32_t bad_keys[] = {0x01, 0x03, 0xDE, 0xDF, 0xE8, 0xFF, 0x100, 0xFFFFFFFFu};
    for (size_t i = 0; i < sizeof(bad_keys) / sizeof(bad_keys[0]); i++)
        CHECK(run1(hotkey(8, 1, &bad_keys[i])) == HID_RUN_INVALID);
    CHECK(run1(hotkey(0, 0, NULL)) == HID_RUN_INVALID);  // no key at all
    const uint32_t zero[] = {0};
    CHECK(run1(hotkey(0, 1, zero)) == HID_RUN_INVALID);
    CHECK(run1(media((deckpult_v0_MediaKey)99)) == HID_RUN_INVALID);
    CHECK(run1(media(deckpult_v0_MediaKey_MEDIA_KEY_UNSPECIFIED)) == HID_RUN_INVALID);
    deckpult_v0_HidAction none = deckpult_v0_HidAction_init_zero;
    none.which_kind = 0;
    CHECK(run1(none) == HID_RUN_INVALID);
    // One invalid action anywhere: the whole press is dropped (no partial Cmd+A without the Delete after it).
    const uint32_t a_key[] = {0x04};
    deckpult_v0_HidAction mixed[] = {hotkey(8, 1, a_key), text("x"), hotkey(0x20, 1, a_key)};
    CHECK(hid_engine_run(&e, "t/k", mixed, 3, NULL, 0) == HID_RUN_INVALID);
    g_quiet_log = false;
    poll_until(10);
    EXPECT_NO_REPORTS();
    CHECK(hid_engine_idle(&e));
    // Valid edges: the first and last key usages and the right-hand modifiers.
    const uint32_t edges[] = {0x04, 0xDD, 0xE7};
    CHECK(run1(hotkey(0, 3, edges)) == HID_RUN_QUEUED);
    poll_until(11);
    EXPECT_REPORTS("usb kb 80 @11", "usb kb 80 04,dd @11", "usb kb 80 @11", "usb kb 00 @11");
}

// ---- Queue --------------------------------------------------------------------------------------------------------

static void test_queue_full(void) {
    reset(true, false);
    char long_text[HID_QUEUE_STEPS / 2 + 2];
    memset(long_text, 'a', sizeof(long_text) - 1);
    long_text[sizeof(long_text) - 1] = 0;  // 129 characters = 258 steps > 256
    g_quiet_log = true;
    CHECK(run1(text(long_text)) == HID_RUN_QUEUE_FULL);
    g_quiet_log = false;
    poll_until(0);
    EXPECT_NO_REPORTS();

    long_text[HID_QUEUE_STEPS / 2] = 0;  // 128 characters fill the queue exactly
    g_budget[HID_LINK_USB] = 0;          // the computer takes nothing for now
    CHECK(run1(text(long_text)) == HID_RUN_QUEUED);
    g_quiet_log = true;
    CHECK(run1(text("b")) == HID_RUN_QUEUE_FULL);  // dropped whole; the queued press is untouched
    g_quiet_log = false;
    g_budget[HID_LINK_USB] = -1;
    poll_until(1);
    CHECK(g_n == HID_QUEUE_STEPS);
    CHECK(strcmp(g_log[g_n - 1], "usb kb 00 @1") == 0);
    g_n = 0;
    CHECK(hid_engine_idle(&e));

    // The ring wraps around: many presses in a row, each complete.
    for (int i = 0; i < 300; i++) {
        CHECK(run1(text("q")) == HID_RUN_QUEUED);
        poll_until(2);
        EXPECT_REPORTS("usb kb 00 14 @2", "usb kb 00 @2");
    }
}

// ---- Links and stuck keys -----------------------------------------------------------------------------------------

static void test_link_choice(void) {
    reset(false, false);
    CHECK(hid_engine_link(&e) == HID_LINK_NONE);
    CHECK(run1(hotkey(8, 1, SPACE)) == HID_RUN_NO_LINK);
    hid_engine_set_links(&e, false, true);
    CHECK(hid_engine_link(&e) == HID_LINK_BLE);
    hid_engine_set_links(&e, true, true);
    CHECK(hid_engine_link(&e) == HID_LINK_USB);  // D-020: USB first
    CHECK(run1(media(deckpult_v0_MediaKey_MEDIA_KEY_MUTE)) == HID_RUN_QUEUED);
    poll_until(0);
    EXPECT_REPORTS("usb cc 00e2 @0", "usb cc 0000 @0");
    hid_engine_set_links(&e, false, true);
    CHECK(hid_engine_link(&e) == HID_LINK_BLE);
    CHECK(run1(media(deckpult_v0_MediaKey_MEDIA_KEY_MUTE)) == HID_RUN_QUEUED);
    poll_until(1);
    EXPECT_REPORTS("ble cc 00e2 @1", "ble cc 0000 @1");
    hid_engine_set_links(&e, false, false);
    CHECK(hid_engine_link(&e) == HID_LINK_NONE);
    CHECK(run1(media(deckpult_v0_MediaKey_MEDIA_KEY_MUTE)) == HID_RUN_NO_LINK);
    // Invalid data is reported as invalid even without a link.
    g_quiet_log = true;
    CHECK(run1(hotkey(0x10, 1, SPACE)) == HID_RUN_INVALID);
    g_quiet_log = false;
}

static void test_link_lost_mid_press(void) {
    // USB goes away with Cmd+Space held; BLE takes over. The rest of the press is dropped (it was for the other
    // computer); when USB comes back it first gets an all-keys-up report.
    reset(true, true);
    g_budget[HID_LINK_USB] = 2;
    CHECK(run1(hotkey(8, 1, SPACE)) == HID_RUN_QUEUED);
    poll_until(0);
    EXPECT_REPORTS("usb kb 08 @0", "usb kb 08 2c @0");
    g_quiet_log = true;
    hid_engine_set_links(&e, false, true);
    g_quiet_log = false;
    CHECK(hid_engine_link(&e) == HID_LINK_BLE);
    poll_until(5);
    EXPECT_NO_REPORTS();  // nothing held on BLE, nothing queued
    CHECK(!hid_engine_idle(&e));  // USB is still owed its release
    g_budget[HID_LINK_USB] = -1;
    hid_engine_set_links(&e, true, true);
    poll_until(6);
    EXPECT_REPORTS("usb kb 00 @6");
    CHECK(hid_engine_idle(&e));

    // BLE held a media key and USB appears: BLE (still connected) gets its release at once.
    reset(false, true);
    g_budget[HID_LINK_BLE] = 1;
    CHECK(run1(media(deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE)) == HID_RUN_QUEUED);
    poll_until(0);
    EXPECT_REPORTS("ble cc 00cd @0");
    g_budget[HID_LINK_BLE] = -1;
    hid_engine_set_links(&e, true, true);
    CHECK(run1(text("a")) == HID_RUN_QUEUED);
    poll_until(1);
    EXPECT_REPORTS("ble cc 0000 @1", "usb kb 00 04 @1", "usb kb 00 @1");

    // The only link drops mid-text and comes back: release first, the dropped text is not resumed.
    reset(false, true);
    g_budget[HID_LINK_BLE] = 3;
    CHECK(run1(text("abc")) == HID_RUN_QUEUED);
    poll_until(0);
    EXPECT_REPORTS("ble kb 00 04 @0", "ble kb 00 @0", "ble kb 00 05 @0");
    g_quiet_log = true;
    hid_engine_set_links(&e, false, false);
    g_quiet_log = false;
    g_budget[HID_LINK_BLE] = -1;
    poll_until(10);
    EXPECT_NO_REPORTS();
    hid_engine_set_links(&e, false, true);
    poll_until(11);
    EXPECT_REPORTS("ble kb 00 @11");
    CHECK(hid_engine_idle(&e));

    // A link lost with nothing held owes nothing.
    reset(true, false);
    CHECK(run1(text("a")) == HID_RUN_QUEUED);
    poll_until(0);
    g_n = 0;
    hid_engine_set_links(&e, false, false);
    hid_engine_set_links(&e, true, false);
    poll_until(1);
    EXPECT_NO_REPORTS();
}

static void test_several_bluetooth_links(void) {
    reset(false, false);
    for (int l = HID_LINK_BLE; l < HID_LINK_COUNT; l++) g_budget[l] = -1;
    hid_engine_set_links(&e, false, 0x6);
    CHECK(hid_engine_link(&e) == HID_LINK_BLE_2);  // the lowest slot
    hid_engine_set_links(&e, false, 0x7);
    CHECK(hid_engine_link(&e) == HID_LINK_BLE_2);  // the one in use stays
    // Another computer is chosen with a key held: the key is released where it was pressed, nothing moves over.
    g_budget[HID_LINK_BLE_2] = 1;
    CHECK(run1(media(deckpult_v0_MediaKey_MEDIA_KEY_PLAY_PAUSE)) == HID_RUN_QUEUED);
    poll_until(0);
    CHECK(g_n == 1);
    g_n = 0;
    g_budget[HID_LINK_BLE_2] = -1;
    hid_engine_allow(&e, false, 0x4);  // the other connections are still there
    CHECK(hid_engine_link(&e) == HID_LINK_BLE_3);
    poll_until(1);
    CHECK(g_n == 1);
    g_n = 0;
    CHECK(hid_engine_idle(&e));
    hid_engine_set_links(&e, true, 0x7);
    CHECK(hid_engine_link(&e) == HID_LINK_BLE_3);  // USB leads to another computer
    hid_engine_allow(&e, false, 0);
    CHECK(hid_engine_link(&e) == HID_LINK_NONE);
    hid_engine_allow(&e, true, 0x7);
    CHECK(hid_engine_link(&e) == HID_LINK_USB);
}

static void test_cancel(void) {
    reset(true, false);
    g_budget[HID_LINK_USB] = 1;
    CHECK(run1(hotkey(8, 1, SPACE)) == HID_RUN_QUEUED);
    poll_until(0);
    EXPECT_REPORTS("usb kb 08 @0");
    hid_engine_cancel(&e);
    g_budget[HID_LINK_USB] = -1;
    poll_until(1);
    EXPECT_REPORTS("usb kb 00 @1");
    CHECK(hid_engine_idle(&e));
    hid_engine_cancel(&e);  // nothing held: nothing sent
    poll_until(2);
    EXPECT_NO_REPORTS();
}

static void test_stall(void) {
    // The computer takes the key down, then nothing (asleep without remote wakeup, or a stuck link).
    reset(true, false);
    g_budget[HID_LINK_USB] = 1;
    CHECK(run1(text("abc")) == HID_RUN_QUEUED);
    g_quiet_log = true;
    poll_until(HID_STALL_MS - 1);
    CHECK(!hid_engine_idle(&e));
    poll_until(HID_STALL_MS + 5);
    g_quiet_log = false;
    EXPECT_REPORTS("usb kb 00 04 @0");
    // The queue is gone; the release stays owed and goes first once the link takes reports again.
    CHECK(run1(text("z")) == HID_RUN_QUEUED);
    g_budget[HID_LINK_USB] = -1;
    poll_until(HID_STALL_MS + 6);
    EXPECT_REPORTS("usb kb 00 @1006", "usb kb 00 1d @1006", "usb kb 00 @1006");
    CHECK(hid_engine_idle(&e));

    // A link that refuses now and then is not a stall.
    reset(true, false);
    CHECK(run1(text("abcdefgh")) == HID_RUN_QUEUED);
    for (uint32_t t = 0; t < 20000 && !hid_engine_idle(&e); t += 600) {
        g_budget[HID_LINK_USB] = 1;
        g_now = t;
        hid_engine_poll(&e, t);
        g_polled = true;
    }
    CHECK(g_n == 16);
    CHECK(hid_engine_idle(&e));
}

int main(void) {
    test_hotkey_sequence();
    test_media();
    test_delays_and_timing();
    test_us_layout();
    test_text();
    test_invalid();
    test_queue_full();
    test_link_choice();
    test_link_lost_mid_press();
    test_several_bluetooth_links();
    test_cancel();
    test_stall();
    return test_summary("hid_engine");
}
