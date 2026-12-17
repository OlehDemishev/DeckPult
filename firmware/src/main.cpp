// DeckPult firmware, Phase 0: boot, LVGL, placeholder grid, serial log.
//
// There is NO display or touch driver yet. Golden rule 2 forbids guessing pins or panel init sequences, and the
// real drivers (RGB / QSPI / SPI via esp_lcd) are Phase 1 work behind a hardware gate. Until then LVGL renders into a
// small partial buffer whose flush callback discards the pixels: the UI is built and rendered, nothing is shown.
#include <Arduino.h>
#include <lvgl.h>

#include "deckpult_board.h"  // generated from boards/<id>.json by scripts/board_profile.py
#include "proto/deckpult.pb.h"
#include "ui/deck_ui.h"

#ifndef PB_ENABLE_MALLOC
#error "nanopb must be built with PB_ENABLE_MALLOC (pages, tiles and icon data are FT_POINTER)"
#endif

namespace {

// Partial render buffer: a few lines of RGB565. Kept small on purpose so the same code fits the ESP32-C3 (no PSRAM).
constexpr int32_t kBufferLines = 10;
alignas(LV_DRAW_BUF_ALIGN) uint8_t draw_buffer[DECKPULT_SCREEN_WIDTH * kBufferLines * 2];

void discard_flush(lv_display_t *display, const lv_area_t *, uint8_t *) {
    // Phase 0: no panel driver (see top of file). Phase 1 sends the area to esp_lcd here.
    lv_display_flush_ready(display);
}

uint32_t tick_ms() { return millis(); }

void log_lvgl(lv_log_level_t, const char *message) { Serial.print(message); }

}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.printf("\nDeckPult firmware, board %s (%s)\n", DECKPULT_BOARD_ID, DECKPULT_BOARD_NAME);
    Serial.printf("screen %dx%d %s, usb_hid %d, LVGL %d.%d.%d\n", DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT,
                  DECKPULT_SCREEN_ROUND ? "round" : "rect", DECKPULT_USB_HID, LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
                  LVGL_VERSION_PATCH);

    lv_init();
    lv_tick_set_cb(tick_ms);
    lv_log_register_print_cb(log_lvgl);

    lv_display_t *display = lv_display_create(DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, nullptr, sizeof(draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, discard_flush);

    const deck_ui_config_t config = {
        .width = DECKPULT_SCREEN_WIDTH,
        .height = DECKPULT_SCREEN_HEIGHT,
        .round = DECKPULT_SCREEN_ROUND != 0,
        .screen_class = DECKPULT_SCREEN_CLASS,
        .usb_hid = DECKPULT_USB_HID != 0,
        .app_name = DECKPULT_APP_NAME,
    };
    deck_ui_build(lv_display_get_screen_active(display), &config);
    lv_refr_now(display);

    Serial.printf("UI ready (rendered without a panel driver), free heap %u bytes\n", (unsigned)ESP.getFreeHeap());
}

void loop() {
    uint32_t idle_ms = lv_timer_handler();
    delay(idle_ms < 5 ? idle_ms : 5);
}
