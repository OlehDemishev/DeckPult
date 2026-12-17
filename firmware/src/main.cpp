// DeckPult firmware: boot, display + touch for the board's profile, LVGL, placeholder UI (or the hardware test screen
// in the *-test envs), serial log.
//
// Nothing here reboots on a hardware error: a failed step is logged with what exactly failed, and the firmware keeps
// running with what works (no touch -> display only; no display -> log only).
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <lvgl.h>

#include "deckpult_board.h"  // generated from boards/<id>.json by scripts/board_profile.py
#include "hw/hw.h"
#include "hw/log.h"
#include "proto/deckpult.pb.h"
#include "ui/deck_ui.h"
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

constexpr uint8_t kBrightness = 100;  // until settings storage exists

bool display_ok;
bool backlight_on;

uint32_t tick_ms() { return millis(); }

void log_lvgl(lv_log_level_t, const char *message) { Serial.print(message); }

}  // namespace

void setup() {
    deck_log_init();
    deck_log("DeckPult firmware, board %s (%s)", DECKPULT_BOARD_ID, DECKPULT_BOARD_NAME);
    deck_log("screen %dx%d %s, usb_hid %d, LVGL %d.%d.%d%s", DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT,
             DECKPULT_SCREEN_ROUND ? "round" : "rect", DECKPULT_USB_HID, LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
             LVGL_VERSION_PATCH, DECKPULT_TEST_SCREEN ? ", test screen" : "");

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
    deck_test_screen_build(lv_display_get_screen_active(display), &config, touch_ok);
#else
    deck_ui_build(lv_display_get_screen_active(display), &config);
#endif
    lv_refr_now(display);
    deck_log("UI ready, touch %s, free heap %u bytes (internal %u)", touch_ok ? hw::touch_chip_name() : "none",
             (unsigned)ESP.getFreeHeap(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

void loop() {
    deck_log_poll();
    if (!display_ok) {
        delay(100);
        return;
    }
    uint32_t idle_ms = lv_timer_handler();
    // Backlight stays off until the first frame is on the panel (no flash of uninitialised panel memory).
    if (!backlight_on && hw::display_frame_shown()) {
        hw::backlight_set(kBrightness);
        backlight_on = true;
        deck_log("backlight on (%u %%)", kBrightness);
    }
    delay(idle_ms < 5 ? idle_ms : 5);
}
