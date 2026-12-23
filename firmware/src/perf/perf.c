// Swipe/animation performance instrumentation: see perf.h. Compiles to nothing unless DECKPULT_PERF=1.
//
// One log line per gesture (press ... until the settle animation ends, or 800 ms after release; a tap, drag=0, until the
// next touch):
//   PERF g=<n> rot=<turns> drag=<0|1> fr=<frames> per=<avg>/<p95>/<max> miss=<vsyncs> stall50=<n>
//        lat=<first moved sample -> first frame shown>/<drag recognised -> first frame shown> (ms)
//        rnd=<avg>/<max> cpy=<avg>/<max> te=<avg>/<max> xf=<avg>/<max>   (per frame, ms)
//        cap=<count>/<total>/<max> reb=<count>/<total>/<max>              (ms; page snapshots, build_page)
//        sink hid=<n> key=<n> enc=<n>                                      (cumulative, nothing was sent)
// Definitions:
//   per    = time between two consecutive "last strip reached the panel" instants from the drag start on (LVGL frames
//            and presenter frames alike; presenter frame: DMA completion of its last strip).
//   miss   = sum over intervals of (round(interval / TE period) - 1): vsyncs that passed without a new frame.
//   rnd    = REFR_START..REFR_READY minus everything in flush_cb: LVGL drawing only.
//   cpy    = flush_cb minus TE wait minus stream: rotate/copy of LVGL strips into the PSRAM panel framebuffer.
//   te     = waiting for the panel's TE pulse; xf = streaming the dirty rows after TE (PSRAM -> DMA buf -> SPI).
//   Presenter frames count with rnd=0, te=0, cpy=compose time of the strips, xf=TE edge .. last DMA completion. pf= is
//   the number of presenter frames since boot, stk= the presenter task's free stack bytes (high-water mark).
#include "perf.h"

#if DECKPULT_PERF

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_timer.h"
#include "hw/log.h"

#ifndef DECKPULT_PERF_SCRIPT
#define DECKPULT_PERF_SCRIPT 1  // 0: only measure real fingers
#endif

#define MAX_FRAMES 256
#define BOOT_REPORT_MS 6000
#define SCRIPT_START_MS 9000
#define GESTURE_TIMEOUT_US 800000u

typedef struct {
    uint32_t sum, max;
    uint32_t n;
} stat_t;

static void stat_add(stat_t *s, uint32_t v) {
    s->sum += v;
    s->n++;
    if (v > s->max) s->max = v;
}

// ---- boot facts -------------------------------------------------------------------------------------------------------
static volatile uint32_t te_count;
static volatile uint32_t te_first_us, te_last_us;
static uint32_t te_period_us;  // measured, 0 = unknown
static int spi_req_hz, spi_act_hz;
static bool boot_reported;

uint32_t perf_now_us(void) { return (uint32_t)esp_timer_get_time(); }

void IRAM_ATTR perf_te_edge(void) {
    uint32_t t = (uint32_t)esp_timer_get_time();
    if (te_count == 0) te_first_us = t;
    te_last_us = t;
    te_count++;
}

void perf_set_spi_hz(int requested, int actual) {
    spi_req_hz = requested;
    spi_act_hz = actual;
}

// ---- gesture state ------------------------------------------------------------------------------------------------------
static bool g_active, g_released, g_drag;
static uint32_t g_seq;
static uint32_t g_t_release;
static uint32_t g_t_move, g_t_drag;       // 0 = not yet
static bool g_lat_move_done, g_lat_drag_done;
static uint32_t g_lat_move_us, g_lat_drag_us;
static uint32_t frames[MAX_FRAMES];
static uint16_t nframes;
static stat_t st_rnd, st_cpy, st_te, st_xf, st_cap, st_reb;
static int g_rot_turns;

// per frame
static uint32_t f_refr_start, f_shown, f_flush_us, f_te_us, f_xf_us;
static uint32_t span_t0[8];

// Presenter frames come from core 0 through a single-producer / single-consumer ring.
typedef struct {
    uint32_t shown_us, frame_us, compose_us;
} pres_rec_t;
#define PRES_RING 64
static pres_rec_t pres_ring[PRES_RING];
static volatile uint32_t pres_head, pres_tail;
static volatile uint32_t pres_stack_free;
static volatile bool g_presenting;
static uint32_t pres_frames_total;

static uint32_t sink_hid, sink_key, sink_enc;
void perf_pres_frame(uint32_t shown_us, uint32_t frame_us, uint32_t compose_us, uint32_t stack_free) {
    uint32_t h = pres_head;
    if (h - pres_tail >= PRES_RING) return;  // loop task is not draining: drop
    pres_ring[h % PRES_RING] = (pres_rec_t){shown_us, frame_us, compose_us};
    pres_stack_free = stack_free;
    __sync_synchronize();
    pres_head = h + 1;
}

void perf_set_presenting(bool on) { g_presenting = on; }

void perf_count_hid(void) { sink_hid++; }
void perf_count_key_event(void) { sink_key++; }
void perf_count_encoder_event(void) { sink_enc++; }

static void gesture_reset(void) {
    g_active = true;
    g_released = false;
    g_drag = false;
    g_t_move = g_t_drag = 0;
    g_lat_move_done = g_lat_drag_done = false;
    g_lat_move_us = g_lat_drag_us = 0;
    nframes = 0;
    memset(&st_rnd, 0, sizeof(st_rnd));
    memset(&st_cpy, 0, sizeof(st_cpy));
    memset(&st_te, 0, sizeof(st_te));
    memset(&st_xf, 0, sizeof(st_xf));
    memset(&st_cap, 0, sizeof(st_cap));
    memset(&st_reb, 0, sizeof(st_reb));
}

// "12.3" from microseconds, without float printf.
static void fmt_ms(char *out, size_t cap, uint32_t us) {
    snprintf(out, cap, "%lu.%lu", (unsigned long)(us / 1000), (unsigned long)((us % 1000) / 100));
}
#define MS(var, us) char var[16]; fmt_ms(var, sizeof(var), (us))

static uint32_t avg(const stat_t *s) { return s->n ? s->sum / s->n : 0; }

static void boot_report(void);
static void pres_drain(void);
static void gesture_close(void) {
    pres_drain();
    if (!g_active) return;
    g_active = false;
    if (nframes == 0 && !g_drag) return;  // a plain tap with no animation: nothing to report

    uint32_t period = te_period_us ? te_period_us : 16667;
    uint32_t iv[MAX_FRAMES];
    uint32_t n = nframes > 1 ? (uint32_t)nframes - 1 : 0;
    uint32_t isum = 0, imax = 0, miss = 0, stall = 0;
    for (uint32_t i = 0; i < n; i++) {
        iv[i] = frames[i + 1] - frames[i];
        isum += iv[i];
        if (iv[i] > imax) imax = iv[i];
        if (iv[i] > 50000u) stall++;
        uint32_t k = (iv[i] + period / 2) / period;
        if (k > 1) miss += k - 1;
    }
    for (uint32_t i = 1; i < n; i++) {  // insertion sort for the percentile
        uint32_t v = iv[i], j = i;
        while (j > 0 && iv[j - 1] > v) {
            iv[j] = iv[j - 1];
            j--;
        }
        iv[j] = v;
    }
    uint32_t p95 = n ? iv[(n * 95 + 99) / 100 - 1] : 0;
    uint32_t pavg = n ? isum / n : 0;

    MS(a1, pavg); MS(a2, p95); MS(a3, imax);
    MS(l1, g_lat_move_us); MS(l2, g_lat_drag_us);
    MS(r1, avg(&st_rnd)); MS(r2, st_rnd.max);
    MS(c1, avg(&st_cpy)); MS(c2, st_cpy.max);
    MS(t1, avg(&st_te)); MS(t2, st_te.max);
    MS(x1, avg(&st_xf)); MS(x2, st_xf.max);
    MS(cs, st_cap.sum); MS(cm, st_cap.max);
    MS(rs, st_reb.sum); MS(rm, st_reb.max);
    deck_log("PERF g=%lu rot=%d drag=%d fr=%u pf=%lu stk=%lu per=%s/%s/%s miss=%lu stall50=%lu lat=%s/%s rnd=%s/%s cpy=%s/%s te=%s/%s "
             "xf=%s/%s cap=%lu/%s/%s reb=%lu/%s/%s sink hid=%lu key=%lu enc=%lu",
             (unsigned long)g_seq, g_rot_turns, g_drag ? 1 : 0, (unsigned)nframes, (unsigned long)pres_frames_total,
             (unsigned long)pres_stack_free, a1, a2, a3, (unsigned long)miss,
             (unsigned long)stall, g_lat_move_done ? l1 : "-", g_lat_drag_done ? l2 : "-", r1, r2, c1, c2, t1, t2, x1, x2,
             (unsigned long)st_cap.n, cs, cm, (unsigned long)st_reb.n, rs, rm, (unsigned long)sink_hid,
             (unsigned long)sink_key, (unsigned long)sink_enc);
    if (boot_reported && g_seq % 12 == 1) boot_report();
}

static void boot_report(void) {
    uint32_t n = te_count;
    // QSPI: 4 bits per clock; a full 320x480 RGB565 frame is 307200 bytes = 614400 clocks.
    uint32_t frame_us = spi_act_hz > 0 ? (uint32_t)(614400ull * 1000000ull / (uint32_t)spi_act_hz) : 0;
    MS(fx, frame_us);
    deck_log("PERF boot: SPI requested %d Hz, clock the driver computes %d Hz (ideal full frame %s ms); TE %lu edges, "
             "period %lu us (%lu.%lu Hz)",
             spi_req_hz, spi_act_hz, fx, (unsigned long)n, (unsigned long)te_period_us,
             (unsigned long)(te_period_us ? 1000000ul / te_period_us : 0),
             (unsigned long)(te_period_us ? (10000000ul / te_period_us) % 10 : 0));
    deck_log("PERF script %s, perf build: HID / KeyEvent / EncoderEvent sinks only count",
             DECKPULT_PERF_SCRIPT ? "on" : "off");
}

static void frame_note_latency(uint32_t shown) {
    if (g_t_move && !g_lat_move_done && (int32_t)(shown - g_t_move) >= 0) {
        g_lat_move_us = shown - g_t_move;
        g_lat_move_done = true;
    }
    if (g_t_drag && !g_lat_drag_done && (int32_t)(shown - g_t_drag) >= 0) {
        g_lat_drag_us = shown - g_t_drag;
        g_lat_drag_done = true;
    }
}

// Presenter frames waiting in the ring: they belong to the gesture while a drag/settle is on.
static void pres_drain(void) {
    while (pres_tail != pres_head) {
        pres_rec_t r = pres_ring[pres_tail % PRES_RING];
        __sync_synchronize();
        pres_tail++;
        pres_frames_total++;
        if (!g_active || !g_drag) continue;
        if (nframes < MAX_FRAMES) frames[nframes++] = r.shown_us;
        stat_add(&st_rnd, 0);
        stat_add(&st_cpy, r.compose_us);
        stat_add(&st_te, 0);
        stat_add(&st_xf, r.frame_us);
        frame_note_latency(r.shown_us);
    }
}

static void frame_finish(uint32_t t_ready) {
    if (!g_active || g_presenting) return;  // presenter frames come from the ring
    if (!g_drag && !f_xf_us) return;        // a tap: only refreshes that reached the panel
    if (nframes < MAX_FRAMES) frames[nframes++] = f_shown;
    uint32_t total = t_ready - f_refr_start;
    uint32_t inner = f_te_us + f_xf_us;
    uint32_t render = total > f_flush_us ? total - f_flush_us : 0;
    uint32_t copy = f_flush_us > inner ? f_flush_us - inner : 0;
    stat_add(&st_rnd, render);
    stat_add(&st_cpy, copy);
    stat_add(&st_te, f_te_us);
    stat_add(&st_xf, f_xf_us);
    frame_note_latency(f_shown);
}

void perf_event(perf_event_t ev) {
    pres_drain();
    uint32_t now = perf_now_us();
    switch (ev) {
        case PERF_EV_TOUCH_PRESS:
            gesture_close();
            g_seq++;
            gesture_reset();
            break;
        case PERF_EV_TOUCH_MOVE:
            if (g_active && !g_t_move) g_t_move = now;
            break;
        case PERF_EV_DRAG_START:
            if (g_active) {
                g_drag = true;
                if (!g_t_drag) g_t_drag = now;
            }
            break;
        case PERF_EV_RELEASE:
            if (g_active) {
                g_released = true;
                g_t_release = now;
            }
            break;
        case PERF_EV_SETTLE_DONE:
            if (g_active && g_released) gesture_close();
            break;
        case PERF_EV_REFR_START:
            f_refr_start = now;
            f_flush_us = f_te_us = f_xf_us = 0;
            break;
        case PERF_EV_FRAME_SHOWN: f_shown = now; break;
        case PERF_EV_REFR_READY: frame_finish(now); break;
    }
}

void perf_span_begin(perf_span_t span) { span_t0[span] = perf_now_us(); }

void perf_span_end(perf_span_t span) {
    uint32_t d = perf_now_us() - span_t0[span];
    switch (span) {
        case PERF_SPAN_TE_WAIT: f_te_us += d; break;
        case PERF_SPAN_XFER: f_xf_us += d; break;
        case PERF_SPAN_FLUSH: f_flush_us += d; break;
        case PERF_SPAN_CAPTURE:
            if (g_active) stat_add(&st_cap, d);
            break;
        case PERF_SPAN_REBUILD:
            if (g_active) stat_add(&st_reb, d);
            break;
    }
}

void perf_poll(void) {
    pres_drain();
    uint32_t now = perf_now_us();
    if (g_active && g_released && now - g_t_release > GESTURE_TIMEOUT_US) gesture_close();
    if (!boot_reported && now > BOOT_REPORT_MS * 1000u) {
        boot_reported = true;
        uint32_t n = te_count;
        if (n >= 3) te_period_us = (te_last_us - te_first_us) / (n - 1);
        boot_report();
    }
}

// ---- synthetic touch ---------------------------------------------------------------------------------------------------
// Waypoints: time (ms since press) and position along the page-changing axis in permille of its length. Linear between
// waypoints; the finger lifts at the last waypoint. The cross axis stays at the middle of the screen.
typedef struct {
    uint16_t t_ms;
    int16_t pos;
} wp_t;

static const wp_t g_slow[] = {{0, 800}, {40, 800}, {640, 250}, {700, 250}};        // slow drag, commits (55 %)
static const wp_t g_flick[] = {{0, 350}, {20, 350}, {100, 650}};                    // fast flick the other way
static const wp_t g_cancel[] = {{0, 500}, {30, 500}, {330, 340}, {480, 340}};       // 16 % and a stop: springs back
static const wp_t g_reverse[] = {{0, 500}, {30, 500}, {430, 250}, {930, 750}};      // direction reversal mid-drag
static const wp_t g_dbl_a[] = {{0, 700}, {20, 700}, {120, 300}};                    // two quick swipes in a row ...
static const wp_t g_dbl_b[] = {{0, 300}, {20, 300}, {120, 700}};                    // ... 120 ms after the first lifts

static const wp_t g_tap[] = {{0, 400}, {60, 400}};  // a key's press and spring-back (drag=0); the next touch ends the line

typedef struct {
    const wp_t *wp;
    uint8_t n;
    uint16_t gap_ms;  // pause after this gesture
} script_gesture_t;

// Not a touch: the first folder of the start page opens, and closes with "home" (lines with some 20 frames).
void deck_ui_perf_folder(bool open);
static const wp_t g_open[] = {{0, 0}}, g_close[] = {{0, 0}};

#define G(a, gap) {a, (uint8_t)(sizeof(a) / sizeof(a[0])), gap}
static const script_gesture_t k_script[] = {
    G(g_close, 1500), G(g_open, 1500), G(g_close, 1500),
    G(g_tap, 450), G(g_tap, 450), G(g_tap, 450), G(g_slow, 1500), G(g_flick, 1500), G(g_cancel, 1500), G(g_reverse, 1500), G(g_dbl_a, 120), G(g_dbl_b, 2500),
};
#define SCRIPT_LEN (sizeof(k_script) / sizeof(k_script[0]))

static uint8_t s_idx;
static bool s_running;       // finger is down in the script
static uint32_t s_t0_ms, s_gap_until_ms;

static int32_t wp_pos(const script_gesture_t *g, uint32_t t) {
    for (uint8_t i = 1; i < g->n; i++) {
        if (t <= g->wp[i].t_ms) {
            int32_t t0 = g->wp[i - 1].t_ms, t1 = g->wp[i].t_ms;
            int32_t p0 = g->wp[i - 1].pos, p1 = g->wp[i].pos;
            return t1 == t0 ? p1 : p0 + (p1 - p0) * ((int32_t)t - t0) / (t1 - t0);
        }
    }
    return g->wp[g->n - 1].pos;
}

int perf_touch_script(int rot_turns, int raw_w, int raw_h, int32_t *x, int32_t *y) {
#if DECKPULT_PERF_SCRIPT
    uint32_t now_ms = perf_now_us() / 1000u;
    g_rot_turns = rot_turns;
    if (!s_running) {
        if (now_ms < SCRIPT_START_MS || (int32_t)(now_ms - s_gap_until_ms) < 0) return 0;
        s_running = true;
        s_t0_ms = now_ms;
    }
    const script_gesture_t *g = &k_script[s_idx];
    if (g->wp == g_open || g->wp == g_close) {
        s_running = false;
        s_gap_until_ms = now_ms + g->gap_ms;
        s_idx = (uint8_t)((s_idx + 1) % SCRIPT_LEN);
        perf_event(PERF_EV_TOUCH_PRESS);
        perf_event(PERF_EV_DRAG_START);  // counts the presenter's frames
        deck_ui_perf_folder(g->wp == g_open);
        perf_event(PERF_EV_RELEASE);
        return 0;
    }
    uint32_t t = now_ms - s_t0_ms;
    uint32_t end = g->wp[g->n - 1].t_ms;
    if (t > end) {  // lift the finger, then pause
        s_running = false;
        s_gap_until_ms = now_ms + g->gap_ms;
        s_idx = (uint8_t)((s_idx + 1) % SCRIPT_LEN);
        return 2;
    }
    // LVGL's horizontal axis is the controller's X unless the display is turned by 90 / 270 degrees.
    bool turned = (rot_turns & 1) != 0;
    int32_t along_len = turned ? raw_h : raw_w, cross_len = turned ? raw_w : raw_h;
    int32_t along = wp_pos(g, t) * (along_len - 1) / 1000, cross = (cross_len - 1) / 2;
    *x = turned ? cross : along;
    *y = turned ? along : cross;
    return 1;
#else
    (void)rot_turns; (void)raw_w; (void)raw_h; (void)x; (void)y;
    return 0;
#endif
}

#endif  // DECKPULT_PERF
