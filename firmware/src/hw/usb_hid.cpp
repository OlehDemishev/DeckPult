// USB HID on boards with USB OTG (capabilities.usb_hid): a keyboard and a consumer control through the Arduino core's
// TinyUSB device stack. The same USB device has a CDC port for the host app (CDC + HID composite device); on the ES3C35P it
// also carries the serial log.
//
// - Report descriptors: the core's USBHIDKeyboard and USBHIDConsumerControl, i.e. TinyUSB's standard templates; the
//   BLE report map (hid/hid_descriptor.h) is checked against them below.
// - USB identity: the Arduino core's defaults for this board, VID 0x303A (Espressif) / PID USB_PID from the core's
//   variant; product and manufacturer strings are the app name, the serial number the chip's MAC address.
// - Mounted, suspended and resumed come from TinyUSB callbacks on the core's USB event task; they are posted to the
//   loop task (link_event_post). Sending happens on the loop task and never blocks: a report the endpoint cannot take
//   yet is refused and retried by the HID engine.
#include <USB.h>
#include <USBHIDConsumerControl.h>
#include <USBHIDKeyboard.h>
#include <atomic>
#include <tusb.h>

#include "deckpult_board.h"
#include "hid/hid_descriptor.h"
#include "links.h"
#include "log.h"

#if !DECKPULT_USB_HID
#error "usb_hid.cpp is only for boards with capabilities.usb_hid (scripts/board_profile.py)"
#endif

namespace {

// Declared first: the first HID device decides the interface protocol, and the keyboard asks for the boot keyboard
// interface (endpoint 1), which some PC firmware needs.
USBHIDKeyboard keyboard;
USBHIDConsumerControl consumer;

// What USBHIDKeyboard.cpp and USBHIDConsumerControl.cpp send as the report descriptor.
constexpr uint8_t kTinyUsbDescriptor[] = {TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(HID_REPORT_ID_KEYBOARD)),
                                          TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(HID_REPORT_ID_CONSUMER_CONTROL))};
constexpr uint8_t kBleDescriptor[] = {HID_DESCRIPTOR_BYTES};
constexpr bool same_descriptor() {
    if (sizeof(kTinyUsbDescriptor) != sizeof(kBleDescriptor)) return false;
    for (size_t i = 0; i < sizeof(kBleDescriptor); i++)
        if (kTinyUsbDescriptor[i] != kBleDescriptor[i]) return false;
    return true;
}
static_assert(same_descriptor(), "hid_descriptor.h must equal the report descriptor sent over USB");
static_assert(DECK_HID_ID_KEYBOARD == HID_REPORT_ID_KEYBOARD && DECK_HID_ID_CONSUMER == HID_REPORT_ID_CONSUMER_CONTROL,
              "report IDs must match the Arduino core's");

std::atomic<bool> suspended{false};
std::atomic<bool> wakeup_allowed{false};
bool wakeup_sent;  // loop task: remote wakeup requested, waiting for the resume

void usb_event(void *, esp_event_base_t, int32_t id, void *data) {
    auto *d = static_cast<arduino_usb_event_data_t *>(data);
    switch (id) {
        case ARDUINO_USB_STARTED_EVENT:
            suspended = false;
            link_event_post(LINK_EVENT_USB_MOUNTED, 0);
            break;
        case ARDUINO_USB_STOPPED_EVENT:
            suspended = false;
            link_event_post(LINK_EVENT_USB_UNMOUNTED, 0);
            break;
        case ARDUINO_USB_SUSPEND_EVENT:
            wakeup_allowed = d->suspend.remote_wakeup_en;
            suspended = true;
            link_event_post(LINK_EVENT_USB_SUSPENDED, d->suspend.remote_wakeup_en);
            break;
        case ARDUINO_USB_RESUME_EVENT:
            suspended = false;
            link_event_post(LINK_EVENT_USB_RESUMED, 0);
            break;
        default: break;
    }
}

}  // namespace

// The data port to the host app (usb_link.cpp): a CDC interface next to HID. On the ES3C35P, whose only connector is the
// native USB, it carries the serial log too.
USBCDC DataSerial(0);

bool usb_hid_start() {
    USB.productName(DECKPULT_APP_NAME);
    USB.manufacturerName(DECKPULT_APP_NAME);
    // Bus-powered (D-016) and allowed to wake a sleeping computer.
    USB.usbAttributes(TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP);
    USB.onEvent(usb_event);
    keyboard.begin();
    consumer.begin();
    return USB.begin();
}

bool usb_hid_mounted() { return tud_mounted(); }

bool usb_hid_send(const hid_report_t *report) {
    if (suspended) {
        // The computer sleeps: wake it if it allowed that, then send after the resume (the HID engine retries).
        if (wakeup_allowed && !wakeup_sent) wakeup_sent = tud_remote_wakeup();
        return false;
    }
    wakeup_sent = false;
    if (!tud_hid_n_ready(0)) return false;
    uint8_t bytes[8];
    uint8_t len = hid_report_bytes(report, bytes);
    if (tud_hid_n_get_protocol(0) == HID_PROTOCOL_BOOT) {
        // PC firmware asked for the boot keyboard: plain 8-byte keyboard reports without ID, no consumer control.
        return report->kind != HID_REPORT_KEYBOARD || tud_hid_n_report(0, 0, bytes, len);
    }
    uint8_t id = report->kind == HID_REPORT_KEYBOARD ? DECK_HID_ID_KEYBOARD : DECK_HID_ID_CONSUMER;
    return tud_hid_n_report(0, id, bytes, len);
}
