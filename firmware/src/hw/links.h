// USB and BLE HID links on the device (links.cpp, usb_hid.cpp, ble_hid.c). TinyUSB and NimBLE call back in their own
// tasks; those callbacks only post link_event_t to a queue, which loop() empties with link_event_next() and hands to
// hid_link_event(). Reports are sent from the loop task through link_send(), which never blocks.
#pragma once

#include <esp_err.h>
#include <stdbool.h>
#include <stdint.h>

#include "hid/hid_engine.h"
#include "hid/hid_link.h"

#ifdef __cplusplus
extern "C" {
#endif

// links.cpp. links_init() creates the event queue: call it first in setup().
void links_init(void);
void link_event_post(uint8_t type, uint32_t value);  // any task; never blocks
bool link_event_next(link_event_t *out);             // loop task
bool link_send(void *ctx, hid_link_t link, const hid_report_t *report);  // hid_sink_t.send, loop task
void links_poll(void);                               // loop task: BLE pairing window and timeouts

// usb_hid.cpp, boards with capabilities.usb_hid. Starts TinyUSB with the keyboard and consumer control (and the CDC
// log port on boards that log over native USB): call right after links_init(), before the first log line.
// False if TinyUSB did not start.
bool usb_hid_start(void);
bool usb_hid_send(const hid_report_t *report);
bool usb_hid_mounted(void);

// ble_hid.c, boards with capabilities.ble.
esp_err_t ble_hid_start(const char *device_name);
bool ble_hid_send(int slot, const hid_report_t *report);
bool ble_hid_connected(int slot);  // encrypted and authenticated
void ble_hid_poll(void);

#ifdef __cplusplus
}
#endif
