// What the screen shows about the links to computers: the USB / Bluetooth / Wi-Fi status icons, the Bluetooth pairing
// code over whatever is on screen, and a short hint when a key was pressed with no computer connected.
// Plain LVGL, no Arduino; used by the deck UI, the hardware test screen and the simulator. Loop task only.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck_ui.h"  // deck_ui_config_t
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// Call once after the screen is built. `wake` (may be NULL) turns a sleeping screen on; it is called before the
// pairing code is shown.
void link_ui_init(const deck_ui_config_t *cfg, void (*wake)(void));

// Status icons in a row: USB (boards with USB HID only), Bluetooth, Wi-Fi. Dim = not connected, bright = connected.
// The row follows link_ui_set_links() until it is deleted.
lv_obj_t *link_ui_status_icons(lv_obj_t *parent, const lv_font_t *font);
void link_ui_set_links(bool usb, bool ble);

// The 6-digit code (0..999999) the user types on the computer, over the current page until hidden.
void link_ui_pairing_show(uint32_t code);
// Removes the code; `failed` shows a short "pairing failed" hint.
void link_ui_pairing_hide(bool failed);
bool link_ui_pairing_visible(void);

// "No computer connected" near the bottom for a moment; repeated calls keep it up.
void link_ui_hint_no_computer(void);
bool link_ui_hint_visible(void);

#ifdef __cplusplus
}
#endif
