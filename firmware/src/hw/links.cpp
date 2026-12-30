// Event queue from the USB / BLE tasks to the loop task, and report dispatch to the link the HID engine chose.
#include "links.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <atomic>

#include "deckpult_board.h"
#include "log.h"

namespace {

constexpr UBaseType_t kQueueLength = 32;
StaticQueue_t queue_storage;
uint8_t queue_buffer[kQueueLength * sizeof(link_event_t)];
QueueHandle_t queue;
std::atomic<bool> lost_events{false};  // the queue was full: the loop task re-reads the link state

bool usb_mounted() {
#if DECKPULT_USB_HID
    return usb_hid_mounted();
#else
    return false;
#endif
}

bool ble_connected(int slot) {
#if DECKPULT_BLE
    return ble_hid_connected(slot);
#else
    (void)slot;
    return false;
#endif
}

}  // namespace

void links_init() { queue = xQueueCreateStatic(kQueueLength, sizeof(link_event_t), queue_buffer, &queue_storage); }

void link_event_post(uint8_t type, uint32_t value) {
    link_event_t ev = {type, value};
    if (!queue || xQueueSend(queue, &ev, 0) != pdTRUE) lost_events = true;
}

bool link_event_next(link_event_t *out) {
    static int resync;  // state events still to hand out after an overflow
    if (queue && xQueueReceive(queue, out, 0) == pdTRUE) return true;
    if (lost_events.exchange(false)) {
        // Events were dropped: hand out the current state instead. A lost pairing code cannot be recovered; the
        // computer's pairing then times out.
        deck_log("links: event queue overflowed; link state re-read");
        resync = 1 + HID_BLE_LINKS;
    }
    if (resync > HID_BLE_LINKS) {
        *out = {(uint8_t)(usb_mounted() ? LINK_EVENT_USB_MOUNTED : LINK_EVENT_USB_UNMOUNTED), 0};
    } else if (resync > 0) {
        int slot = resync - 1;
        *out = {(uint8_t)(ble_connected(slot) ? LINK_EVENT_BLE_CONNECTED : LINK_EVENT_BLE_DISCONNECTED), (uint32_t)slot};
    } else {
        return false;
    }
    resync--;
    return true;
}

bool link_send(void *, hid_link_t link, const hid_report_t *report) {
    switch (link) {
#if DECKPULT_USB_HID
        case HID_LINK_USB: return usb_hid_send(report);
#endif
#if DECKPULT_BLE
        case HID_LINK_BLE:
        case HID_LINK_BLE_2:
        case HID_LINK_BLE_3: return ble_hid_send(link - HID_LINK_BLE, report);
#endif
        default: return false;
    }
}

void links_poll() {
#if DECKPULT_BLE
    ble_hid_poll();
#endif
}
