// Glue between the links (USB, BLE), the HID engine, the deck and the screen. Runs on the loop task only: USB and BLE
// callbacks run in their own tasks and post link_event_t to a queue (hw/links.cpp); loop() hands each one to
// hid_link_event(). The simulator feeds the same events from its scripts.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hid_engine.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LINK_EVENT_USB_MOUNTED,      // a computer configured the USB device
    LINK_EVENT_USB_UNMOUNTED,    // unplugged or reset by the computer
    LINK_EVENT_USB_SUSPENDED,    // computer asleep; value 1 = it allows remote wakeup
    LINK_EVENT_USB_RESUMED,
    LINK_EVENT_BLE_CONNECTED,    // encrypted, authenticated link to a bonded computer; value: its slot
    LINK_EVENT_BLE_DISCONNECTED, // value: the slot
    LINK_EVENT_PAIRING_CODE,     // value: the 6-digit passkey to show (never logged)
    LINK_EVENT_PAIRING_ENDED,    // value 1 = paired; 0 = failed, timed out or the computer went away
    LINK_EVENT_BLE_NOTE,         // value: ble_note_t, logged by the loop task (the BLE task does not log)
} link_event_type_t;

typedef enum {
    BLE_NOTE_ADVERTISING_OPEN,      // advertising, discoverable: new computers may pair
    BLE_NOTE_ADVERTISING_BONDED,    // advertising for bonded computers only (not discoverable)
    BLE_NOTE_PAIRING_REFUSED,       // a computer tried to pair outside the pairing window: disconnected
    BLE_NOTE_REPAIR_REFUSED,        // a computer asked to replace its bond outside the pairing window
    BLE_NOTE_NOT_AUTHENTICATED,     // link encrypted without MITM protection (Just Works): disconnected, bond removed
    BLE_NOTE_AUTH_TIMEOUT,          // connected but not authenticated in time: disconnected
    BLE_NOTE_BOND_REPLACED,         // bond storage full: an older bond was removed for the new one
    BLE_NOTE_SUBSCRIPTION_DROPPED,  // subscription storage full: one that can be spared was removed
    BLE_NOTE_ADVERTISING_FAILED,
} ble_note_t;

typedef struct {
    uint8_t type;  // link_event_type_t
    uint32_t value;
} link_event_t;

// `engine` must be initialised with the sink that sends on the real (or fake) links.
void hid_link_init(hid_engine_t *engine);
void hid_link_event(const link_event_t *ev);
// Which links lead to the active computer (link_manager_hid_allowed), `ble`: bit n = slot n. All are allowed at first.
void hid_link_allow(bool usb, uint32_t ble);

// deck_sinks_t.run_hid: queues the press at once (the actions die with the page), or shows "no computer connected".
void hid_link_run(void *ctx, const char *page_id, const char *key_id, const deckpult_v0_HidAction *actions,
                  pb_size_t count, const uint32_t *delays_ms, pb_size_t delays_count);
// The test screen's button: Cmd+Space.
void hid_link_send_test_hotkey(void);

bool hid_link_usb_mounted(void);
bool hid_link_ble_connected(void);  // any computer

#ifdef __cplusplus
}
#endif
