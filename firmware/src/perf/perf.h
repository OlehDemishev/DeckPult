// Swipe/animation performance instrumentation (stage 1 of the smoothness work). Compile-time option DECKPULT_PERF
// (default 0). With 0 every macro below is an empty statement and perf.c compiles to nothing: zero cost.
//
// With 1 (env es3c35p-perf):
//  - the display driver, touch driver and the UI call the PERF_* hooks;
//  - one summary line per gesture goes to the log (see perf.c for the format);
//  - read_cb in hw/touch.cpp gets synthetic touches from perf_touch_script() (raw controller coordinates, so they take
//    the same deck_touch_map -> LVGL rotation -> LVGL indev path as real ones);
//  - main.cpp swaps the HID / KeyEvent / EncoderEvent sinks for counters (see main.cpp).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifndef DECKPULT_PERF
#define DECKPULT_PERF 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if DECKPULT_PERF

// What a measured interval is. perf_span_* accumulate into the current frame / gesture.
typedef enum {
    PERF_SPAN_TE_WAIT,   // waiting for the panel's TE pulse (display_spi.cpp)
    PERF_SPAN_XFER,      // streaming the dirty rows to the panel after TE, PSRAM -> DMA buffers -> SPI
    PERF_SPAN_FLUSH,     // everything inside flush_cb (rotate/copy into panel_fb + TE wait + stream)
    PERF_SPAN_CAPTURE,   // one lv_snapshot of a page (deck_ui.c snap_capture_obj)
    PERF_SPAN_REBUILD,   // build_page(): flash read + widget creation (deck_ui.c)
} perf_span_t;

typedef enum {
    PERF_EV_TOUCH_PRESS,     // a pressed sample after a released one (touch.cpp)
    PERF_EV_TOUCH_MOVE,      // a pressed sample whose point differs from the previous one
    PERF_EV_DRAG_START,      // swipe_update recognised a drag (deck_ui.c)
    PERF_EV_RELEASE,         // finger up for a drag
    PERF_EV_SETTLE_DONE,     // the page-switch / spring-back animation finished (overlay removed)
    PERF_EV_REFR_START,      // LVGL started a refresh (LV_EVENT_REFR_START)
    PERF_EV_REFR_READY,      // LVGL finished a refresh (LV_EVENT_REFR_READY)
    PERF_EV_FRAME_SHOWN,     // last strip of a frame reached the panel
} perf_event_t;

void perf_event(perf_event_t ev);
void perf_span_begin(perf_span_t span);  // not nestable per span type
void perf_span_end(perf_span_t span);
void perf_te_edge(void);                 // from the TE ISR (IRAM safe)
void perf_set_spi_hz(int requested, int actual);
// Presenter task (core 0): one frame reached the panel. `shown_us` = perf_now_us() clock instant of the last strip's
// DMA completion, `frame_us` = TE edge .. that instant, `compose_us` = time spent composing strips, `stack_free` = the
// task's stack high-water mark in bytes. Lock-free hand-over to the loop task.
void perf_pres_frame(uint32_t shown_us, uint32_t frame_us, uint32_t compose_us, uint32_t stack_free);
void perf_set_presenting(bool on);  // while on, LVGL's own frames are not counted as frames of the gesture
void perf_poll(void);                    // from loop(): boot lines, gesture timeout
uint32_t perf_now_us(void);

// Synthetic touch. `rot_turns` = LVGL display rotation 0..3; `raw_w` x `raw_h` = controller (physical panel) size.
// Returns 0 = no script input now (use the real chip), 1 = pressed at *x,*y, 2 = released.
int perf_touch_script(int rot_turns, int raw_w, int raw_h, int32_t *x, int32_t *y);

// Counting sinks (nothing is sent anywhere).
void perf_count_hid(void);
void perf_count_key_event(void);
void perf_count_encoder_event(void);

#define PERF_EVENT(ev) perf_event(ev)
#define PERF_BEGIN(span) perf_span_begin(span)
#define PERF_END(span) perf_span_end(span)

#else

#define PERF_EVENT(ev) ((void)0)
#define PERF_BEGIN(span) ((void)0)
#define PERF_END(span) ((void)0)

#endif

#ifdef __cplusplus
}
#endif
