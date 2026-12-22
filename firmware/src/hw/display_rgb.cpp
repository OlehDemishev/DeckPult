// Parallel RGB panel without a controller (Waveshare 7B) through esp_lcd's RGB driver.
//
// The panel has no memory: every line goes out again in every frame, through two bounce buffers in internal RAM. The
// driver has no frame buffer of its own here; its interrupt asks fill_strip() for each strip. That is either a piece of
// the frame buffer on the panel or, while a page moves, the same rows put together from two page pictures. So a moving
// page costs no more than a still one, and shows a new position in every frame of the panel.
//
// The interrupt copies about 45 MB/s from PSRAM, a large part of one core. It runs on core 0; the loop task (LVGL) has
// core 1. An interrupt runs on the core that installs it, so the panel is created by a short task on core 0.
//
// Tear-free double buffering: LVGL renders straight into the frame buffer that is not on the panel (direct mode). When a
// frame is complete, the flush switches and waits until the panel has finished with the other buffer; LVGL copies the
// changed areas into it itself. When the layout turns the deck, LVGL draws strips instead, the flush turns them into the
// back buffer, and after the switch copies what changed into the other one.
#include <esp_cpu.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <esp32s3/rom/cache.h>
#include <stdio.h>
#include <string.h>

#include "hw.h"
#include "hw_private.h"
#include "perf/perf.h"
#include "ui/deck_curve.h"
#include "ui/deck_present.h"
#include "ui/deck_presenter.h"

namespace hw {
namespace {
namespace board = deckpult::board;

constexpr int32_t kW = DECKPULT_SCREEN_WIDTH, kH = DECKPULT_SCREEN_HEIGHT;
constexpr size_t kFrameBytes = kW * kH * 2;

// Bounce buffer: up to 20 lines (what the vendor's LVGL demo uses) and a whole number of them per frame.
constexpr int32_t bounce_lines() {
    int32_t n = 20;
    while (kH % n) n--;
    return n;
}
// The time the panel takes for one bounce buffer: the interrupt must have filled the other one by then.
constexpr uint32_t kStripUs = (uint32_t)((uint64_t)bounce_lines() * 1000000u *
                                         (kW + board::kRgbHsyncPulse + board::kRgbHsyncBack + board::kRgbHsyncFront) /
                                         board::kRgbPclkHz);
constexpr int32_t kTurnedLines = 60;  // turned deck: rows LVGL draws at once

esp_lcd_panel_handle_t panel;
lv_display_t *the_display;
SemaphoreHandle_t frame_done;
volatile bool frame_shown;
bool timeout_logged;
volatile bool fb_pending;  // LVGL has invalidated something it has not drawn yet

uint16_t *frame[2];
int front;           // the frame buffer on the panel (or the one that comes back when the presenter is done)
void *turned_strip;  // turned deck: what LVGL draws into (PSRAM, allocated the first time)

// What the panel shows. Written under `mux`, taken over by the interrupt at the start of a frame.
struct Scene {
    bool moving;               // compose `f`; otherwise show `fb`
    const uint16_t *fb;
    deck_pres_frame_t f;
};
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
Scene next_scene, shown_scene;  // shown_scene: only the interrupt writes it
volatile bool shown_moving;

// Measured by the interrupt, read for the log. Index 0: still frames, 1: a moving page.
struct FillStat {
    volatile uint32_t strips, sum_us;  // only grow; the log takes differences
    volatile uint32_t late;            // strips that were not full when the panel came to them (as far as we can tell)
    volatile uint32_t max_us;          // set back by the log
    volatile int32_t least_left_us;    // set back by the log: the least time left before the panel needed the strip
} fill_stat[2] = {{0, 0, 0, 0, INT32_MAX}, {0, 0, 0, 0, INT32_MAX}};
volatile uint32_t frames;
volatile uint32_t slips;  // the driver restarted a frame: the picture jumped
volatile uint32_t last_slip_ms;
int expected_px;
constexpr uint32_t kCyclesPerUs = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
constexpr uint32_t kStripCycles = kStripUs * kCyclesPerUs;
uint32_t strip_due;  // cycle count at which the interrupt for this strip should have come

// Perf builds compare: false = how the first build on the board did it (a preload of a whole strip, larger than the
// 32 KB cache, and none while a page moves), true = small steps.
volatile bool small_steps = true;

TaskHandle_t pres_task;

// Reads ahead into the cache while the CPU copies what is there already. One region at a time; if the last one is still
// loading, this one is left to the copy itself.
inline void IRAM_ATTR read_ahead(const uint16_t *from, uint32_t bytes) {
    if (!Cache_DCache_Preload_Done()) return;
    uint32_t a = reinterpret_cast<uint32_t>(from) & ~31u;
    Cache_Start_DCache_Preload(a, (reinterpret_cast<uint32_t>(from) + bytes - a + 31u) & ~31u, 0);
}

constexpr int kStepPx = 2048;  // 4 KB

void IRAM_ATTR copy_still(uint16_t *out, const uint16_t *fb, int pos_px, int len_px, int next_px) {
    if (!small_steps) {
        memcpy(out, fb + pos_px, len_px * 2);
        Cache_Start_DCache_Preload(reinterpret_cast<uint32_t>(fb + next_px), len_px * 2, 0);
        return;
    }
    for (int done = 0; done < len_px; done += kStepPx) {
        int n = len_px - done < kStepPx ? len_px - done : kStepPx;
        int left = len_px - done - n;
        if (left > 0) read_ahead(fb + pos_px + done + n, (left < kStepPx ? left : kStepPx) * 2);
        memcpy(out + done, fb + pos_px + done, n * 2);
    }
    read_ahead(fb + next_px, kStepPx * 2);
}

// The part of row `y` that comes from the picture with more to show in it.
void IRAM_ATTR read_ahead_row(const deck_pres_frame_t *f, int32_t y) {
    const uint16_t *from = nullptr;
    int32_t most = 0;
    for (int l = 0; l < 2; l++) {
        int32_t sy = y - f->ty[l], tx = f->tx[l];
        if (!f->src[l] || sy < 0 || sy >= kH) continue;
        int32_t n = kW - (tx < 0 ? -tx : tx);
        if (n <= most) continue;
        most = n;
        from = f->src[l] + sy * kW + (tx < 0 ? -tx : 0);
    }
    if (from) read_ahead(from, most * 2);
}

void IRAM_ATTR copy_moving(uint16_t *out, const deck_pres_frame_t *f, int32_t y, int32_t rows) {
    if (!small_steps) {
        deck_pres_compose(f, out, y, rows);
        return;
    }
    for (int32_t r = 0; r < rows; r++) {
        read_ahead_row(f, y + r + 1);
        deck_pres_compose(f, out + r * kW, y + r, 1);
    }
}

bool IRAM_ATTR fill_strip(esp_lcd_panel_handle_t, void *out, int pos_px, int len_bytes, void *) {
    uint32_t t0 = esp_cpu_get_cycle_count();
    if (pos_px != expected_px) {
        slips = slips + 1;
        last_slip_ms = (uint32_t)(esp_timer_get_time() / 1000);
    }
    // The interrupts of a frame come at equal distances, except across the blanking between frames (third strip: two are
    // always filled ahead). An early one corrects the clock; a late one has less time left.
    strip_due += kStripCycles;
    if (pos_px == 2 * (len_bytes / 2) || (int32_t)(t0 - strip_due) < 0) strip_due = t0;
    if (pos_px == 0) {
        portENTER_CRITICAL_ISR(&mux);
        shown_scene = next_scene;
        portEXIT_CRITICAL_ISR(&mux);
        shown_moving = shown_scene.moving;
    }
    int next_px = pos_px + len_bytes / 2;
    if (next_px >= kW * kH) next_px = 0;
    expected_px = next_px;
    if (shown_scene.moving) {
        copy_moving(static_cast<uint16_t *>(out), &shown_scene.f, pos_px / kW, len_bytes / 2 / kW);
    } else {
        copy_still(static_cast<uint16_t *>(out), shown_scene.fb, pos_px, len_bytes / 2, next_px);
    }
    uint32_t t1 = esp_cpu_get_cycle_count();
    FillStat &st = fill_stat[shown_scene.moving];
    uint32_t us = (t1 - t0) / kCyclesPerUs;
    st.strips = st.strips + 1;
    st.sum_us = st.sum_us + us;
    if (us > st.max_us) st.max_us = us;
    if (pos_px >= 2 * (len_bytes / 2)) {  // the first two have the blanking as well
        int32_t left = (int32_t)(kStripCycles - (t1 - strip_due)) / (int32_t)kCyclesPerUs;
        if (left < st.least_left_us) st.least_left_us = left;
        if (left < 0) st.late = st.late + 1;
    }
    return false;
}

// The last strip of a frame is filled; the next call of fill_strip() starts a new frame.
bool IRAM_ATTR on_frame_filled(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
    BaseType_t woken = pdFALSE;
    frames = frames + 1;
    xSemaphoreGiveFromISR(frame_done, &woken);
    if (pres_task) vTaskNotifyGiveFromISR(pres_task, &woken);
    return woken == pdTRUE;
}

void show_front() {
    portENTER_CRITICAL(&mux);
    next_scene.fb = frame[front];
    portEXIT_CRITICAL(&mux);
}

// ---- Drawing ---------------------------------------------------------------------------------------------------------

// Turned deck: the areas of this frame on the panel, for the other frame buffer.
constexpr int kMaxChanges = 48;
deck_area_t change[kMaxChanges];
int changes;  // > kMaxChanges = too many to list: everything

void copy_changes(const uint16_t *from, uint16_t *to) {
    if (changes > kMaxChanges) {
        memcpy(to, from, kFrameBytes);
    } else {
        for (int i = 0; i < changes; i++) {
            const deck_area_t &a = change[i];
            for (int32_t y = a.y1; y <= a.y2; y++)
                memcpy(to + y * kW + a.x1, from + y * kW + a.x1, (size_t)(a.x2 - a.x1 + 1) * 2);
        }
    }
    changes = 0;
}

void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    int turns = lv_display_get_rotation(display);
    if (turns) {
        deck_area_t to = deck_turn_area({area->x1, area->y1, area->x2, area->y2}, kW, kH, turns);
        deck_turn_pixels(reinterpret_cast<uint16_t *>(pixels), lv_area_get_width(area), lv_area_get_width(area),
                         lv_area_get_height(area), frame[!front] + to.y1 * kW + to.x1, kW, turns);
        if (changes < kMaxChanges) change[changes] = to;
        if (changes <= kMaxChanges) changes++;
    }
    // Direct mode: `pixels` is a whole frame buffer and LVGL has already drawn into it. Switch only once per frame.
    if (lv_display_flush_is_last(display)) {
        front = turns ? !front : reinterpret_cast<uint16_t *>(pixels) == frame[1];
        show_front();
        // Drop any event from before the switch. Must come after it: an event in between would end the wait early,
        // with the panel still reading the old buffer. At worst this waits one frame longer.
        xSemaphoreTake(frame_done, 0);
        if (xSemaphoreTake(frame_done, pdMS_TO_TICKS(100)) != pdTRUE && !timeout_logged) {
            deck_log("display: no frame-complete event from the RGB driver within 100 ms");
            timeout_logged = true;
        }
        if (turns) copy_changes(frame[front], frame[!front]);
        frame_shown = true;
    }
    lv_display_flush_ready(display);
}

// Turned by the host's layout. Without memory for the strip the deck stays as it was built (the UI reads the size back).
void resolution_cb(lv_event_t *e) {
    lv_display_t *display = static_cast<lv_display_t *>(lv_event_get_target(e));
    changes = 0;
    if (lv_display_get_rotation(display) == LV_DISPLAY_ROTATION_0) {  // first frame into the buffer not on the panel
        lv_display_set_buffers(display, frame[!front], frame[front], kFrameBytes, LV_DISPLAY_RENDER_MODE_DIRECT);
        return;
    }
    constexpr size_t kStripBytes = (kW > kH ? kW : kH) * kTurnedLines * 2;
    if (!turned_strip) turned_strip = heap_caps_aligned_alloc(64, kStripBytes, MALLOC_CAP_SPIRAM);
    if (!turned_strip) {
        deck_log("display: no PSRAM to turn the picture");
        lv_display_set_rotation(display, LV_DISPLAY_ROTATION_0);
        return;
    }
    lv_display_set_buffers(display, turned_strip, nullptr, kStripBytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
}

void inval_cb(lv_event_t *e) { fb_pending = lv_event_get_code(e) == LV_EVENT_INVALIDATE_AREA; }

// ---- Page presenter (ui/deck_presenter.h) ------------------------------------------------------------------------------
// The pictures are in panel orientation. After every frame a task on core 0 works out the next position (the interrupt
// may not use floating point) and hands it to the interrupt. LVGL goes on drawing into the frame buffers meanwhile.
// Blending two pictures is too much for the interrupt: a fade becomes a change in the middle of its time.

constexpr int kPicSlots = 3;  // 1.2 MB each: this page and the ones a swipe to either side opens
constexpr UBaseType_t kPresPriority = 22;  // below WiFi (23), as on the SPI boards
constexpr uint32_t kPresStack = 2560;
constexpr uint16_t kBackground = 0x0862;  // COLOR_BG of deck_ui.c, 0x0D0F12
constexpr uint32_t kLoggedMoves = DECKPULT_PERF ? UINT32_MAX : 30;

uint16_t *pic[kPicSlots];

struct Pres {
    bool active;
    deck_pres_phase_t phase;
    deck_pres_view_t view;
    int old_slot, new_slot;
    deck_settle_t settle;
    int64_t settle_t0_us;
    int32_t cur_vel;
} ps;  // under `mux`

uint32_t move_frame0;
int64_t move_t0_us;
uint32_t moves_logged;
uint32_t moved_ms, moved_frames;  // since the last log lines
lv_timer_t *log_timer;

void pres_step() {
    portENTER_CRITICAL(&mux);
    Pres now = ps;
    portEXIT_CRITICAL(&mux);
    if (!now.active) return;
    bool done = false;
    int64_t settle_t0 = now.settle_t0_us;
    if (now.phase == DECK_PRES_PHASE_SETTLE) {
        uint32_t t = (uint32_t)((esp_timer_get_time() - now.settle_t0_us) / 1000);
        now.view.off = deck_settle_pos(&now.settle, t);
        now.cur_vel = deck_settle_vel(&now.settle, t);
        done = t >= now.settle.dur_ms;
    }
    deck_pres_frame_t f;
    deck_pres_layout(&f, &now.view, kW, kH, now.old_slot >= 0 ? pic[now.old_slot] : nullptr,
                     now.new_slot >= 0 ? pic[now.new_slot] : nullptr, kBackground);
    if (f.alpha1 != 255) {
        if (f.alpha1 < 128) f.src[1] = nullptr;
        f.alpha1 = 255;
    }
    // Whole words: copying between addresses that are not aligned alike takes the interrupt much longer.
    for (int32_t &tx : f.tx) tx &= ~1;
    portENTER_CRITICAL(&mux);
    if (ps.active) {
        next_scene.f = f;
        next_scene.moving = true;
        if (ps.phase == DECK_PRES_PHASE_SETTLE && now.phase == DECK_PRES_PHASE_SETTLE && ps.settle_t0_us == settle_t0) {
            ps.view.off = now.view.off;
            ps.cur_vel = now.cur_vel;
            if (done) ps.phase = DECK_PRES_PHASE_HOLD;
        }
    }
    portEXIT_CRITICAL(&mux);
}

void pres_task_fn(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        pres_step();
    }
}

bool pres_screen_clean() { return !fb_pending; }

void pres_pic_put(int slot, const lv_area_t *area, uint8_t *pixels, int32_t stride_px) {
    if (slot < 0 || slot >= kPicSlots) return;
    if (area->x1 < 0 || area->y1 < 0 || area->x2 >= lv_display_get_horizontal_resolution(the_display) ||
        area->y2 >= lv_display_get_vertical_resolution(the_display))
        return;
    int turns = lv_display_get_rotation(the_display);
    deck_area_t to = deck_turn_area({area->x1, area->y1, area->x2, area->y2}, kW, kH, turns);
    deck_turn_pixels(reinterpret_cast<uint16_t *>(pixels), stride_px, lv_area_get_width(area), lv_area_get_height(area),
                     pic[slot] + to.y1 * kW + to.x1, kW, turns);
}

void pres_pic_from_screen(int slot, int piece, int pieces) {
    if (slot < 0 || slot >= kPicSlots || pieces <= 0 || piece < 0 || piece >= pieces) return;
    int32_t y0 = kH * piece / pieces, y1 = kH * (piece + 1) / pieces;
    memcpy(pic[slot] + y0 * kW, frame[front] + y0 * kW, (size_t)(y1 - y0) * kW * 2);
}

// One line for what the interrupt has measured since the last line of this kind.
void log_fill(int kind, const char *what) {
    static uint32_t strips0[2], sum0[2], late0[2], slips0;
    FillStat &st = fill_stat[kind];
    uint32_t n = st.strips - strips0[kind], sum = st.sum_us - sum0[kind], late = st.late - late0[kind];
    uint32_t max = st.max_us, slipped = slips - slips0;
    int32_t left = st.least_left_us;
    strips0[kind] += n;
    sum0[kind] += sum;
    late0[kind] += late;
    slips0 += slipped;
    st.max_us = 0;
    st.least_left_us = INT32_MAX;
    if (!n) return;
    deck_log("display: %s, steps %s: strip %lu us on average, %lu at most, of %lu; least time left %ld us, %lu of %lu late; "
             "%lu slips (last at %lu ms)",
             what, small_steps ? "small" : "large", (unsigned long)(sum / n), (unsigned long)max, (unsigned long)kStripUs,
             (long)left, (unsigned long)late, (unsigned long)n, (unsigned long)slipped, (unsigned long)last_slip_ms);
}

// Written a little after a move: a line takes the serial port up to 20 ms, which would show in a swipe.
void log_later(lv_timer_t *) {
    if (ps.active) return;  // the next swipe is already on: both come into the same lines
    lv_timer_delete(log_timer);
    log_timer = nullptr;
    char what[48];
    snprintf(what, sizeof what, "page moved %lu ms, %lu frames", (unsigned long)moved_ms, (unsigned long)moved_frames);
    log_fill(1, what);
    log_fill(0, "page still");
    moved_ms = moved_frames = 0;
#if DECKPULT_PERF
    small_steps = !small_steps;  // the test script gives 5 pairs of lines per round, so each gesture gets both ways
#endif
}

void pres_start(int old_slot, const deck_pres_view_t *view) {
    if (ps.active) return;
    move_frame0 = frames;
    move_t0_us = esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    ps.view = *view;
    ps.old_slot = old_slot;
    ps.new_slot = -1;
    ps.phase = DECK_PRES_PHASE_DRAG;
    ps.cur_vel = 0;
    ps.active = true;
    portEXIT_CRITICAL(&mux);
}

void pres_set_view(const deck_pres_view_t *view, int new_slot) {
    portENTER_CRITICAL(&mux);
    if (ps.phase == DECK_PRES_PHASE_DRAG) {
        ps.view = *view;
        ps.new_slot = new_slot;
    }
    portEXIT_CRITICAL(&mux);
}

void settle_from(int32_t off, int32_t x1, int32_t v0, uint32_t min_ms, uint32_t max_ms) {
    deck_settle_t s;
    deck_settle_init(&s, off, x1, v0, min_ms, max_ms);
    portENTER_CRITICAL(&mux);
    ps.settle = s;
    ps.settle_t0_us = esp_timer_get_time();
    ps.phase = DECK_PRES_PHASE_SETTLE;
    portEXIT_CRITICAL(&mux);
}

void pres_settle(int32_t x1, int32_t v0, uint32_t min_ms, uint32_t max_ms) {
    settle_from(ps.view.off, x1, v0, min_ms, max_ms);  // in a drag only this task changes the offset
}

void pres_settle_fast() {
    portENTER_CRITICAL(&mux);
    Pres now = ps;
    portEXIT_CRITICAL(&mux);
    if (!now.active || now.phase != DECK_PRES_PHASE_SETTLE) return;
    uint32_t t = (uint32_t)((esp_timer_get_time() - now.settle_t0_us) / 1000);
    if (now.settle.dur_ms <= t + 70) return;  // already about to end: leave it
    settle_from(deck_settle_pos(&now.settle, t), now.settle.x1, deck_settle_vel(&now.settle, t), 40, 60);
}

void pres_rebase(int old_slot, const deck_pres_view_t *view) {
    portENTER_CRITICAL(&mux);
    if (ps.active) {
        ps.old_slot = old_slot;
        ps.new_slot = -1;
        ps.view = *view;
        ps.cur_vel = 0;
        ps.phase = DECK_PRES_PHASE_DRAG;
    }
    portEXIT_CRITICAL(&mux);
}

deck_pres_phase_t pres_state(int32_t *off, int32_t *vel) {
    portENTER_CRITICAL(&mux);
    deck_pres_phase_t phase = ps.phase;
    if (off) *off = ps.view.off;
    if (vel) *vel = ps.cur_vel;
    portEXIT_CRITICAL(&mux);
    return phase;
}

void pres_finish() {
    if (!ps.active) return;
    portENTER_CRITICAL(&mux);
    ps.active = false;
    ps.phase = DECK_PRES_PHASE_DRAG;
    next_scene.moving = false;
    portEXIT_CRITICAL(&mux);
    // The pictures may be drawn into again once the panel shows the frame buffer: within two frames.
    for (int i = 0; shown_moving && i < 100; i++) vTaskDelay(1);
    moved_ms += (uint32_t)((esp_timer_get_time() - move_t0_us) / 1000);
    moved_frames += frames - move_frame0;
    if (moves_logged < kLoggedMoves) {
        moves_logged++;
        if (!log_timer) log_timer = lv_timer_create(log_later, 400, nullptr);
    }
}

const deck_presenter_ops_t kPresOps = {kPicSlots,     kW,         kH,
                                       pres_screen_clean, pres_pic_put, pres_pic_from_screen,
                                       pres_start,    pres_set_view, pres_settle,
                                       pres_settle_fast, pres_rebase, pres_state, pres_finish};

void presenter_init() {
    bool ok = true;
    for (uint16_t *&p : pic) {
        p = static_cast<uint16_t *>(heap_caps_aligned_alloc(64, kFrameBytes, MALLOC_CAP_SPIRAM));
        ok = ok && p;
    }
    if (ok && xTaskCreatePinnedToCore(pres_task_fn, "present", kPresStack, nullptr, kPresPriority, &pres_task, 0) == pdPASS) {
        deck_log("display: page presenter on core 0, %d pictures of %u KB in PSRAM", kPicSlots, (unsigned)(kFrameBytes / 1024));
        return;
    }
    pres_task = nullptr;
    deck_log("display: no page presenter (not enough memory)");
    for (uint16_t *&p : pic) {
        heap_caps_free(p);
        p = nullptr;
    }
}

// ---- Start -----------------------------------------------------------------------------------------------------------

esp_err_t panel_create() {
    esp_lcd_rgb_panel_config_t cfg = {};
    cfg.clk_src = LCD_CLK_SRC_DEFAULT;
    cfg.timings.pclk_hz = board::kRgbPclkHz;
    cfg.timings.h_res = kW;
    cfg.timings.v_res = kH;
    cfg.timings.hsync_pulse_width = board::kRgbHsyncPulse;
    cfg.timings.hsync_back_porch = board::kRgbHsyncBack;
    cfg.timings.hsync_front_porch = board::kRgbHsyncFront;
    cfg.timings.vsync_pulse_width = board::kRgbVsyncPulse;
    cfg.timings.vsync_back_porch = board::kRgbVsyncBack;
    cfg.timings.vsync_front_porch = board::kRgbVsyncFront;
    cfg.timings.flags.pclk_active_neg = board::kRgbPclkActiveNeg;
    cfg.data_width = 16;
    cfg.bits_per_pixel = 16;
    cfg.bounce_buffer_size_px = kW * bounce_lines();
    cfg.dma_burst_size = 64;
    cfg.hsync_gpio_num = board::kRgbHsync;
    cfg.vsync_gpio_num = board::kRgbVsync;
    cfg.de_gpio_num = board::kRgbDe;
    cfg.pclk_gpio_num = board::kRgbPclk;
    cfg.disp_gpio_num = -1;
    for (int i = 0; i < 16; i++) cfg.data_gpio_nums[i] = board::kRgbData[i];  // esp_lcd order: B3..B7, G2..G7, R3..R7
    cfg.flags.no_fb = 1;
    HW_TRY(esp_lcd_new_rgb_panel(&cfg, &panel), "display: RGB panel (needs 2 x 40 KB internal RAM)");

    esp_lcd_rgb_panel_event_callbacks_t cbs = {};
    cbs.on_bounce_empty = fill_strip;
    cbs.on_frame_buf_complete = on_frame_filled;
    HW_TRY(esp_lcd_rgb_panel_register_event_callbacks(panel, &cbs, nullptr), "display: RGB callbacks");
    HW_TRY(esp_lcd_panel_init(panel), "display: RGB panel start");
    return ESP_OK;
}

struct Creation {
    SemaphoreHandle_t done;
    esp_err_t err;
};

void create_task_fn(void *arg) {
    Creation *c = static_cast<Creation *>(arg);
    c->err = panel_create();
    xSemaphoreGive(c->done);
    vTaskDelete(nullptr);
}

}  // namespace

esp_err_t display_init(lv_display_t **out) {
    frame_done = xSemaphoreCreateBinary();
    if (!frame_done) return ESP_ERR_NO_MEM;
    for (uint16_t *&f : frame) {
        f = static_cast<uint16_t *>(heap_caps_aligned_calloc(64, 1, kFrameBytes, MALLOC_CAP_SPIRAM));
        if (!f) {
            deck_log("display: no PSRAM for 2 x 1.2 MB frame buffers");
            return ESP_ERR_NO_MEM;
        }
    }
    next_scene.fb = shown_scene.fb = frame[front];

    Creation creation = {xSemaphoreCreateBinary(), ESP_FAIL};
    if (!creation.done ||
        xTaskCreatePinnedToCore(create_task_fn, "lcd_init", 4096, &creation, 5, nullptr, 0) != pdPASS)
        return ESP_ERR_NO_MEM;
    xSemaphoreTake(creation.done, portMAX_DELAY);
    vSemaphoreDelete(creation.done);
    if (creation.err != ESP_OK) return creation.err;

    lv_display_t *display = lv_display_create(kW, kH);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);  // parallel bus: no byte order to swap
    lv_display_set_buffers(display, frame[!front], frame[front], kFrameBytes, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_add_event_cb(display, resolution_cb, LV_EVENT_RESOLUTION_CHANGED, nullptr);
    lv_display_add_event_cb(display, inval_cb, LV_EVENT_INVALIDATE_AREA, nullptr);
    lv_display_add_event_cb(display, inval_cb, LV_EVENT_REFR_READY, nullptr);
    lv_display_set_flush_cb(display, flush_cb);
    the_display = display;
    presenter_init();

    deck_log("display: RGB %dx%d, pixel clock %lu Hz, 2 frame buffers in PSRAM, %ld-line bounce buffer (%lu us)", (int)kW,
             (int)kH, (unsigned long)board::kRgbPclkHz, (long)bounce_lines(), (unsigned long)kStripUs);
    *out = display;
    return ESP_OK;
}

bool display_frame_shown() { return frame_shown; }

const deck_presenter_ops_t *display_presenter() { return pres_task ? &kPresOps : nullptr; }

}  // namespace hw
