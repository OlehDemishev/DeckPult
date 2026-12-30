#include "hid_link.h"

#include <stdio.h>

#include "hw/log.h"
#include "lvgl.h"
#include "ui/link_ui.h"

#define NO_LINK_LOG_MS 5000  // "no computer" is logged at most this often

static struct {
    hid_engine_t *engine;
    bool usb, ble;
    bool no_usb, no_ble;  // the link leads to a computer that is not the active one
    bool usb_asleep;  // suspended: the computer sleeps, or the cable is out and the board has other power
    bool logged_no_link;
    uint32_t no_link_logged_at;
} s;

void hid_link_init(hid_engine_t *engine) {
    s.engine = engine;
    s.usb = s.ble = s.usb_asleep = s.no_usb = s.no_ble = false;
    s.logged_no_link = false;
}

static const char *ble_note_text(ble_note_t note) {
    switch (note) {
        case BLE_NOTE_ADVERTISING_OPEN: return "advertising; pairing open (no bond yet, or shortly after power-on)";
        case BLE_NOTE_ADVERTISING_BONDED: return "advertising for bonded computers only; pairing closed";
        case BLE_NOTE_PAIRING_REFUSED: return "a computer tried to pair while pairing is closed; disconnected";
        case BLE_NOTE_REPAIR_REFUSED: return "a computer asked to replace its bond while pairing is closed; refused";
        case BLE_NOTE_NOT_AUTHENTICATED: return "link not authenticated (no passkey); disconnected, bond removed";
        case BLE_NOTE_AUTH_TIMEOUT: return "connected computer did not authenticate in time; disconnected";
        case BLE_NOTE_BOND_REPLACED: return "bond storage full (3 computers); the oldest bond was removed";
        case BLE_NOTE_ADVERTISING_FAILED: return "advertising failed to start";
        default: return "?";
    }
}

static void links_changed(void) {
    // A sleeping USB host gets presses (they wake it) only while no computer is awake on Bluetooth.
    bool usb = s.usb && !s.no_usb, ble = s.ble && !s.no_ble;
    hid_engine_set_links(s.engine, usb && !(s.usb_asleep && ble), ble);
    link_ui_set_links(s.usb, s.ble);
}

void hid_link_allow(bool usb, bool ble) {
    if (s.no_usb == !usb && s.no_ble == !ble) return;
    s.no_usb = !usb;
    s.no_ble = !ble;
    links_changed();
}

void hid_link_event(const link_event_t *ev) {
    switch ((link_event_type_t)ev->type) {
        case LINK_EVENT_USB_MOUNTED:
            deck_log("usb: mounted by a computer");
            s.usb = true;
            s.usb_asleep = false;
            links_changed();
            break;
        case LINK_EVENT_USB_UNMOUNTED:
            deck_log("usb: not mounted");
            s.usb = s.usb_asleep = false;
            links_changed();
            break;
        case LINK_EVENT_USB_SUSPENDED:
            deck_log("usb: suspended (remote wakeup %s)", ev->value ? "allowed" : "not allowed");
            s.usb_asleep = true;
            links_changed();
            break;
        case LINK_EVENT_USB_RESUMED:
            deck_log("usb: resumed");
            s.usb_asleep = false;
            links_changed();
            break;
        case LINK_EVENT_BLE_CONNECTED:
            deck_log("ble: computer connected (encrypted, authenticated)");
            s.ble = true;
            links_changed();
            break;
        case LINK_EVENT_BLE_DISCONNECTED:
            if (s.ble) deck_log("ble: computer disconnected");
            s.ble = false;
            links_changed();
            break;
        case LINK_EVENT_PAIRING_CODE:
            deck_log("ble: pairing: showing the code");  // never the code itself
            link_ui_pairing_show(ev->value);
            break;
        case LINK_EVENT_BLE_NOTE: deck_log("ble: %s", ble_note_text((ble_note_t)ev->value)); break;
        case LINK_EVENT_PAIRING_ENDED:
            deck_log("ble: pairing %s", ev->value ? "done" : "ended without a bond");
            link_ui_pairing_hide(!ev->value && link_ui_pairing_visible());
            break;
        default: break;
    }
}

static void run(const char *what, const deckpult_v0_HidAction *actions, pb_size_t count, const uint32_t *delays_ms,
                pb_size_t delays_count) {
    hid_run_result_t r = hid_engine_run(s.engine, what, actions, count, delays_ms, delays_count);
    if (r != HID_RUN_NO_LINK) return;
    link_ui_hint_no_computer();
    uint32_t now = lv_tick_get();
    if (!s.logged_no_link || now - s.no_link_logged_at >= NO_LINK_LOG_MS) {
        deck_log("hid: %s: no computer connected (USB not mounted, no Bluetooth link); press ignored", what);
        s.logged_no_link = true;
        s.no_link_logged_at = now;
    }
}

void hid_link_run(void *ctx, const char *page_id, const char *key_id, const deckpult_v0_HidAction *actions,
                  pb_size_t count, const uint32_t *delays_ms, pb_size_t delays_count) {
    (void)ctx;
    char what[2 * 24 + 2];
    snprintf(what, sizeof(what), "%s/%s", page_id, key_id);
    run(what, actions, count, delays_ms, delays_count);
}

void hid_link_send_test_hotkey(void) {
    deckpult_v0_HidAction a = deckpult_v0_HidAction_init_zero;
    a.which_kind = deckpult_v0_HidAction_hotkey_tag;
    a.kind.hotkey.modifiers = 8;  // gui (Cmd / Win)
    a.kind.hotkey.keycodes_count = 1;
    a.kind.hotkey.keycodes[0] = 0x2C;  // Space
    run("test/cmd+space", &a, 1, NULL, 0);
}

bool hid_link_usb_mounted(void) { return s.usb; }
bool hid_link_ble_connected(void) { return s.ble; }
