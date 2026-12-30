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
// `changed` runs whenever something drawn by this file looks different (an icon's colour, a hint or the pairing code came
// or went), so that stored pictures of the screen can be dropped. NULL = nobody listens.
void link_ui_on_change(void (*changed)(void));
// The deck was turned: the code is laid out again, a hint goes. Nothing happens if the size is the same.
void link_ui_resized(int32_t width, int32_t height);
// The colours changed (deck_theme.h): the same.
void link_ui_restyle(void);

// A computer is connected over any link.
bool link_ui_connected(void);

// Status icons in a row: USB, Bluetooth, Wi-Fi. Dim = not connected, bright = connected. USB is bright while a
// computer uses the deck as a USB keyboard or the app talks to it over USB. Wi-Fi: dim = off, blue = joining the
// network or looking for the computer, bright = connected to the app, amber = wrong password or network not found.
// The row follows the setters below until it is deleted.
lv_obj_t *link_ui_status_icons(lv_obj_t *parent, const lv_font_t *font);
// Non-tracking copy for temporary offscreen preview snapshots (does not replace the live status bar handles).
lv_obj_t *link_ui_status_icons_preview(lv_obj_t *parent, const lv_font_t *font);
void link_ui_set_links(bool usb, bool ble);  // HID links (hid_link.c)
void link_ui_set_usb_data(bool connected);   // a session with the app over USB (link manager)
void link_ui_set_wifi(int wifi_state);       // deckpult_v0_WifiState

// The 6-digit code (0..999999) the user types on the computer, over the current page until hidden.
void link_ui_pairing_show(uint32_t code);
// Removes the code; `failed` shows a short "pairing failed" hint.
void link_ui_pairing_hide(bool failed);
bool link_ui_pairing_visible(void);

// A firmware update over the current page, which gets no touches meanwhile. Call again for each step.
void link_ui_update_show(int percent);  // 0..100; 100 = restarting
void link_ui_update_hide(void);         // it ended without a restart
bool link_ui_update_visible(void);

// "No computer connected" near the bottom for a moment; repeated calls keep it up.
void link_ui_hint_no_computer(void);
bool link_ui_hint_visible(void);

#ifdef __cplusplus
}
#endif
