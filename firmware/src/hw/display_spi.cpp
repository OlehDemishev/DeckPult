// SPI and QSPI panels with their own frame memory (GC9A01, ST77922) through esp_lcd.
//
// LVGL renders in partial mode into two small draw buffers in internal DMA-capable RAM (sized so the same code fits
// the ESP32-C3 without PSRAM): while one buffer is sent by DMA, LVGL renders the next. The transfer-done interrupt
// hands the buffer back to LVGL. Panels that expect the high byte first get LV_COLOR_FORMAT_RGB565_SWAPPED, so no
// extra byte-swap pass is needed.
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>

#include "hw.h"
#include "hw_private.h"

#if DECKPULT_LCD_GC9A01
#include "esp_lcd_gc9a01.h"
#elif DECKPULT_LCD_ST77922
#include "esp_lcd_st77922.h"
#if DECKPULT_LCD_INIT_ST77922_ES3C35P
extern "C" const st77922_lcd_init_cmd_t deck_st77922_es3c35p_init[];
extern "C" const uint16_t deck_st77922_es3c35p_init_count;
#endif
#endif

namespace hw {
namespace {
namespace board = deckpult::board;

#if DECKPULT_DISPLAY_BUS_QSPI
constexpr bool kQspi = true;
#else
constexpr bool kQspi = false;
#endif
constexpr spi_host_device_t kHost = SPI2_HOST;
// A tenth of the screen per draw buffer: 2 x 11.5 KB on the 240x240 C3 board, 2 x 30 KB on 320x480.
constexpr int32_t kBufferLines = DECKPULT_SCREEN_HEIGHT / 10;
constexpr size_t kBufferBytes = DECKPULT_SCREEN_WIDTH * kBufferLines * 2;

esp_lcd_panel_handle_t panel;
volatile bool sending_last_area;
volatile bool frame_shown;
bool draw_error_logged;
void *draw_buf[2];
volatile bool sending;  // the DMA reads a draw buffer

bool on_transfer_done(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *ctx) {
    if (sending_last_area) frame_shown = true;
    sending = false;
    lv_display_flush_ready(static_cast<lv_display_t *>(ctx));
    return false;
}

void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    sending_last_area = lv_display_flush_is_last(display);
    deck_area_t on_panel = {area->x1, area->y1, area->x2, area->y2};
    int turns = lv_display_get_rotation(display);
    if (turns) {  // LVGL draws into draw_buf[0] only (see resolution_cb); the turned copy goes out from draw_buf[1]
        int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
        int32_t stride = lv_draw_buf_width_to_stride(w, lv_display_get_color_format(display)) / 2;
        on_panel = deck_turn_area(on_panel, DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, turns);
        deck_turn_pixels(reinterpret_cast<uint16_t *>(pixels), stride, w, h, static_cast<uint16_t *>(draw_buf[1]),
                         turns % 2 ? h : w, turns);
        pixels = static_cast<uint8_t *>(draw_buf[1]);
    }
    sending = true;
    esp_err_t err = esp_lcd_panel_draw_bitmap(panel, on_panel.x1, on_panel.y1, on_panel.x2 + 1, on_panel.y2 + 1, pixels);
    if (err != ESP_OK) {  // no transfer, so no interrupt: release the buffer here
        if (!draw_error_logged) deck_log("display: draw failed: %s", esp_err_to_name(err));
        draw_error_logged = true;
        sending = false;
        lv_display_flush_ready(display);
    }
}

// Partial updates must start and end on the panel's column alignment (ST77922: multiples of 4).
void align_cb(lv_event_t *e) {
    lv_area_t *area = static_cast<lv_area_t *>(lv_event_get_param(e));
    // With a quarter turn the panel's columns are the picture's rows. The screen's width is a multiple of the alignment,
    // so counting from the other side changes nothing.
    static_assert(DECKPULT_SCREEN_WIDTH % board::kLcdXAlign == 0);
    if (lv_display_get_rotation(static_cast<lv_display_t *>(lv_event_get_target(e))) % 2) {
        deck_align_x(&area->y1, &area->y2, board::kLcdXAlign);
    } else {
        deck_align_x(&area->x1, &area->x2, board::kLcdXAlign);
    }
}

// Turned by the host's layout: the second draw buffer becomes the one for turned pixels, so it costs no extra memory
// (there is none to spare on the ESP32-C3).
void resolution_cb(lv_event_t *e) {
    lv_display_t *display = static_cast<lv_display_t *>(lv_event_get_target(e));
    for (int i = 0; sending && i < 100; i++) vTaskDelay(1);  // the last transfer still reads a buffer
    bool turned = lv_display_get_rotation(display) != LV_DISPLAY_ROTATION_0;
    lv_display_set_buffers(display, draw_buf[0], turned ? nullptr : draw_buf[1], kBufferBytes,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
}

esp_err_t panel_create(esp_lcd_panel_io_handle_t *io) {
    spi_bus_config_t bus = {};
    bus.sclk_io_num = board::kLcdSck;
#if DECKPULT_DISPLAY_BUS_QSPI
    bus.data0_io_num = board::kLcdD0;
    bus.data1_io_num = board::kLcdD1;
    bus.data2_io_num = board::kLcdD2;
    bus.data3_io_num = board::kLcdD3;
#else
    bus.mosi_io_num = board::kLcdMosi;
    bus.miso_io_num = -1;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
#endif
    bus.max_transfer_sz = kBufferBytes;
    HW_TRY(spi_bus_initialize(kHost, &bus, SPI_DMA_CH_AUTO), "display: SPI bus init");

    esp_lcd_panel_io_spi_config_t io_cfg = {};
    io_cfg.cs_gpio_num = board::kLcdCs;
    io_cfg.pclk_hz = board::kLcdSpiHz;
    io_cfg.spi_mode = board::kLcdSpiMode;
    io_cfg.trans_queue_depth = 10;
#if DECKPULT_DISPLAY_BUS_QSPI
    io_cfg.dc_gpio_num = -1;
    io_cfg.lcd_cmd_bits = 32;  // QSPI: opcode + command in one 32-bit word (esp_lcd_st77922)
    io_cfg.lcd_param_bits = 8;
    io_cfg.flags.quad_mode = 1;
#else
    io_cfg.dc_gpio_num = board::kLcdDc;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
#endif
    HW_TRY(esp_lcd_new_panel_io_spi(kHost, &io_cfg, io), "display: panel IO");

    esp_lcd_panel_dev_config_t dev = {};
    dev.reset_gpio_num = board::kLcdRst;  // -1: the reset line is the chip's EN, so only a software reset
    dev.rgb_ele_order = board::kLcdBgr ? LCD_RGB_ELEMENT_ORDER_BGR : LCD_RGB_ELEMENT_ORDER_RGB;
    dev.bits_per_pixel = 16;
#if DECKPULT_LCD_GC9A01
    HW_TRY(esp_lcd_new_panel_gc9a01(*io, &dev, &panel), "display: GC9A01 driver");
#elif DECKPULT_LCD_ST77922
    st77922_vendor_config_t vendor = {};
#if DECKPULT_LCD_INIT_ST77922_ES3C35P
    vendor.init_cmds = deck_st77922_es3c35p_init;
    vendor.init_cmds_size = deck_st77922_es3c35p_init_count;
#endif
    vendor.flags.use_qspi_interface = kQspi;
    dev.vendor_config = &vendor;  // read only during esp_lcd_new_panel_st77922
    HW_TRY(esp_lcd_new_panel_st77922(*io, &dev, &panel), "display: ST77922 driver");
#endif
    HW_TRY(esp_lcd_panel_reset(panel), "display: software reset");
    HW_TRY(esp_lcd_panel_init(panel), "display: panel init sequence");
    HW_TRY(esp_lcd_panel_invert_color(panel, board::kLcdInvertColor), "display: colour inversion");
    HW_TRY(esp_lcd_panel_mirror(panel, board::kLcdMirrorX, board::kLcdMirrorY), "display: mirror");
    HW_TRY(esp_lcd_panel_disp_on_off(panel, true), "display: display on");
    return ESP_OK;
}

}  // namespace

esp_err_t display_init(lv_display_t **out) {
    esp_lcd_panel_io_handle_t io;
    HW_TRY(panel_create(&io), "display: panel");

    void *buf1 = heap_caps_malloc(kBufferBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    void *buf2 = heap_caps_malloc(kBufferBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf1 || !buf2) {
        deck_log("display: no internal DMA RAM for 2 x %u byte draw buffers", (unsigned)kBufferBytes);
        return ESP_ERR_NO_MEM;
    }
    draw_buf[0] = buf1;
    draw_buf[1] = buf2;
    lv_display_t *display = lv_display_create(DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT);
    lv_display_set_color_format(display,
                                DECKPULT_LCD_SWAP_BYTES ? LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buf1, buf2, kBufferBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);
    if (board::kLcdXAlign > 1) lv_display_add_event_cb(display, align_cb, LV_EVENT_INVALIDATE_AREA, nullptr);
    lv_display_add_event_cb(display, resolution_cb, LV_EVENT_RESOLUTION_CHANGED, nullptr);

    esp_lcd_panel_io_callbacks_t cbs = {};
    cbs.on_color_trans_done = on_transfer_done;
    HW_TRY(esp_lcd_panel_io_register_event_callbacks(io, &cbs, display), "display: transfer callback");

    deck_log("display: %s %dx%d, %d MHz, 2 x %u byte draw buffers", kQspi ? "QSPI" : "SPI",
             DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, (int)(board::kLcdSpiHz / 1000000), (unsigned)kBufferBytes);
    *out = display;
    return ESP_OK;
}

bool display_frame_shown() { return frame_shown; }

}  // namespace hw
