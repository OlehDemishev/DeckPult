// Parallel RGB panel without a controller (Waveshare 7B) through esp_lcd's RGB driver.
//
// Tear-free double buffering: the driver allocates two full frame buffers in PSRAM and LVGL renders straight into
// them (direct mode). When a frame is complete, the flush switches the panel to that buffer and waits until the driver
// reports the previous one free before LVGL may draw again; LVGL copies the changed areas into the other buffer
// itself. A bounce buffer in internal RAM feeds the LCD DMA, so PSRAM bandwidth does not limit the pixel clock.
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "hw.h"
#include "hw_private.h"

namespace hw {
namespace {
namespace board = deckpult::board;

// Bounce buffer: up to 20 lines (what the vendor's LVGL demo uses) and a whole number of them per frame.
constexpr int32_t bounce_lines() {
    int32_t n = 20;
    while (DECKPULT_SCREEN_HEIGHT % n) n--;
    return n;
}

esp_lcd_panel_handle_t panel;
SemaphoreHandle_t frame_done;
volatile bool frame_shown;
bool timeout_logged;

bool IRAM_ATTR on_frame_buf_complete(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(frame_done, &woken);
    return woken == pdTRUE;
}

void flush_cb(lv_display_t *display, const lv_area_t *, uint8_t *pixels) {
    // Direct mode: `pixels` is a whole frame buffer and LVGL has already drawn into it. Switch only once per frame.
    if (lv_display_flush_is_last(display)) {
        esp_lcd_panel_draw_bitmap(panel, 0, 0, DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, pixels);
        // Drop any event from before the switch. Must come after it: an event in between would end the wait early,
        // with the panel still reading the old buffer. At worst this waits one frame longer.
        xSemaphoreTake(frame_done, 0);
        if (xSemaphoreTake(frame_done, pdMS_TO_TICKS(100)) != pdTRUE && !timeout_logged) {
            deck_log("display: no frame-complete event from the RGB driver within 100 ms");
            timeout_logged = true;
        }
        frame_shown = true;
    }
    lv_display_flush_ready(display);
}

}  // namespace

esp_err_t display_init(lv_display_t **out) {
    frame_done = xSemaphoreCreateBinary();
    if (!frame_done) return ESP_ERR_NO_MEM;

    esp_lcd_rgb_panel_config_t cfg = {};
    cfg.clk_src = LCD_CLK_SRC_DEFAULT;
    cfg.timings.pclk_hz = board::kRgbPclkHz;
    cfg.timings.h_res = DECKPULT_SCREEN_WIDTH;
    cfg.timings.v_res = DECKPULT_SCREEN_HEIGHT;
    cfg.timings.hsync_pulse_width = board::kRgbHsyncPulse;
    cfg.timings.hsync_back_porch = board::kRgbHsyncBack;
    cfg.timings.hsync_front_porch = board::kRgbHsyncFront;
    cfg.timings.vsync_pulse_width = board::kRgbVsyncPulse;
    cfg.timings.vsync_back_porch = board::kRgbVsyncBack;
    cfg.timings.vsync_front_porch = board::kRgbVsyncFront;
    cfg.timings.flags.pclk_active_neg = board::kRgbPclkActiveNeg;
    cfg.data_width = 16;
    cfg.bits_per_pixel = 16;
    cfg.num_fbs = 2;
    cfg.bounce_buffer_size_px = DECKPULT_SCREEN_WIDTH * bounce_lines();
    cfg.dma_burst_size = 64;
    cfg.hsync_gpio_num = board::kRgbHsync;
    cfg.vsync_gpio_num = board::kRgbVsync;
    cfg.de_gpio_num = board::kRgbDe;
    cfg.pclk_gpio_num = board::kRgbPclk;
    cfg.disp_gpio_num = -1;
    for (int i = 0; i < 16; i++) cfg.data_gpio_nums[i] = board::kRgbData[i];  // esp_lcd order: B3..B7, G2..G7, R3..R7
    cfg.flags.fb_in_psram = 1;
    HW_TRY(esp_lcd_new_rgb_panel(&cfg, &panel), "display: RGB panel (frame buffers need 2 x 1.2 MB PSRAM)");

    esp_lcd_rgb_panel_event_callbacks_t cbs = {};
    cbs.on_frame_buf_complete = on_frame_buf_complete;
    HW_TRY(esp_lcd_rgb_panel_register_event_callbacks(panel, &cbs, nullptr), "display: RGB frame callback");
    HW_TRY(esp_lcd_panel_init(panel), "display: RGB panel start");

    void *fb0, *fb1;
    HW_TRY(esp_lcd_rgb_panel_get_frame_buffer(panel, 2, &fb0, &fb1), "display: get frame buffers");
    lv_display_t *display = lv_display_create(DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);  // parallel bus: no byte order to swap
    lv_display_set_buffers(display, fb0, fb1, DECKPULT_SCREEN_WIDTH * DECKPULT_SCREEN_HEIGHT * 2,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display, flush_cb);

    deck_log("display: RGB %dx%d, pixel clock %lu Hz, 2 frame buffers in PSRAM, %ld-line bounce buffer",
             DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, (unsigned long)board::kRgbPclkHz, (long)bounce_lines());
    *out = display;
    return ESP_OK;
}

bool display_frame_shown() { return frame_shown; }

}  // namespace hw
