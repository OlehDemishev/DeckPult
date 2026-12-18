// SPI and QSPI panels with their own frame memory (GC9A01, ST77922) through esp_lcd.
//
// Two paths share the same 2 x 30 KB internal DMA draw buffers:
// - Boards with PSRAM (ES3C35P): LVGL renders partial strips into draw_buf[0]; flush_cb copies/rotates each strip into
//   a full-panel 16-bit framebuffer in PSRAM (`panel_fb`, 320x480x2 = 307 KB) and, on the last strip of the frame,
//   waits for the panel's hardware VSync/TE pulse (GPIO 42 on ES3C35P) and streams the dirty physical rows strictly
//   top-to-bottom along the panel's scan direction using both DMA buffers in ping-pong. Because the transfer finishes
//   faster than one 60 Hz scan (~12 ms vs 16.6 ms) and every column (top..bottom in landscape) updates together,
//   screen tearing disappears completely in every rotation (0/90/180/270).
// - Boards without PSRAM (ESP32-C3): `panel_fb` is NULL and LVGL streams partial strips straight out of draw_buf[0..1].
#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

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
volatile bool sending;            // non-PSRAM path: DMA reads a draw buffer
volatile bool dma_notifies_lvgl;  // non-PSRAM path: ISR calls lv_display_flush_ready

// PSRAM scan-order path + hardware TE (VSync) sync
uint16_t *panel_fb;  // DECKPULT_SCREEN_WIDTH x DECKPULT_SCREEN_HEIGHT in physical panel layout
bool dirty_valid;
int32_t dirty_y1, dirty_y2;
SemaphoreHandle_t dma_done_sem;
SemaphoreHandle_t te_sem;
bool te_enabled;
int te_timeouts;

bool IRAM_ATTR on_transfer_done(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *ctx) {
    if (panel_fb) {
        BaseType_t woken = pdFALSE;
        if (dma_done_sem) xSemaphoreGiveFromISR(dma_done_sem, &woken);
        return woken == pdTRUE;
    }
    if (sending_last_area) frame_shown = true;
    sending = false;
    if (dma_notifies_lvgl) lv_display_flush_ready(static_cast<lv_display_t *>(ctx));
    return false;
}

void IRAM_ATTR on_te_edge(void *) {
    BaseType_t woken = pdFALSE;
    if (te_sem) xSemaphoreGiveFromISR(te_sem, &woken);
    if (woken) portYIELD_FROM_ISR();
}

void wait_for_te() {
    if (!te_enabled || !te_sem) return;
    // Drain any stale pulse that fired while LVGL was still rendering, then wait for the next VBlank edge.
    xSemaphoreTake(te_sem, 0);
    if (xSemaphoreTake(te_sem, pdMS_TO_TICKS(22)) == pdTRUE) {
        te_timeouts = 0;
    } else if (++te_timeouts >= 3) {
        // Protect against boards where TE is wired differently or silent: stop waiting so FPS never drops to 45 ms.
        te_enabled = false;
        deck_log("display: TE on GPIO %d did not pulse; continuing without VSync", board::kLcdTe);
    }
}

void stream_panel_fb_dirty() {
    if (!dirty_valid) return;
    int32_t y1 = dirty_y1 < 0 ? 0 : dirty_y1;
    int32_t y2 = dirty_y2 >= DECKPULT_SCREEN_HEIGHT ? DECKPULT_SCREEN_HEIGHT - 1 : dirty_y2;
    dirty_valid = false;
    if (y1 > y2) return;

    // Wait for VSync when updating a substantial slice (page transitions, full redraws) so scan & write never cross.
    if (y2 - y1 + 1 >= DECKPULT_SCREEN_HEIGHT / 4) wait_for_te();

    // Stream full-width physical rows top-to-bottom using draw_buf[0] and draw_buf[1] in DMA ping-pong.
    // Full width (DECKPULT_SCREEN_WIDTH) automatically satisfies any kLcdXAlign (ST77922: multiple of 4).
    int slot = 0;
    bool in_flight = false;
    for (int32_t y = y1; y <= y2; y += kBufferLines) {
        int32_t rows = y2 - y + 1;
        if (rows > kBufferLines) rows = kBufferLines;
        size_t bytes = (size_t)DECKPULT_SCREEN_WIDTH * (size_t)rows * 2u;
        memcpy(draw_buf[slot], panel_fb + (size_t)y * DECKPULT_SCREEN_WIDTH, bytes);
        if (in_flight) {
            xSemaphoreTake(dma_done_sem, pdMS_TO_TICKS(100));
            in_flight = false;
        }
        esp_err_t err = esp_lcd_panel_draw_bitmap(panel, 0, y, DECKPULT_SCREEN_WIDTH, y + rows, draw_buf[slot]);
        if (err != ESP_OK) {
            if (!draw_error_logged) deck_log("display: draw failed: %s", esp_err_to_name(err));
            draw_error_logged = true;
            break;
        }
        in_flight = true;
        slot ^= 1;
    }
    if (in_flight) xSemaphoreTake(dma_done_sem, pdMS_TO_TICKS(100));
    frame_shown = true;
}

void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    deck_area_t on_panel = {area->x1, area->y1, area->x2, area->y2};
    int turns = lv_display_get_rotation(display);

    if (panel_fb) {
        int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
        int32_t stride = lv_draw_buf_width_to_stride(w, lv_display_get_color_format(display)) / 2;
        if (turns) {
            on_panel = deck_turn_area(on_panel, DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, turns);
            deck_turn_pixels(reinterpret_cast<uint16_t *>(pixels), stride, w, h,
                             panel_fb + (size_t)on_panel.y1 * DECKPULT_SCREEN_WIDTH + on_panel.x1,
                             DECKPULT_SCREEN_WIDTH, turns);
        } else {
            const uint16_t *src = reinterpret_cast<uint16_t *>(pixels);
            uint16_t *dst = panel_fb + (size_t)on_panel.y1 * DECKPULT_SCREEN_WIDTH + on_panel.x1;
            for (int32_t row = 0; row < h; row++) {
                memcpy(dst + (size_t)row * DECKPULT_SCREEN_WIDTH, src + (size_t)row * stride, (size_t)w * 2u);
            }
        }
        if (!dirty_valid) {
            dirty_y1 = on_panel.y1;
            dirty_y2 = on_panel.y2;
            dirty_valid = true;
        } else {
            if (on_panel.y1 < dirty_y1) dirty_y1 = on_panel.y1;
            if (on_panel.y2 > dirty_y2) dirty_y2 = on_panel.y2;
        }
        if (lv_display_flush_is_last(display)) stream_panel_fb_dirty();
        lv_display_flush_ready(display);
        return;
    }

    // Non-PSRAM path (ESP32-C3): stream partial strips directly from internal DMA buffers.
    if (turns) {
        while (sending) {
        }
        int32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
        int32_t stride = lv_draw_buf_width_to_stride(w, lv_display_get_color_format(display)) / 2;
        on_panel = deck_turn_area(on_panel, DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, turns);
        deck_turn_pixels(reinterpret_cast<uint16_t *>(pixels), stride, w, h, static_cast<uint16_t *>(draw_buf[1]),
                         turns % 2 ? h : w, turns);
        pixels = static_cast<uint8_t *>(draw_buf[1]);
    }
    sending_last_area = lv_display_flush_is_last(display);
    dma_notifies_lvgl = (turns == 0);
    sending = true;
    esp_err_t err = esp_lcd_panel_draw_bitmap(panel, on_panel.x1, on_panel.y1, on_panel.x2 + 1, on_panel.y2 + 1, pixels);
    if (err != ESP_OK) {  // no transfer, so no interrupt: release the buffer here
        if (!draw_error_logged) deck_log("display: draw failed: %s", esp_err_to_name(err));
        draw_error_logged = true;
        sending = false;
        lv_display_flush_ready(display);
    } else if (turns) {
        lv_display_flush_ready(display);
    }
}

// Partial updates must start and end on the panel's column alignment (ST77922: multiples of 4).
void align_cb(lv_event_t *e) {
    if (panel_fb) return;  // PSRAM path always streams full-width rows (width is a multiple of kLcdXAlign)
    lv_area_t *area = static_cast<lv_area_t *>(lv_event_get_param(e));
    static_assert(DECKPULT_SCREEN_WIDTH % board::kLcdXAlign == 0);
    if (lv_display_get_rotation(static_cast<lv_display_t *>(lv_event_get_target(e))) % 2) {
        deck_align_x(&area->y1, &area->y2, board::kLcdXAlign);
    } else {
        deck_align_x(&area->x1, &area->x2, board::kLcdXAlign);
    }
}

// Turned by the host's layout: on non-PSRAM boards draw_buf[1] becomes the rotation scratch buffer.
void resolution_cb(lv_event_t *e) {
    lv_display_t *display = static_cast<lv_display_t *>(lv_event_get_target(e));
    if (panel_fb) {
        dirty_valid = false;
        return;
    }
    for (int i = 0; sending && i < 100; i++) vTaskDelay(1);  // the last transfer still reads a buffer
    bool turned = lv_display_get_rotation(display) != LV_DISPLAY_ROTATION_0;
    lv_display_set_buffers(display, draw_buf[0], turned ? nullptr : draw_buf[1], kBufferBytes,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
}

void te_init(esp_lcd_panel_io_handle_t io) {
    if constexpr (board::kLcdTe < 0) {
        (void)io;
        return;
    } else {
        // Switch TEON (0x35) to Mode 1 (0x00 = V-Blanking only, 60 Hz) so we get one clean pulse per frame.
        uint8_t mode = 0x00;
        int cmd = kQspi ? ((0x02 << 24) | (0x35 << 8)) : 0x35;
        esp_lcd_panel_io_tx_param(io, cmd, &mode, 1);

        te_sem = xSemaphoreCreateBinary();
        if (!te_sem) return;
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = 1ULL << board::kLcdTe;
        cfg.mode = GPIO_MODE_INPUT;
        cfg.pull_up_en = GPIO_PULLUP_DISABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        cfg.intr_type = GPIO_INTR_POSEDGE;
        if (gpio_config(&cfg) != ESP_OK) return;
        esp_err_t isr_err = gpio_install_isr_service(0);
        if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) return;
        if (gpio_isr_handler_add(static_cast<gpio_num_t>(board::kLcdTe), on_te_edge, nullptr) != ESP_OK) return;
        te_enabled = true;
    }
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

    // On PSRAM boards allocate a physical-orientation framebuffer so every frame streams top-to-bottom with TE VSync.
    size_t fb_bytes = (size_t)DECKPULT_SCREEN_WIDTH * (size_t)DECKPULT_SCREEN_HEIGHT * 2u;
    panel_fb = static_cast<uint16_t *>(heap_caps_calloc(1, fb_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (panel_fb) {
        dma_done_sem = xSemaphoreCreateBinary();
        if (!dma_done_sem) {
            free(panel_fb);
            panel_fb = nullptr;
        } else {
            te_init(io);
        }
    }

    lv_display_t *display = lv_display_create(DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT);
    lv_display_set_color_format(display,
                                DECKPULT_LCD_SWAP_BYTES ? LV_COLOR_FORMAT_RGB565_SWAPPED : LV_COLOR_FORMAT_RGB565);
    // With panel_fb, LVGL renders into draw_buf[0] while flush_cb copies/rotates straight into panel_fb, then uses
    // both draw_buf[0] and draw_buf[1] in DMA ping-pong on the final strip.
    lv_display_set_buffers(display, buf1, panel_fb ? nullptr : buf2, kBufferBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);
    if (board::kLcdXAlign > 1) lv_display_add_event_cb(display, align_cb, LV_EVENT_INVALIDATE_AREA, nullptr);
    lv_display_add_event_cb(display, resolution_cb, LV_EVENT_RESOLUTION_CHANGED, nullptr);

    esp_lcd_panel_io_callbacks_t cbs = {};
    cbs.on_color_trans_done = on_transfer_done;
    HW_TRY(esp_lcd_panel_io_register_event_callbacks(io, &cbs, display), "display: transfer callback");

    deck_log("display: %s %dx%d, %d MHz, 2 x %u byte DMA%s%s", kQspi ? "QSPI" : "SPI", DECKPULT_SCREEN_WIDTH,
             DECKPULT_SCREEN_HEIGHT, (int)(board::kLcdSpiHz / 1000000), (unsigned)kBufferBytes,
             panel_fb ? ", PSRAM scan-order fb" : "", te_enabled ? " + TE VSync" : "");
    *out = display;
    return ESP_OK;
}

bool display_frame_shown() { return frame_shown; }

}  // namespace hw
