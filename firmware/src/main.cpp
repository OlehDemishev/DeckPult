// DeckPult firmware: boot, display + touch for the board's profile, LVGL, the deck (layout + settings on LittleFS, tile
// grid UI; or the hardware test screen in the *-test envs), HID over USB (S3 boards) and BLE (all boards), serial log.
// HID tiles act on the device (hid/); KeyEvents for the host are only logged until the host link (Phase 2).
//
// Threads: everything here, LVGL and the deck run on the Arduino loop task. TinyUSB and NimBLE call back on their own
// tasks and only post events (hw/links.h), which loop() takes over.
//
// Nothing here reboots on a hardware error: a failed step is logged with what exactly failed, and the firmware keeps
// running with what works (no touch -> display only; no display -> log only).
#include <Arduino.h>
#include <LittleFS.h>
#include <esp_heap_caps.h>
#include <lvgl.h>
#include <sys/stat.h>

#include "deck/deck_core.h"
#include "deck/deck_fs.h"
#include "deck/deck_store.h"
#include "deckpult_board.h"  // generated from boards/<id>.json by scripts/board_profile.py
#include "hid/hid_engine.h"
#include "hid/hid_link.h"
#include "hw/hw.h"
#include "hw/links.h"
#include "hw/log.h"
#include "proto/deckpult.pb.h"
#include "ui/deck_ui.h"
#include "ui/link_ui.h"
#ifndef DECKPULT_TEST_SCREEN
#define DECKPULT_TEST_SCREEN 0  // 1 in the *-test envs (platformio.ini)
#endif
#if DECKPULT_TEST_SCREEN
#include "ui/test_screen.h"
#endif

#ifndef PB_ENABLE_MALLOC
#error "nanopb must be built with PB_ENABLE_MALLOC (pages, tiles and icon data are FT_POINTER)"
#endif

namespace {

// LittleFS on the data partition (label "spiffs" in the partition tables); the deck keeps its files in kDeckDir.
constexpr const char *kFsBase = "/littlefs";
constexpr const char *kDeckDir = "/littlefs/deck";

bool display_ok;
bool backlight_on;      // stays off until the first frame is on the panel
uint8_t backlight_want; // last brightness the UI asked for (0 = asleep)

deck_fs_t deck_fs;
deck_fs_posix_t deck_fs_state;
deck_store_t deck_store;
deck_t *the_deck;
hid_engine_t hid_engine;  // queue of HID reports, ~2 KB

uint32_t tick_ms() { return millis(); }

void log_lvgl(lv_log_level_t, const char *message) { Serial.print(message); }

#if !DECKPULT_TEST_SCREEN
// ---- Sinks: HID tiles go to hid_link_run (the HID engine copies the actions at once) ----------------------------------
void send_key_event(void *, const deckpult_v0_KeyEvent *e) {
    deck_log("key event: %s/%s press %d (no host link yet)", e->page_id, e->key_id, (int)e->press);
}

void deck_changed(void *, deck_change_t what, const char *key_id) { deck_ui_changed(what, key_id); }

void ui_backlight(uint8_t percent) {
    backlight_want = percent;
    if (backlight_on) hw::backlight_set(percent);
}

// Mounts LittleFS (formats it if it has never been formatted or cannot be mounted) and opens the deck store. Without a
// file system the deck still runs on the default layout; uploads then fail with an error to the host.
void storage_init() {
    if (!LittleFS.begin(true, kFsBase, 10, "spiffs")) {
        deck_log("ERROR: LittleFS mount failed (partition \"spiffs\"); layouts and settings will not be kept");
    } else {
        mkdir(kDeckDir, 0775);  // fails harmlessly if it exists
        deck_log("LittleFS: %u of %u bytes used", (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
    }
    deck_fs_posix_init(&deck_fs, &deck_fs_state, kDeckDir);
    deck_store_open(&deck_store, &deck_fs);
}
#endif

}  // namespace

void setup() {
    links_init();
#if DECKPULT_USB_HID
    bool usb_ok = usb_hid_start();  // first: on the ES3C35P the log port is part of this USB device
#endif
    deck_log_init();
    deck_log("DeckPult firmware, board %s (%s)", DECKPULT_BOARD_ID, DECKPULT_BOARD_NAME);
    deck_log("screen %dx%d %s, usb_hid %d, LVGL %d.%d.%d%s", DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT,
             DECKPULT_SCREEN_ROUND ? "round" : "rect", DECKPULT_USB_HID, LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
             LVGL_VERSION_PATCH, DECKPULT_TEST_SCREEN ? ", test screen" : "");
#if DECKPULT_USB_HID
    if (!usb_ok) deck_log("ERROR: TinyUSB did not start; USB HID is not available");
#endif
    const hid_sink_t hid_sink = {nullptr, link_send};
    hid_engine_init(&hid_engine, &hid_sink);
    hid_link_init(&hid_engine);

    lv_init();
    lv_tick_set_cb(tick_ms);
    lv_log_register_print_cb(log_lvgl);

    if (hw::board_init() != ESP_OK) deck_log("ERROR: board init failed (see above); trying the display anyway");
    lv_display_t *display = nullptr;
    if (hw::display_init(&display) != ESP_OK) {
        deck_log("ERROR: display init failed (see above); nothing will be shown");
        return;
    }
    display_ok = true;
    bool touch_ok = hw::touch_init(display) == ESP_OK;
    if (!touch_ok) deck_log("ERROR: touch (%s) init failed (see above); the display works without touch",
                            hw::touch_chip_name());

    const deck_ui_config_t config = {
        .width = DECKPULT_SCREEN_WIDTH,
        .height = DECKPULT_SCREEN_HEIGHT,
        .round = DECKPULT_SCREEN_ROUND != 0,
        .screen_class = DECKPULT_SCREEN_CLASS,
        .usb_hid = DECKPULT_USB_HID != 0,
        .app_name = DECKPULT_APP_NAME,
    };
#if DECKPULT_TEST_SCREEN
    link_ui_init(&config, nullptr);
    deck_test_screen_build(lv_display_get_screen_active(display), &config, touch_ok, hid_link_send_test_hotkey);
    backlight_want = 100;
#else
    storage_init();
    const deck_screen_t screen = {config.width, config.height, config.round, config.screen_class};
    const deck_sinks_t sinks = {nullptr, hid_link_run, send_key_event, deck_changed};
    the_deck = deck_create(&deck_store, &screen, &sinks);
    if (!the_deck) {
        deck_log("ERROR: out of memory for the deck; nothing will be shown");
        return;
    }
    deck_ui_build(lv_display_get_screen_active(display), &config, the_deck, ui_backlight);
    backlight_want = (uint8_t)deck_settings(the_deck)->brightness;
#endif
    lv_refr_now(display);
#if DECKPULT_BLE
    if (ble_hid_start(DECKPULT_APP_NAME) != ESP_OK) deck_log("ERROR: Bluetooth did not start (see above)");
#endif
    deck_log("UI ready, touch %s, free memory %u bytes, PSRAM %u of %u", touch_ok ? hw::touch_chip_name() : "none",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
}

void loop() {
    deck_log_poll();
    if (!display_ok) {
        delay(100);
        return;
    }
    link_event_t ev;
    while (link_event_next(&ev)) hid_link_event(&ev);
    links_poll();
    hid_engine_poll(&hid_engine, millis());
    uint32_t idle_ms = lv_timer_handler();
    // Backlight stays off until the first frame is on the panel (no flash of uninitialised panel memory).
    if (!backlight_on && hw::display_frame_shown()) {
        hw::backlight_set(backlight_want);
        backlight_on = true;
        deck_log("backlight on (%u %%)", backlight_want);
    }
    delay(idle_ms < 5 ? idle_ms : 5);
}
