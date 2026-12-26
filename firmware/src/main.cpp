// DeckPult firmware: boot, display + touch for the board's profile, LVGL, the deck (layout + settings on LittleFS, tile
// grid UI; or the hardware test screen in the *-test envs), HID over USB (S3 boards) and BLE (all boards), serial log,
// and the links to the host app (docs/LINK.md): USB serial on every board, Bluetooth data next to BLE HID, Wi-Fi where
// the board has it.
// HID tiles act on the device (hid/); KeyEvents for the host go out on the best link (link/link_manager.h).
//
// Threads: everything here, LVGL, the deck and the link manager run on the Arduino loop task. TinyUSB and NimBLE call
// back on their own tasks and only post events (hw/links.h); the USB port and Wi-Fi have their own tasks, Bluetooth data
// is decoded on NimBLE's task (hw/device_link.h); they hand over received envelopes through queues, which loop() takes.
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
#include "hw/device_link.h"
#include "hw/hw.h"
#include "hw/links.h"
#include "hw/log.h"
#include "link/link_manager.h"
#include "perf/perf.h"
#include "proto/deckpult.pb.h"
#include "ui/computers.h"
#include "ui/deck_ui.h"
#include "ui/link_ui.h"
#include "update/fw_keys.h"
#include "update/fw_slot.h"
#include "version.h"
#include <Preferences.h>
#include <esp_mac.h>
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
fw_health_t health;     // what started without an error; decides whether an updated firmware is kept
uint8_t backlight_want; // last brightness the UI asked for (0 = asleep)

deck_fs_t deck_fs;
deck_fs_posix_t deck_fs_state;
deck_store_t deck_store;
deck_t *the_deck;
hid_engine_t hid_engine;  // queue of HID reports, ~2 KB

uint32_t tick_ms() { return millis(); }

// Through deck_log: on the ES3C35P and the ESP32-C3 the log shares the USB port with frames (hw/usb_link.cpp).
void log_lvgl(lv_log_level_t, const char *message) {
    size_t n = strlen(message);
    deck_log("%.*s", (int)(n && message[n - 1] == '\n' ? n - 1 : n), message);
}

#if !DECKPULT_TEST_SCREEN
link_manager_t link_mgr;

// ---- Link manager io (loop task) ---------------------------------------------------------------------------------------
bool io_send(void *, link_id_t link, const uint8_t *data, size_t len) {
    switch (link) {
        case LINK_USB: return usb_link_send(data, len);
#if DECKPULT_BLE
        case LINK_BLE:
        case LINK_BLE_2:
        case LINK_BLE_3: return ble_link_send(link - LINK_BLE, data, len);
#endif
#if DECKPULT_WIFI_LINK
        case LINK_WIFI: return wifi_link_send(data, len);
#endif
        default: return false;
    }
}

bool io_send_owned(void *, link_id_t link, uint8_t *data, size_t len) {
    switch (link) {
        case LINK_USB: return usb_link_send_owned(data, len);
#if DECKPULT_BLE
        case LINK_BLE:
        case LINK_BLE_2:
        case LINK_BLE_3: return ble_link_send_owned(link - LINK_BLE, data, len);
#endif
#if DECKPULT_WIFI_LINK
        case LINK_WIFI: return wifi_link_send_owned(data, len);
#endif
        default: free(data); return false;
    }
}

bool io_deck_state(void *, bool due_only, deckpult_v0_LayoutState *out) {
    if (due_only && !deck_take_state_due(the_deck)) return false;
    return deck_layout_state(the_deck, out);
}

bool io_deck_read_page(void *, const deckpult_v0_LayoutPageRequest *req, size_t headroom, uint8_t **buf, size_t *len,
                       deckpult_v0_Error *error) {
    return deck_read_page(the_deck, req, headroom, buf, len, error);
}

bool io_deck_read_icon(void *, const deckpult_v0_IconRequest *req, uint8_t *out, size_t max, size_t *n,
                       uint32_t *total, deckpult_v0_Error *error) {
    return deck_read_icon(the_deck, req, out, max, n, total, error);
}

void io_drop(void *, link_id_t link) {
#if DECKPULT_WIFI_LINK
    if (link == LINK_WIFI) wifi_link_drop();
#endif
    (void)link;
}

bool io_deck_message(void *, const deckpult_v0_Envelope *msg, deckpult_v0_Error *error) {
    return deck_handle_host_message(the_deck, msg, error);
}

void io_deck_link_lost(void *) { deck_link_lost(the_deck); }

bool io_wifi_config(void *, const deckpult_v0_WifiConfig *config, deckpult_v0_Error *error) {
#if DECKPULT_WIFI_LINK
    return wifi_link_config(config, error);
#else
    (void)config;
    error->code = deckpult_v0_ErrorCode_ERROR_CODE_UNEXPECTED_MESSAGE;
    snprintf(error->message, sizeof(error->message), "this board has no Wi-Fi");
    return false;
#endif
}

fw_update_t fw_update;

void io_firmware(void *, const deckpult_v0_Envelope *msg, bool allowed, deckpult_v0_FirmwareStatus *answer) {
    fw_update_message(&fw_update, msg, allowed, answer);
    if (fw_update.restart) link_ui_update_show(100);
    else if (fw_update.active) link_ui_update_show((int)((uint64_t)fw_update.written * 99 / fw_update.size));
    else link_ui_update_hide();
}

void io_firmware_link_lost(void *) {
    if (fw_update.restart) return;
    fw_update_stop(&fw_update);
    link_ui_update_hide();
}

void io_changed(void *) {
    link_ui_set_usb_data(link_manager_ready(&link_mgr, LINK_USB));
    if (link_manager_best(&link_mgr) < 0) deck_question_drop(the_deck);
    computers_changed();
}

void io_active_changed(void *) { deck_question_drop(the_deck); }

// The chosen computer (D-022), by its host_id.
void save_computer(const char *host_id) {
    Preferences prefs;
    if (!prefs.begin("dp-computer", false) || !prefs.putString("chosen", host_id))
        deck_log("ERROR: the chosen computer could not be stored");
    prefs.end();
}

void links_start() {
    link_device_info_t info = {};
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);  // the same MAC on every link (docs/LINK.md: device_id)
    link_device_id(mac, info.device_id, sizeof(info.device_id));
    snprintf(info.board_id, sizeof(info.board_id), "%s", DECKPULT_BOARD_ID);
    snprintf(info.firmware_version, sizeof(info.firmware_version), "%s", DECKPULT_FIRMWARE_VERSION);
    info.width = DECKPULT_SCREEN_WIDTH;
    info.height = DECKPULT_SCREEN_HEIGHT;
    info.shape = DECKPULT_SCREEN_ROUND ? deckpult_v0_ScreenShape_SCREEN_SHAPE_ROUND : deckpult_v0_ScreenShape_SCREEN_SHAPE_RECT;
    info.capabilities.usb_hid = DECKPULT_USB_HID != 0;
    info.capabilities.ble = DECKPULT_BLE != 0;
    info.capabilities.wifi = DECKPULT_WIFI_LINK != 0;
    info.capabilities.touch_points = DECKPULT_TOUCH_POINTS;
    info.capabilities.psram = DECKPULT_PSRAM != 0;
    info.capabilities.questions = true;
    const link_manager_io_t io = {nullptr,         io_send,          io_drop,       io_deck_message,
                                  io_deck_link_lost, io_wifi_config, io_changed,    io_send_owned,
                                  io_deck_state,   io_deck_read_page, io_deck_read_icon, io_firmware,   io_firmware_link_lost,
                                  io_active_changed};
    const fw_update_io_t slot = fw_slot_io();
    fw_update_init(&fw_update, &slot, DECKPULT_BOARD_ID, DECKPULT_FIRMWARE_VERSION, k_fw_keys, FW_KEY_COUNT);
    info.capabilities.firmware_update = fw_update_possible(&fw_update);
    link_manager_init(&link_mgr, &info, &io);
    char chosen[40] = "";
    Preferences prefs;
    if (prefs.begin("dp-computer", true)) prefs.getString("chosen", chosen, sizeof(chosen));
    prefs.end();
    computers_init(&link_mgr, chosen, save_computer);
    link_manager_up(&link_mgr, LINK_USB, millis());  // listening: the app opens the session (Ping seq 1)
    deck_log("links: device id %s, firmware %s", info.device_id, DECKPULT_FIRMWARE_VERSION);
#if DECKPULT_BLE
    ble_link_start();  // before ble_hid_start() in setup()
#endif
#if DECKPULT_WIFI_LINK
    wifi_link_start();
#endif
}

#if DECKPULT_BLE
// Bluetooth transport up = authenticated and subscribed to TX: the session listens for the host's Ping seq 1.
// `ctx` is the link.
link_id_t ble_link_of(void *ctx) { return (link_id_t)(intptr_t)ctx; }

void ble_transport(void *ctx, bool up) {
    link_id_t link = ble_link_of(ctx);
    deck_log("link %s: %s", link_name(link), up ? "computer subscribed to data; waiting for Ping seq 1" : "data transport gone");
    if (up) link_manager_up(&link_mgr, link, millis());
    else link_manager_down(&link_mgr, link);
}

void ble_envelope(void *ctx, const uint8_t *data, size_t len) {
    link_manager_receive(&link_mgr, ble_link_of(ctx), data, len, millis());
}
#endif

void links_loop() {
    uint32_t now = millis();
    int ev = usb_link_port_event();
    if (ev < 0) {  // the app closed the port: end that session, listen for the next one
        link_manager_down(&link_mgr, LINK_USB);
        link_manager_up(&link_mgr, LINK_USB, now);
    }
    link_rx_t rx;
    for (int i = 0; i < 8 && usb_link_next(&rx); i++) {
        link_manager_receive(&link_mgr, LINK_USB, rx.data, rx.len, now);
        link_rx_free(&rx);
    }
#if DECKPULT_BLE
    for (int slot = 0; slot < LINK_BLE_COUNT; slot++) {
        const link_ble_sink_t ble_sink = {(void *)(intptr_t)(LINK_BLE + slot), ble_transport, ble_envelope};
        ble_link_poll(slot, 8, &ble_sink);
    }
#endif
#if DECKPULT_WIFI_LINK
    wifi_link_event_t we;
    for (int i = 0; i < 8 && wifi_link_next(&we); i++) {
        switch (we.type) {
            case WIFI_LINK_STATUS:
                link_manager_set_wifi_status(&link_mgr, &we.status);
                link_ui_set_wifi(we.status.state);
                break;
            case WIFI_LINK_UP: link_manager_up(&link_mgr, LINK_WIFI, now); break;
            case WIFI_LINK_DOWN: link_manager_down(&link_mgr, LINK_WIFI); break;
            case WIFI_LINK_RX:
                link_manager_receive(&link_mgr, LINK_WIFI, we.rx.data, we.rx.len, now);
                link_rx_free(&we.rx);
                break;
        }
    }
#endif
    link_manager_poll(&link_mgr, now);
    if (fw_update_poll(&fw_update, now)) link_ui_update_hide();
    if (fw_update.restart) {
        lv_refr_now(nullptr);  // "Restarting"
        fw_restart();
    }
}

// ---- Sinks: HID tiles go to hid_link_run (the HID engine copies the actions at once) ----------------------------------
// KeyEvents go to the host on the best link, once; without one the screen says that no computer is connected.
void send_key_event(void *, const deckpult_v0_KeyEvent *e) {
    if (!link_manager_send_key_event(&link_mgr, e)) {
        deck_log("key event %s/%s not sent: no computer connected", e->page_id, e->key_id);
        link_ui_hint_no_computer();
    }
}

void send_encoder_event(void *, const deckpult_v0_EncoderEvent *e) {
    if (!link_manager_send_encoder_event(&link_mgr, e)) {
        deck_log("encoder event %s/%s not sent: no computer connected", e->page_id, e->encoder_id);
        link_ui_hint_no_computer();
    }
}

void send_question_answer(void *, const deckpult_v0_QuestionAnswer *a) {
    if (!link_manager_send_question_answer(&link_mgr, a)) {
        deck_log("question answer %s not sent: no computer connected", a->id);
        link_ui_hint_no_computer();
    }
}

#if DECKPULT_PERF
// Perf builds (DECKPULT_PERF=1, env es3c35p-perf): synthetic touches drive the real tiles, so every sink that could
// reach the computer only counts. Nothing below calls link_send / link_manager_send_*.
void perf_run_hid(void *, const char *, const char *, const deckpult_v0_HidAction *, pb_size_t, const uint32_t *,
                  pb_size_t) {
    perf_count_hid();
}
void perf_key_event(void *, const deckpult_v0_KeyEvent *) { perf_count_key_event(); }
void perf_encoder_event(void *, const deckpult_v0_EncoderEvent *) { perf_count_encoder_event(); }
bool perf_hid_report(void *, hid_link_t, const hid_report_t *) {  // the HID engine's own sink: also a counter
    perf_count_hid();
    return true;
}
#endif

void deck_changed(void *, deck_change_t what, const char *key_id) { deck_ui_changed(what, key_id); }

void ui_backlight(uint8_t percent) {
    backlight_want = percent;
    if (backlight_on) hw::backlight_set(percent);
}

// Mounts LittleFS (formats it if it has never been formatted or cannot be mounted) and opens the deck store. Without a
// file system the deck still runs on the default layout; uploads then fail with an error to the host.
// A firmware on trial changes nothing here before the deck runs: what it cannot read, the firmware before it still can.
void storage_init() {
    if (!LittleFS.begin(!fw_trial_running(), kFsBase, 10, "spiffs")) {
        deck_log("ERROR: LittleFS mount failed (partition \"spiffs\"); layouts and settings will not be kept");
    } else {
        mkdir(kDeckDir, 0775);  // fails harmlessly if it exists
        health.storage = true;
        deck_log("LittleFS: %u of %u bytes used", (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
    }
    fw_trial_feed();
    deck_fs_posix_init(&deck_fs, &deck_fs_state, kDeckDir);
    if (fw_trial_running()) deck_fs_read_only(&deck_fs);
    deck_store_open(&deck_store, &deck_fs);
    if (fw_trial_running() && deck_store_unusable(&deck_store)) {
        deck_log("ERROR: this new firmware cannot use the stored layout");
        health.storage = false;
    }
}

// After the deck was created: from here on also a firmware on trial may store what the user changes.
void storage_writable() {
    if (health.storage) deck_fs_posix_init(&deck_fs, &deck_fs_state, kDeckDir);
}
#endif

}  // namespace

void setup() {
    fw_trial_start();
    links_init();
#if DECKPULT_USB_HID
    bool usb_ok = usb_hid_start();  // first: the data (and on the ES3C35P log) port is part of this USB device
#endif
    // The data port; before the first log line where the log shares it.
    const bool usb_data_ok = usb_link_start(!DECKPULT_TEST_SCREEN);
    deck_log_init();
    deck_log("DeckPult firmware, board %s (%s)", DECKPULT_BOARD_ID, DECKPULT_BOARD_NAME);
    deck_log("screen %dx%d %s, usb_hid %d, LVGL %d.%d.%d%s", DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT,
             DECKPULT_SCREEN_ROUND ? "round" : "rect", DECKPULT_USB_HID, LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
             LVGL_VERSION_PATCH, DECKPULT_TEST_SCREEN ? ", test screen" : "");
#if DECKPULT_USB_HID
    if (!usb_ok) deck_log("ERROR: TinyUSB did not start; USB HID is not available");
#endif
#if DECKPULT_PERF
    const hid_sink_t hid_sink = {nullptr, perf_hid_report};  // PERF: no HID report can leave the device
#else
    const hid_sink_t hid_sink = {nullptr, link_send};
#endif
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
    display_ok = health.display = true;
    fw_trial_feed();
    bool touch_ok = health.touch = hw::touch_init(display) == ESP_OK;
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
    fw_trial_feed();
    const deck_screen_t screen = {config.width, config.height, config.round, config.screen_class};
#if DECKPULT_PERF
    // PERF: the only place the deck gets its sinks. HID, KeyEvent and EncoderEvent are counters, so a synthetic touch
    // can never type or run anything on the computer.
    const deck_sinks_t sinks = {nullptr, perf_run_hid, perf_key_event, deck_changed, perf_encoder_event, nullptr};
#else
    const deck_sinks_t sinks = {nullptr, hid_link_run, send_key_event, deck_changed, send_encoder_event, send_question_answer};
#endif
    the_deck = deck_create(&deck_store, &screen, &sinks);
    if (!the_deck) {
        deck_log("ERROR: out of memory for the deck; nothing will be shown");
        return;
    }
    storage_writable();
    deck_ui_set_presenter(hw::display_presenter());
    deck_ui_build(lv_display_get_screen_active(display), &config, the_deck, ui_backlight);
    backlight_want = (uint8_t)deck_settings(the_deck)->brightness;
    links_start();
#endif
    lv_refr_now(display);
    fw_trial_feed();
    // Without USB and a second slot this firmware could never be updated again.
    health.links = usb_data_ok;
#if !DECKPULT_TEST_SCREEN
    if (!fw_update_possible(&fw_update)) health.links = false;
#endif
    if (!usb_data_ok) deck_log("ERROR: the USB data port did not start");
#if DECKPULT_BLE
    if (ble_hid_start(DECKPULT_APP_NAME) != ESP_OK) {
        deck_log("ERROR: Bluetooth did not start (see above)");
        health.links = false;
    }
#endif
#if DECKPULT_USB_HID
    if (!usb_ok) health.links = false;
#endif
    deck_log("UI ready, touch %s, free memory %u bytes (largest block %u), PSRAM %u of %u",
             touch_ok ? hw::touch_chip_name() : "none", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM));
}

void loop() {
    deck_log_poll();
    fw_trial_poll(health);
    if (!display_ok) {
        delay(100);
        return;
    }
    link_event_t ev;
    while (link_event_next(&ev)) hid_link_event(&ev);
    links_poll();
#if !DECKPULT_TEST_SCREEN
    if (the_deck) links_loop();
#endif
    hid_engine_poll(&hid_engine, millis());
#if DECKPULT_BLE && !DECKPULT_TEST_SCREEN
    if (the_deck) ble_link_pump();  // after the HID engine: key reports go first
#endif
#if DECKPULT_PERF
    perf_poll();
#endif
    uint32_t idle_ms = lv_timer_handler();
    // Internal RAM is what Bluetooth and Wi-Fi need when a computer connects: one line after boot shows how close
    // it came to running out.
    static bool ram_logged;
    if (!ram_logged && millis() > 25000) {
        ram_logged = true;
        deck_log("internal RAM after 25 s: free %u, lowest %u, largest block %u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
    // Backlight stays off until the first frame is on the panel (no flash of uninitialised panel memory).
    static uint32_t backlight_tries, backlight_try_ms;
    if (!backlight_on && hw::display_frame_shown() && (!backlight_tries || millis() - backlight_try_ms > 1000)) {
        bool ok = hw::backlight_set(backlight_want);
        backlight_try_ms = millis();
        backlight_on = ok || ++backlight_tries >= 5;  // then leave it to the next change of brightness
        if (ok) deck_log("backlight on (%u %%)", backlight_want);
    }
    // Not while a finger is down or a page moves: the check takes 11 ms, a touch is read every 8.
    if (backlight_on && lv_display_get_inactive_time(nullptr) > 500) hw::board_poll();
    delay(idle_ms < 2 ? idle_ms : 2);
}
