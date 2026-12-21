// Parallel RGB panel without a controller (Waveshare 7B) through esp_lcd's RGB driver.
//
// Tear-free double buffering: the driver allocates two full frame buffers in PSRAM and LVGL renders straight into
// them (direct mode). When a frame is complete, the flush switches the panel to that buffer and waits until the driver
// reports the previous one free before LVGL may draw again; LVGL copies the changed areas into the other buffer
// itself. When the layout turns the deck, LVGL draws into one more buffer instead and the flush copies the changed
// areas, turned, into the frame buffer that is not on the panel. A bounce buffer in internal RAM feeds the LCD DMA, so PSRAM bandwidth does not limit the pixel clock.
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <initializer_list>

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

constexpr size_t kFrameBytes = DECKPULT_SCREEN_WIDTH * DECKPULT_SCREEN_HEIGHT * 2;
void *frame[2];
int front;            // the frame buffer on the panel
void *canvas;         // turned deck: what LVGL draws into (PSRAM, allocated the first time)

// Turned deck: areas changed in this frame and in the one before it, which the buffer in the back does not have yet.
struct Changes {
    static constexpr int kMax = 32;
    lv_area_t area[kMax];
    int count;  // > kMax = too many to list: everything
};
Changes changed_now, changed_before;

bool IRAM_ATTR on_frame_buf_complete(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(frame_done, &woken);
    return woken == pdTRUE;
}

void copy_turned(const lv_area_t &a, int turns, int32_t canvas_width) {
    deck_area_t to = deck_turn_area({a.x1, a.y1, a.x2, a.y2}, DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, turns);
    deck_turn_pixels(static_cast<uint16_t *>(canvas) + a.y1 * canvas_width + a.x1, canvas_width, lv_area_get_width(&a),
                     lv_area_get_height(&a),
                     static_cast<uint16_t *>(frame[!front]) + to.y1 * DECKPULT_SCREEN_WIDTH + to.x1,
                     DECKPULT_SCREEN_WIDTH, turns);
}

// Brings the back buffer up to date with the canvas.
uint8_t *turn_frame(lv_display_t *display) {
    int turns = lv_display_get_rotation(display);
    int32_t w = lv_display_get_horizontal_resolution(display), h = lv_display_get_vertical_resolution(display);
    if (changed_now.count > Changes::kMax || changed_before.count > Changes::kMax) {
        copy_turned({0, 0, w - 1, h - 1}, turns, w);
    } else {
        for (const Changes *c : {&changed_before, &changed_now})
            for (int i = 0; i < c->count; i++) copy_turned(c->area[i], turns, w);
    }
    changed_before = changed_now;
    changed_now.count = 0;
    return static_cast<uint8_t *>(frame[!front]);
}

void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    // Direct mode: `pixels` is a whole buffer and LVGL has already drawn into it. Switch only once per frame.
    bool turned = lv_display_get_rotation(display) != LV_DISPLAY_ROTATION_0;
    if (turned) {
        if (changed_now.count < Changes::kMax) changed_now.area[changed_now.count] = *area;
        if (changed_now.count <= Changes::kMax) changed_now.count++;
    }
    if (lv_display_flush_is_last(display)) {
        if (turned) pixels = turn_frame(display);
        front = pixels == frame[1];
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

// Turned by the host's layout. Without memory for the canvas the deck stays as it was built (the UI reads the size back).
void resolution_cb(lv_event_t *e) {
    lv_display_t *display = static_cast<lv_display_t *>(lv_event_get_target(e));
    if (lv_display_get_rotation(display) == LV_DISPLAY_ROTATION_0) {  // first frame into the buffer not on the panel
        lv_display_set_buffers(display, frame[!front], frame[front], kFrameBytes, LV_DISPLAY_RENDER_MODE_DIRECT);
        return;
    }
    if (!canvas) canvas = heap_caps_aligned_alloc(64, kFrameBytes, MALLOC_CAP_SPIRAM);
    if (!canvas) {
        deck_log("display: no PSRAM to turn the picture");
        lv_display_set_rotation(display, LV_DISPLAY_ROTATION_0);
        return;
    }
    changed_now.count = 0;
    changed_before.count = Changes::kMax + 1;  // neither frame buffer has anything of the turned picture yet
    lv_display_set_buffers(display, canvas, nullptr, kFrameBytes, LV_DISPLAY_RENDER_MODE_DIRECT);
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

    HW_TRY(esp_lcd_rgb_panel_get_frame_buffer(panel, 2, &frame[0], &frame[1]), "display: get frame buffers");
    lv_display_t *display = lv_display_create(DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);  // parallel bus: no byte order to swap
    lv_display_set_buffers(display, frame[0], frame[1], kFrameBytes, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_add_event_cb(display, resolution_cb, LV_EVENT_RESOLUTION_CHANGED, nullptr);
    lv_display_set_flush_cb(display, flush_cb);

    deck_log("display: RGB %dx%d, pixel clock %lu Hz, 2 frame buffers in PSRAM, %ld-line bounce buffer",
             DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, (unsigned long)board::kRgbPclkHz, (long)bounce_lines());
    *out = display;
    return ESP_OK;
}

bool display_frame_shown() { return frame_shown; }

const deck_presenter_ops_t *display_presenter() { return nullptr; }

}  // namespace hw
