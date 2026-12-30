// HID engine: turns a tile's HidActions (hotkeys, text, media keys) and delays into a timed sequence of keyboard and
// consumer-control reports, and sends them through the link chosen by D-020 (USB if mounted, else BLE if connected).
// Plain C: no Arduino, ESP-IDF or LVGL; the simulator and the unit tests compile the same file.
//
// - hid_engine_run() validates and converts a press at once into steps in a bounded queue (the actions passed by the
//   deck die on a page change). Invalid layout data or a full queue: nothing of that press is queued, a log line says
//   why. The press is never partly sent.
// - hid_engine_poll() is called from the loop task; it never blocks. A report the link cannot take now is retried on
//   the next poll; if the link takes nothing for HID_STALL_MS, the rest of the queue is dropped.
// - No key stays stuck: every key is pressed and released, modifiers are released, and after a cancel, a dropped
//   queue or a link that went away with keys down, an all-keys-up report is owed to that link and sent as soon as the
//   link takes it (at once if it is still up, after the reconnect otherwise).
// - Text is typed for a US keyboard layout: printable ASCII, newline and tab. HID sends key positions, so the computer's
//   own layout decides which characters appear. Other characters are skipped with a log line.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "proto/deckpult.pb.h"

#ifdef __cplusplus
extern "C" {
#endif

// One link per Bluetooth connection: HID_LINK_BLE + slot.
#define HID_BLE_LINKS 3
typedef enum {
    HID_LINK_NONE,
    HID_LINK_USB,
    HID_LINK_BLE,
    HID_LINK_BLE_2,
    HID_LINK_BLE_3,
    HID_LINK_COUNT
} hid_link_t;

// Report IDs of the two top-level collections, the same on USB and BLE (hid_descriptor.h). They are the Arduino core's
// HID_REPORT_ID_KEYBOARD and HID_REPORT_ID_CONSUMER_CONTROL (USBHID.h); usb_hid.cpp checks that.
#define DECK_HID_ID_KEYBOARD 1
#define DECK_HID_ID_CONSUMER 4

typedef enum { HID_REPORT_KEYBOARD, HID_REPORT_CONSUMER } hid_report_kind_t;

typedef struct {
    uint8_t kind;       // hid_report_kind_t
    uint8_t modifiers;  // keyboard: HID modifier byte (bit 0 left ctrl, 1 left shift, 2 left alt, 3 left gui)
    uint8_t keys[6];    // keyboard: usage IDs (page 0x07) of the keys held, 0 = none
    uint16_t usage;     // consumer: usage ID (page 0x0C) held, 0 = none
} hid_report_t;

typedef struct {
    void *ctx;
    // Sends one report on `link`. Must not block; false = the link cannot take it now (retried on a later poll).
    bool (*send)(void *ctx, hid_link_t link, const hid_report_t *report);
} hid_sink_t;

typedef enum {
    HID_RUN_QUEUED,      // the press is queued
    HID_RUN_EMPTY,       // nothing to send (no actions, or only characters that cannot be typed)
    HID_RUN_NO_LINK,     // no computer connected: nothing queued (the UI shows a hint)
    HID_RUN_INVALID,     // invalid layout data: nothing queued (logged)
    HID_RUN_QUEUE_FULL,  // the press does not fit into the queue: nothing queued (logged)
} hid_run_result_t;

#define HID_QUEUE_STEPS 256     // 8 bytes each; a typed character takes 2 steps
#define HID_STALL_MS 1000       // the link took nothing for this long: the queue is dropped
#define HID_MAX_DELAY_MS 10000  // delays_ms above this are clamped (logged)

typedef struct {
    uint8_t type;  // step_type_t in hid_engine.c
    uint8_t modifiers;
    union {
        uint8_t keys[6];
        uint16_t usage;
        uint16_t wait_ms;
    } u;
} hid_step_t;

typedef struct {
    hid_sink_t sink;
    bool ready[HID_LINK_COUNT];  // link can carry reports (USB mounted, BLE connected and authenticated)
    bool barred[HID_LINK_COUNT]; // connected, but not to the active computer: takes releases only
    hid_link_t link;             // where queued reports go
    hid_step_t steps[HID_QUEUE_STEPS];
    uint16_t head, count;
    bool waiting;  // the WAIT step at the head is running
    uint32_t wait_until;
    bool stalled;  // the link refused the head step
    uint32_t stalled_since;
    bool kb_down[HID_LINK_COUNT], cc_down[HID_LINK_COUNT];      // last report sent on the link held something
    bool owe_kb_up[HID_LINK_COUNT], owe_cc_up[HID_LINK_COUNT];  // an all-up report is owed to the link
} hid_engine_t;

void hid_engine_init(hid_engine_t *e, const hid_sink_t *sink);

// Queues one press. `what` names it in log lines (e.g. "home/search"). The actions are copied: the caller may free
// them right after the call.
hid_run_result_t hid_engine_run(hid_engine_t *e, const char *what, const deckpult_v0_HidAction *actions,
                                pb_size_t count, const uint32_t *delays_ms, pb_size_t delays_count);

// Which links can carry reports now. A change of the chosen link drops the queue (the press was meant for the other
// computer); keys held on a link that goes away or is no longer chosen are released there. `ble_ready`: bit n = slot n.
// USB comes first; among Bluetooth links the one in use stays, else the lowest slot.
void hid_engine_set_links(hid_engine_t *e, bool usb_ready, uint32_t ble_ready);
// Which links lead to the active computer (all, until told otherwise). The others are never chosen, but a key held
// there is still released: the computer is connected and would repeat it for ever.
void hid_engine_allow(hid_engine_t *e, bool usb, uint32_t ble);
// Drops the queue and releases whatever is held.
void hid_engine_cancel(hid_engine_t *e);
// Sends what is due. Call often from the loop task.
void hid_engine_poll(hid_engine_t *e, uint32_t now_ms);

hid_link_t hid_engine_link(const hid_engine_t *e);
bool hid_engine_idle(const hid_engine_t *e);  // nothing queued, nothing owed
const char *hid_link_name(hid_link_t link);

// US layout: the key and modifiers for one ASCII character (printable, '\n', '\t'). False if it cannot be typed.
bool hid_us_key(char c, uint8_t *usage, uint8_t *modifiers);

#ifdef __cplusplus
}
#endif
