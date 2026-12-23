// Parallel RGB panel without a controller (Waveshare 7B) through esp_lcd's RGB driver.
//
// The panel has no memory: every line goes out again in every frame, through two bounce buffers in internal RAM. The
// driver has no frame buffer of its own here; its interrupt asks fill_strip() for each strip. That is either a piece of
// the frame buffer on the panel or, while a page moves, the same rows put together from two page pictures. So a moving
// page costs no more than a still one, and shows a new position in every frame of the panel.
//
// The interrupt does not copy the 40 KB itself: it writes a list of pieces and a memory-to-memory DMA channel copies them
// from PSRAM. (By the CPU, through a cache with 32-byte lines, one strip took up to 2082 us of the 1155 us there are.)
// DMA reads the memory, not the cache, so whatever the CPU has drawn is written back before the panel gets to show it.
// The interrupts run on core 0; the loop task (LVGL) has core 1. Both share the way to the PSRAM: alone the DMA channel
// takes 550 us for a strip, beside a busy core 1 up to 2300. So a timer on core 1 looks how far the copy is, and when the
// time left is only just enough for the rest, it holds core 1 until the strip is there. An interrupt runs on the core that installs it, so the
// panel is created by a short task on core 0.
//
// Tear-free double buffering: LVGL renders straight into the frame buffer that is not on the panel (direct mode). When a
// frame is complete, the flush switches and waits until the panel has finished with the other buffer; LVGL copies the
// changed areas into it itself. When the layout turns the deck, LVGL draws strips instead, the flush turns them into the
// back buffer, and after the switch copies what changed into the other one.
#include <driver/gptimer.h>
#include <esp_cache.h>
#include <esp_cpu.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <esp_private/gdma.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <hal/dma_types.h>
#include <esp32s3/rom/cache.h>
#include <initializer_list>
#include <stdio.h>
#include <string.h>

#include "hw.h"
#include "hw_private.h"
#include "perf/perf.h"
#include "ui/deck_curve.h"
#include "ui/deck_present.h"
#include "ui/deck_presenter.h"
#include "ui/deck_theme.h"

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
int timeouts_logged;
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
    volatile uint32_t late;            // strips that were not full when the panel began to show them
    volatile uint32_t shown_wrong;     // ... and may not have been full where the panel was, see strip_filled()
    volatile uint32_t max_us;          // set back by the log
    volatile int32_t least_left_us;    // set back by the log: the least time left before the panel needed the strip
} fill_stat[2] = {{0, 0, 0, 0, 0, INT32_MAX}, {0, 0, 0, 0, 0, INT32_MAX}};
volatile uint32_t frames;
volatile uint32_t slips;  // the driver restarted a frame: the picture jumped
volatile uint32_t last_slip_ms;
int expected_px;
constexpr uint32_t kCyclesPerUs = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
constexpr uint32_t kStripCycles = kStripUs * kCyclesPerUs;
volatile uint32_t strip_cycles = kStripCycles;  // twice as long once the CPU has to copy (see cpu_fallback)
uint32_t strip_due;  // cycle count at which the interrupt for this strip should have come

volatile uint32_t lost;         // interrupts that did not come (two in one): the rest of that frame was 20 lines off or more
volatile uint32_t last_lost_ms, wait_max_us;  // the longest an interrupt for a strip was held back
volatile uint32_t write_back_max_us;
#if DECKPULT_PERF
volatile uint32_t rows_checked, rows_wrong;  // rows in internal RAM compared with what the CPU makes of the same scene
#endif

TaskHandle_t pres_task;

// ---- One strip -------------------------------------------------------------------------------------------------------

struct Strip {
    uint32_t t0;    // cycle count when it was asked for
    uint32_t due;   // ... and when that should have been
    uint16_t *out;
    int pos_px, len_px;
    bool moving, last;
} strip;  // the one being filled, or the last one that was

// `safe_us`: how long after the panel began with this strip the copy may still end without being overtaken. The copy
// runs from top to bottom like the panel. If the first k of n equal pieces had arrived when the panel began, it comes to
// the next one k/n strips later; one piece is left as a margin.
void IRAM_ATTR strip_filled(int32_t safe_us) {
    uint32_t t1 = esp_cpu_get_cycle_count();
    FillStat &st = fill_stat[strip.moving];
    uint32_t us = (t1 - strip.t0) / kCyclesPerUs;
    st.strips = st.strips + 1;
    st.sum_us = st.sum_us + us;
    if (us > st.max_us) st.max_us = us;
    if (strip.pos_px >= 2 * strip.len_px) {  // the first two have the blanking as well
        int32_t left = (int32_t)(strip_cycles - (t1 - strip.due)) / (int32_t)kCyclesPerUs;
        if (left < st.least_left_us) st.least_left_us = left;
        if (left < 0) st.late = st.late + 1;
        if (left < -safe_us) st.shown_wrong = st.shown_wrong + 1;
    }
}

bool IRAM_ATTR frame_filled() {
    BaseType_t woken = pdFALSE;
    frames = frames + 1;
    xSemaphoreGiveFromISR(frame_done, &woken);
    return woken == pdTRUE;
}

// ---- Copy by the CPU, when there is no DMA channel or it fails ----

// Reads ahead into the cache while the CPU copies what is there already. One region at a time; if the last one is still
// loading, this one is left to the copy itself.
inline void IRAM_ATTR read_ahead(const uint16_t *from, uint32_t bytes) {
    if (!Cache_DCache_Preload_Done()) return;
    uint32_t a = reinterpret_cast<uint32_t>(from) & ~31u;
    Cache_Start_DCache_Preload(a, (reinterpret_cast<uint32_t>(from) + bytes - a + 31u) & ~31u, 0);
}

constexpr int kStepPx = 2048;  // 4 KB

void IRAM_ATTR cpu_copy() {
    if (shown_scene.moving) {
        deck_pres_compose(&shown_scene.f, strip.out, strip.pos_px / kW, strip.len_px / kW);
        return;
    }
    const uint16_t *from = shown_scene.fb + strip.pos_px;
    for (int done = 0; done < strip.len_px; done += kStepPx) {
        int n = strip.len_px - done < kStepPx ? strip.len_px - done : kStepPx;
        int left = strip.len_px - done - n;
        if (left > 0) read_ahead(from + done + n, (left < kStepPx ? left : kStepPx) * 2);
        memcpy(strip.out + done, from + done, n * 2);
    }
}

// ---- Copy by DMA ----

constexpr int kDescBytes = 4032;  // a multiple of the 64-byte burst below the 4095 a descriptor can take
constexpr int kInDescs = (bounce_lines() * kW * 2 + kDescBytes - 1) / kDescBytes;
constexpr int32_t kPieceUs = kStripUs * kDescBytes / (bounce_lines() * kW * 2);  // the panel shows one in this time
constexpr int kOutDescs = bounce_lines() * DECK_PRES_PIECES;
constexpr uint32_t kDmaWaitCycles = 2 * kStripCycles;
constexpr uint32_t kDmaFailures = 20;

struct CopyDma {
    gdma_channel_handle_t tx, rx;
    dma_descriptor_t *out_desc, *in_desc;  // internal RAM
    uint16_t *background;                  // one row, PSRAM
    volatile bool busy;
    volatile uint32_t failures, failures_in_a_row;  // did not finish in time
} dma;
volatile uint32_t deadline_us;  // when the panel begins with the strip being filled (esp_timer time, the same on both cores)
bool dma_ready;
volatile bool dma_wanted;  // taken over at the start of a frame
bool dma_on;               // interrupt only: this frame is copied by DMA

// The hardware hands each descriptor back (owner bit) when its piece has arrived.
inline bool IRAM_ATTR dma_arrived() {
    const dma_descriptor_t *last = dma.in_desc;
    while (last->next) last = last->next;
    return !(*reinterpret_cast<const volatile uint32_t *>(last) >> 31);
}

bool IRAM_ATTR on_dma_done(gdma_channel_handle_t, gdma_event_data_t *, void *) {
    // This may be the late interrupt of a copy that dma_finish_last() has seen end already, with the next one running.
    if (!dma.busy || !dma_arrived()) return false;
    dma.busy = false;
    dma.failures_in_a_row = 0;
    strip_filled(kPieceUs);
    return strip.last && frame_filled();
}

// Joined with the piece before it when it continues there.
inline int IRAM_ATTR add_piece(int n, const uint16_t *from, uint32_t bytes) {
    while (bytes) {
        dma_descriptor_t *d = &dma.out_desc[n - 1];
        uint32_t have = n ? d->dw0.length : 0;
        if (n && have < kDescBytes && static_cast<const uint8_t *>(d->buffer) + have == reinterpret_cast<const uint8_t *>(from)) {
            uint32_t add = kDescBytes - have < bytes ? kDescBytes - have : bytes;
            d->dw0.length = d->dw0.size = have + add;
            from += add / 2;
            bytes -= add;
            continue;
        }
        if (n == kOutDescs) return n;  // cannot happen: DECK_PRES_PIECES per row are enough
        uint32_t add = bytes < kDescBytes ? bytes : kDescBytes;
        d = &dma.out_desc[n];
        d->dw0 = {};
        d->dw0.size = d->dw0.length = add;
        d->dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
        d->buffer = const_cast<uint16_t *>(from);
        d->next = nullptr;
        if (n) dma.out_desc[n - 1].next = d;
        n++;
        from += add / 2;
        bytes -= add;
    }
    return n;
}

void IRAM_ATTR dma_copy() {
    int n = 0;
    if (shown_scene.moving) {
        deck_pres_piece_t piece[DECK_PRES_PIECES];
        for (int32_t y = strip.pos_px / kW, end = y + strip.len_px / kW; y < end; y++) {
            int count = deck_pres_pieces(&shown_scene.f, y, piece);
            for (int i = 0; i < count; i++) n = add_piece(n, piece[i].src ? piece[i].src : dma.background, piece[i].px * 2);
        }
    } else {
        n = add_piece(n, shown_scene.fb + strip.pos_px, strip.len_px * 2);
    }
    dma.out_desc[n - 1].dw0.suc_eof = 1;
    int left = strip.len_px * 2;
    uint8_t *to = reinterpret_cast<uint8_t *>(strip.out);
    for (int i = 0; left > 0; i++) {
        dma_descriptor_t *d = &dma.in_desc[i];
        int bytes = left < kDescBytes ? left : kDescBytes;
        d->dw0 = {};
        d->dw0.size = bytes;
        d->dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
        d->buffer = to;
        left -= bytes;
        to += bytes;
        d->next = left > 0 ? d + 1 : nullptr;
    }
    deadline_us = (uint32_t)esp_timer_get_time() +
                  (int32_t)(strip.due + kStripCycles - esp_cpu_get_cycle_count()) / (int32_t)kCyclesPerUs;
    __asm__ __volatile__("memw" ::: "memory");  // the lists are in memory before anything looks at them
    dma.busy = true;
    gdma_reset(dma.rx);
    gdma_reset(dma.tx);
    gdma_start(dma.rx, reinterpret_cast<intptr_t>(dma.in_desc));
    gdma_start(dma.tx, reinterpret_cast<intptr_t>(dma.out_desc));
}

// The end of the last copy, whose interrupt cannot come while this one runs.
bool IRAM_ATTR dma_finish_last() {
    if (!dma.busy) return false;
    uint32_t t = esp_cpu_get_cycle_count();
    // The panel begins with this strip now, or did so a moment ago. If that is longer than a piece takes, nothing is sure.
    int arrived = 0;
    if ((int32_t)(t - strip.due - kStripCycles) < (int32_t)(kPieceUs * kCyclesPerUs)) {
        for (const dma_descriptor_t *d = dma.in_desc; d && !(*reinterpret_cast<const volatile uint32_t *>(d) >> 31); d = d->next)
            arrived++;
    }
    bool done;
    while (!(done = dma_arrived()) && esp_cpu_get_cycle_count() - t < kDmaWaitCycles) {
    }
    dma.busy = false;
    if (done) {
        dma.failures_in_a_row = 0;
    } else {
        gdma_stop(dma.tx);
        gdma_stop(dma.rx);
        dma.failures = dma.failures + 1;
        dma.failures_in_a_row = dma.failures_in_a_row + 1;
        if (dma.failures_in_a_row >= kDmaFailures) dma_wanted = false;  // a slow picture is better than none
    }
    strip_filled(done && arrived ? (arrived - 1) * kPieceUs : 0);
    return strip.last && frame_filled();
}

esp_err_t dma_create() {
    constexpr uint32_t kDmaRam = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL;
    dma.out_desc = static_cast<dma_descriptor_t *>(heap_caps_aligned_calloc(4, kOutDescs, sizeof(dma_descriptor_t), kDmaRam));
    dma.in_desc = static_cast<dma_descriptor_t *>(heap_caps_aligned_calloc(4, kInDescs, sizeof(dma_descriptor_t), kDmaRam));
    dma.background = static_cast<uint16_t *>(heap_caps_aligned_alloc(64, kW * 2, MALLOC_CAP_SPIRAM));
    if (!dma.out_desc || !dma.in_desc || !dma.background) return ESP_ERR_NO_MEM;

    gdma_channel_alloc_config_t tx = {};
    tx.direction = GDMA_CHANNEL_DIRECTION_TX;
    tx.flags.reserve_sibling = 1;  // memory to memory needs both halves of one pair
    HW_TRY(gdma_new_ahb_channel(&tx, &dma.tx), "display: DMA channel (read)");
    gdma_channel_alloc_config_t rx = {};
    rx.direction = GDMA_CHANNEL_DIRECTION_RX;
    rx.sibling_chan = dma.tx;
    HW_TRY(gdma_new_ahb_channel(&rx, &dma.rx), "display: DMA channel (write)");
    gdma_trigger_t trigger = GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_M2M, 0);
    uint32_t free_ids = 0;
    HW_TRY(gdma_get_free_m2m_trig_id_mask(dma.tx, &free_ids), "display: DMA trigger");
    if (!free_ids) return ESP_ERR_NOT_FOUND;
    trigger.instance_id = __builtin_ctz(free_ids);
    HW_TRY(gdma_connect(dma.rx, trigger), "display: DMA connect (write)");
    HW_TRY(gdma_connect(dma.tx, trigger), "display: DMA connect (read)");
    gdma_strategy_config_t strategy = {};
    strategy.eof_till_data_popped = true;
    HW_TRY(gdma_apply_strategy(dma.tx, &strategy), "display: DMA strategy (read)");
    HW_TRY(gdma_apply_strategy(dma.rx, &strategy), "display: DMA strategy (write)");
    gdma_transfer_config_t transfer = {};
    transfer.max_data_burst_size = 64;
    transfer.access_ext_mem = true;
    HW_TRY(gdma_config_transfer(dma.tx, &transfer), "display: DMA transfer (read)");
    HW_TRY(gdma_config_transfer(dma.rx, &transfer), "display: DMA transfer (write)");
    gdma_rx_event_callbacks_t cbs = {};
    cbs.on_recv_eof = on_dma_done;
    HW_TRY(gdma_register_rx_event_callbacks(dma.rx, &cbs, nullptr), "display: DMA callback");
    dma_ready = true;
    dma_wanted = true;
    return ESP_OK;
}

// ---- Core 1 makes way ----

constexpr int32_t kCleanPieceUs = 52;    // one of the kInDescs pieces with nothing else going on (measured: 554 us for 11)
constexpr int32_t kGuardMarginUs = 40;
constexpr uint32_t kGuardMinUs = 20, kGuardPollUs = 50;
volatile uint32_t holds, held_us;  // only grow

// The time left minus what the rest of the copy needs. If the copy did not move on at all, that is when to look again.
bool IRAM_ATTR on_guard(gptimer_handle_t timer, const gptimer_alarm_event_data_t *, void *) {
    if (!dma_wanted) return false;  // given up for good: no next alarm
    uint32_t now = (uint32_t)esp_timer_get_time(), deadline = deadline_us;
    int32_t left = (int32_t)(deadline - now), wait = kGuardPollUs;
    if (dma.busy) {
        int missing = kInDescs;
        for (const dma_descriptor_t *d = dma.in_desc; d && !(*reinterpret_cast<const volatile uint32_t *>(d) >> 31); d = d->next)
            missing--;
        wait = left - missing * kCleanPieceUs - kGuardMarginUs;
        if (wait <= 0) {
            // Nothing here may touch flash or PSRAM.
            uint32_t t = now;
            while (dma.busy && deadline_us == deadline && !dma_arrived() && t - now < kStripUs) t = (uint32_t)esp_timer_get_time();
            holds = holds + 1;
            held_us = held_us + (t - now);
            left = (int32_t)(deadline - t);
            wait = kGuardPollUs;
        }
    }
    // The next strip is asked for when the panel begins with this one (between frames a little later: then this polls).
    if (!dma.busy && left > 0 && left <= 2 * (int32_t)kStripUs) wait = left + (int32_t)kStripUs - kInDescs * kCleanPieceUs - kGuardMarginUs;
    if (wait < (int32_t)kGuardMinUs) wait = kGuardMinUs;
    if (wait > (int32_t)kStripUs) wait = kStripUs;
    uint64_t count = 0;
    gptimer_get_raw_count(timer, &count);
    gptimer_alarm_config_t alarm = {};
    alarm.alarm_count = count + wait;
    gptimer_set_alarm_action(timer, &alarm);
    return false;
}

// To be called on core 1: the interrupt comes on the core that installs it.
esp_err_t guard_create() {
    if (!dma_ready) return ESP_OK;
    if (xPortGetCoreID() != 1) return ESP_ERR_INVALID_STATE;
    gptimer_config_t cfg = {};
    cfg.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    cfg.direction = GPTIMER_COUNT_UP;
    cfg.resolution_hz = 1000000;
    cfg.intr_priority = 2;  // above USB, touch and the tick
    gptimer_handle_t timer;
    HW_TRY(gptimer_new_timer(&cfg, &timer), "display: guard timer");
    gptimer_event_callbacks_t cbs = {};
    cbs.on_alarm = on_guard;
    HW_TRY(gptimer_register_event_callbacks(timer, &cbs, nullptr), "display: guard callback");
    gptimer_alarm_config_t alarm = {};
    alarm.alarm_count = 1000;
    HW_TRY(gptimer_set_alarm_action(timer, &alarm), "display: guard alarm");
    HW_TRY(gptimer_enable(timer), "display: guard enable");
    return gptimer_start(timer);
}

// What the CPU has written so far reaches the memory. Any part of a line at the edges is written back too, which is safe.
void write_back(const void *from, size_t bytes) {
    if (!dma_ready) return;
    // In small pieces: interrupts wait for the whole call, on_guard() too. 16 KB took up to 0.5 ms.
    uint8_t *p = static_cast<uint8_t *>(const_cast<void *>(from));
    while (bytes) {
        size_t n = bytes < 2048 ? bytes : 2048;
        int64_t t = esp_timer_get_time();
        esp_cache_msync(p, n, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
        uint32_t us = (uint32_t)(esp_timer_get_time() - t);
        if (us > write_back_max_us) write_back_max_us = us;
        p += n;
        bytes -= n;
    }
}

#if DECKPULT_PERF
// Compares one row of the last strip with what the CPU makes of the same scene: a missing write-back, a wrong piece or a
// copy that did not end shows here. The last strip of a frame is left out, its source may be drawn into already.
void IRAM_ATTR check_last_strip() {
    static uint16_t want[kW];
    static uint32_t turn;
    if (!strip.out || !dma_on || strip.last) return;
    int32_t r = turn++ % (strip.len_px / kW), y = strip.pos_px / kW + r;
    if (shown_scene.moving) deck_pres_compose(&shown_scene.f, want, y, 1);
    else memcpy(want, shown_scene.fb + y * kW, sizeof want);
    rows_checked = rows_checked + 1;
    if (memcmp(want, strip.out + r * kW, sizeof want)) rows_wrong = rows_wrong + 1;
}
#endif

#if DECKPULT_PERF
// How fast can one strip come from PSRAM with nothing else going on? Before the panel starts, so nobody waits for it.
void copy_bench() {
    constexpr int kPx = bounce_lines() * kW;
    uint16_t *to = static_cast<uint16_t *>(heap_caps_aligned_alloc(64, kPx * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (!to) {
        deck_log("display: bench: no internal RAM");
        return;
    }
    auto run = [&](const char *what) {
        uint32_t best = UINT32_MAX, sum = 0;
        for (int i = 0; i < 16; i++) {
            strip = {esp_cpu_get_cycle_count(), 0, to, (i % (kH / bounce_lines())) * kPx, kPx, shown_scene.moving, false};
            uint32_t t = esp_cpu_get_cycle_count();
            dma_copy();
            while (!dma_arrived() && esp_cpu_get_cycle_count() - t < 20 * kStripCycles) {
            }
            t = (esp_cpu_get_cycle_count() - t) / kCyclesPerUs;
            if (!dma_arrived()) {
                gdma_stop(dma.tx);
                gdma_stop(dma.rx);
            }
            dma.busy = false;
            sum += t;
            if (t < best) best = t;
        }
        deck_log("display: bench: %s: strip best %lu, average %lu us (%lu KB/ms)", what, (unsigned long)best,
                 (unsigned long)(sum / 16), (unsigned long)(kPx * 2 / 1024 * 1000 / (sum / 16 ? sum / 16 : 1)));
    };
    Scene keep = shown_scene;
    for (uint32_t burst : {16u, 32u, 64u}) {
        gdma_transfer_config_t transfer = {};
        transfer.max_data_burst_size = burst;
        transfer.access_ext_mem = true;
        if (gdma_config_transfer(dma.tx, &transfer) != ESP_OK) continue;
        char what[40];
        snprintf(what, sizeof what, "whole rows, burst %lu", (unsigned long)burst);
        shown_scene = {};
        shown_scene.fb = frame[0];
        run(what);
    }
    for (int32_t tx : {-512, -300, -302}) {  // the seam on a 64-byte border, on 8 bytes, on 4 bytes
        deck_pres_frame_t f = {};
        f.src[0] = frame[0];
        f.src[1] = frame[1];
        f.w = kW;
        f.h = kH;
        f.alpha1 = 255;
        f.tx[0] = tx;
        f.tx[1] = kW + tx;
        shown_scene.moving = true;
        shown_scene.f = f;
        char what[40];
        snprintf(what, sizeof what, "two pictures, seam at %ld", (long)(kW + tx));
        run(what);
    }
    shown_scene = keep;
    strip = {};
    heap_caps_free(to);
}
#endif

// ---- The panel asks ----

constexpr int kPresLead = 5;  // strips before the end of a frame: time for the presenter to work out the next position

// Before every frame the driver starts its DMA again with the first buffer, and fills the first two buffers itself if that
// has not happened yet. Then it sends the first one at once, so that one must be complete when fill_strip() returns.
bool restarting;

bool IRAM_ATTR on_vsync(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
    int two = 2 * strip.len_px;
    if (expected_px < two) {
        lost = lost + (two - expected_px) / strip.len_px;
        last_lost_ms = (uint32_t)(esp_timer_get_time() / 1000);
    }
    restarting = expected_px != two;
    return false;
}

bool IRAM_ATTR fill_strip(esp_lcd_panel_handle_t, void *buffer, int pos_px, int len_bytes, void *) {
    uint32_t t0 = esp_cpu_get_cycle_count();
    bool woken = dma_finish_last();
#if DECKPULT_PERF
    check_last_strip();
#endif
    int len_px = len_bytes / 2;

    // The driver picks the buffer by counting its interrupts; some versions never start that count again and stay wrong
    // after a lost one. A frame always starts with the first buffer, so the position says which one is free. The first two
    // calls bring the buffers in order.
    static uint16_t *bounce[2];
    int which = (pos_px / len_px) & 1;
    if (!bounce[which]) bounce[which] = static_cast<uint16_t *>(buffer);

    if (pos_px != expected_px) {
        slips = slips + 1;
        last_slip_ms = (uint32_t)(esp_timer_get_time() / 1000);
    }
    expected_px = pos_px + len_px >= kW * kH ? 0 : pos_px + len_px;
    // The interrupts of a frame come at equal distances, except across the blanking between frames (third strip: two are
    // always filled ahead). An early one corrects the clock; a late one has less time left.
    strip_due += strip_cycles;
    if (pos_px == 2 * len_px || (int32_t)(t0 - strip_due) < 0) strip_due = t0;
    if (pos_px > 2 * len_px && (t0 - strip_due) / kCyclesPerUs > wait_max_us) wait_max_us = (t0 - strip_due) / kCyclesPerUs;

    if (pos_px == 0) {
        portENTER_CRITICAL_ISR(&mux);
        shown_scene = next_scene;
        shown_moving = shown_scene.moving;
        portEXIT_CRITICAL_ISR(&mux);
        if (dma_on != dma_wanted) {
            dma_on = dma_wanted;
            for (FillStat &st : fill_stat) {
                st.max_us = 0;
                st.least_left_us = INT32_MAX;
            }
        }
    }
    if (pos_px == kW * kH - kPresLead * len_px && pres_task) {
        BaseType_t task = pdFALSE;
        vTaskNotifyGiveFromISR(pres_task, &task);
        if (task) woken = true;
    }
    strip = {t0, strip_due, bounce[which], pos_px, len_px, shown_scene.moving, expected_px == 0};
    if (dma_on) {
        dma_copy();
        if (restarting && pos_px == 0 && dma_finish_last()) woken = true;
    } else {
        cpu_copy();
        strip_filled(0);
        if (strip.last && frame_filled()) woken = true;
    }
    return woken;
}

void show_front() {
    write_back(frame[front], kFrameBytes);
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
        uint32_t strips = fill_stat[0].strips + fill_stat[1].strips;
        if (xSemaphoreTake(frame_done, pdMS_TO_TICKS(100)) != pdTRUE && timeouts_logged < 5) {
            timeouts_logged++;
            deck_log("display: no full frame within 100 ms, only %lu strips (interrupts held back?)",
                     (unsigned long)(fill_stat[0].strips + fill_stat[1].strips - strips));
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
                     now.new_slot >= 0 ? pic[now.new_slot] : nullptr, deck_theme_bg565());
    if (f.window) {  // the page is uncovered instead of growing: copying rows is all the interrupt can do
        deck_pres_window_plain(&f);
        f.alpha1 = 255;
    }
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
    write_back(pic[slot] + to.y1 * kW, (size_t)(to.y2 - to.y1 + 1) * kW * 2);
}

void pres_pic_from_screen(int slot, int piece, int pieces) {
    if (slot < 0 || slot >= kPicSlots || pieces <= 0 || piece < 0 || piece >= pieces) return;
    int32_t y0 = kH * piece / pieces, y1 = kH * (piece + 1) / pieces;
    memcpy(pic[slot] + y0 * kW, frame[front] + y0 * kW, (size_t)(y1 - y0) * kW * 2);
    write_back(pic[slot] + y0 * kW, (size_t)(y1 - y0) * kW * 2);
}

// One line for what the interrupt has measured since the last line of this kind.
void log_fill(int kind, const char *what) {
    static uint32_t strips0[2], sum0[2], late0[2], wrong0[2], slips0;
    FillStat &st = fill_stat[kind];
    uint32_t n = st.strips - strips0[kind], sum = st.sum_us - sum0[kind], late = st.late - late0[kind];
    uint32_t wrong = st.shown_wrong - wrong0[kind];
    uint32_t max = st.max_us, slipped = slips - slips0;
    int32_t left = st.least_left_us;
    strips0[kind] += n;
    sum0[kind] += sum;
    late0[kind] += late;
    wrong0[kind] += wrong;
    slips0 += slipped;
    st.max_us = 0;
    st.least_left_us = INT32_MAX;
    if (!n) return;
    deck_log("display: %s, by %s: strip %lu us on average, %lu at most, of %lu; least time left %ld us, %lu of %lu late, "
             "%lu perhaps seen; %lu slips",
             what, dma_on ? "DMA" : "CPU", (unsigned long)(sum / n), (unsigned long)max, (unsigned long)(strip_cycles / kCyclesPerUs),
             (long)left, (unsigned long)late, (unsigned long)n, (unsigned long)wrong, (unsigned long)slipped);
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
    deck_log("display: since start: %lu frames, %lu slips (last at %lu ms), %lu interrupts lost (last at %lu ms)",
             (unsigned long)frames, (unsigned long)slips, (unsigned long)last_slip_ms, (unsigned long)lost,
             (unsigned long)last_lost_ms);
    static uint32_t holds0, held0;
    uint32_t h = holds, us = held_us;
    deck_log("display: held back at most %lu us, %lu DMA failures; write-back at most %lu us; core 1 made way %lu times, %lu ms",
             (unsigned long)wait_max_us, (unsigned long)dma.failures, (unsigned long)write_back_max_us,
             (unsigned long)(h - holds0), (unsigned long)((us - held0) / 1000));
    holds0 = h;
    held0 = us;
    wait_max_us = 0;
    write_back_max_us = 0;
#if DECKPULT_PERF
    deck_log("display: self-test: %lu rows checked, %lu wrong", (unsigned long)rows_checked, (unsigned long)rows_wrong);
#endif
}

// The row that is copied where neither page is, in the colour of the theme.
void fill_background() {
    for (int32_t x = 0; x < kW; x++) dma.background[x] = deck_theme_bg565();
    write_back(dma.background, kW * 2);
}

void pres_start(int old_slot, const deck_pres_view_t *view) {
    if (ps.active) return;
    if (dma.background && dma.background[0] != deck_theme_bg565()) fill_background();  // nothing reads it now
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

// Without DMA the CPU copies in the panel's interrupt. A strip can take longer than the panel shows it, and then core 0 gets
// to nothing else until its watchdog resets the board. Half the pixel clock leaves it time: half the frames, but a picture.
constexpr uint32_t kSlowPclkHz = board::kRgbPclkHz / 2;

// On core 1 (LVGL): core 0 may have no time left.
void cpu_fallback(lv_timer_t *timer) {
#if DECKPULT_TEST_CPU_COPY
    if (dma_wanted && esp_timer_get_time() > 30000000) {
        deck_log("display: self-test: DMA given up on purpose");
        dma_wanted = false;
    }
#endif
    if (dma_wanted) return;
    esp_err_t err = esp_lcd_rgb_panel_set_pclk(panel, kSlowPclkHz);  // from the next frame on
    if (err == ESP_OK) strip_cycles = 2 * kStripCycles;
    deck_log("ERROR: display: the CPU copies the frames, DMA failed %lu times; pixel clock now %lu Hz (%s)",
             (unsigned long)dma.failures, (unsigned long)kSlowPclkHz, esp_err_to_name(err));
    lv_timer_delete(timer);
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
    cbs.on_vsync = on_vsync;
    HW_TRY(esp_lcd_rgb_panel_register_event_callbacks(panel, &cbs, nullptr), "display: RGB callbacks");
    if (dma_create() == ESP_OK) {
        fill_background();
        for (uint16_t *f : frame) write_back(f, kFrameBytes);
#if DECKPULT_PERF
        copy_bench();
        for (FillStat &st : fill_stat) st = FillStat{0, 0, 0, 0, 0, INT32_MAX};
#endif
    } else {
        deck_log("display: no DMA for the frames, the CPU copies them");
        HW_TRY(esp_lcd_rgb_panel_set_pclk(panel, kSlowPclkHz), "display: slower pixel clock");
        strip_cycles = 2 * kStripCycles;
    }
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
    if (guard_create() != ESP_OK) deck_log("display: core 1 does not make way for the panel, strips may come late");

    lv_display_t *display = lv_display_create(kW, kH);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);  // parallel bus: no byte order to swap
    lv_display_set_buffers(display, frame[!front], frame[front], kFrameBytes, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_add_event_cb(display, resolution_cb, LV_EVENT_RESOLUTION_CHANGED, nullptr);
    lv_display_add_event_cb(display, inval_cb, LV_EVENT_INVALIDATE_AREA, nullptr);
    lv_display_add_event_cb(display, inval_cb, LV_EVENT_REFR_READY, nullptr);
    lv_display_set_flush_cb(display, flush_cb);
    the_display = display;
    presenter_init();
    if (dma_ready) lv_timer_create(cpu_fallback, 100, nullptr);

    deck_log("display: RGB %dx%d, pixel clock %lu Hz, 2 frame buffers in PSRAM, %ld-line bounce buffer (%lu us)", (int)kW,
             (int)kH, (unsigned long)board::kRgbPclkHz, (long)bounce_lines(), (unsigned long)kStripUs);
    *out = display;
    return ESP_OK;
}

bool display_frame_shown() { return frame_shown; }

const deck_presenter_ops_t *display_presenter() { return pres_task ? &kPresOps : nullptr; }

}  // namespace hw
