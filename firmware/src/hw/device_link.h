// The deck's data links to host apps on the device (docs/LINK.md): the USB serial port (usb_link.cpp) and Wi-Fi
// (wifi_link.cpp). Each runs its own task for the port or the network; loop() takes received envelopes and events from
// them, hands them to the link manager (src/link/link_manager.h) and sends through them. Nothing here blocks loop().
//
// Received envelopes from both links share one memory budget (link_rx_alloc): on the ESP32-C3 (no PSRAM) it holds one
// envelope of the maximum size (33 KB) and a little more; on PSRAM boards it lives in PSRAM.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "deckpult_board.h"
#include "link/link_frame.h"
#include "proto/deckpult.pb.h"

#ifndef DECKPULT_LOG_USB_CDC
#define DECKPULT_LOG_USB_CDC 0  // 1 on the ES3C35P (platformio.ini)
#endif
// The log shares the USB data port: ES3C35P (its only connector is the native USB) and ESP32-C3 (USB Serial/JTAG).
#define DECKPULT_LOG_ON_DATA_PORT (DECKPULT_LOG_USB_CDC || !DECKPULT_USB_HID)

// The Wi-Fi link can be left out of a build that has no room for it (ESP32-C3 with two OTA slots: platformio.ini,
// firmware/README.md "Memory"). Hello then says wifi: false. DECKPULT_WIFI_MDNS=0 leaves out the mDNS search (the
// configured address is used).
#ifndef DECKPULT_WIFI_LINK
#define DECKPULT_WIFI_LINK DECKPULT_WIFI
#endif
#ifndef DECKPULT_WIFI_MDNS
#define DECKPULT_WIFI_MDNS 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

// A received envelope, owned by loop() until link_rx_free().
typedef struct {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;  // allocated bytes (counted against the budget)
} link_rx_t;

extern const link_alloc_t link_rx_alloc;
void link_rx_free(link_rx_t *rx);
size_t link_rx_budget_used(void);

// ---- USB (usb_link.cpp) ----------------------------------------------------------------------------------------------
// The data port: a CDC port next to USB HID on the S3 boards, the USB Serial/JTAG port on the ESP32-C3. On the
// ES3C35P and the ESP32-C3 it also carries the log (DECKPULT_LOG_ON_DATA_PORT), with frames and log lines written
// whole, never interleaved. Call after usb_hid_start() (S3) and before the first log line. `data` = false: log only
// (hardware test screen).
void usb_link_start(bool data);
// Any task, never blocks: writes one log line (or other text) whole, followed by 0x00 when the port carries frames
// too. Dropped whole if the port's send buffer is full.
void usb_link_log(const char *text, size_t len);
bool usb_link_port_open(void);  // a program has the port open (S3: DTR; C3: the host reads)
// Loop task. One envelope as one frame; false if it was not taken (port closed or send buffer full).
bool usb_link_send(const uint8_t *envelope, size_t len);
bool usb_link_next(link_rx_t *out);  // loop task: the next received envelope
// Loop task: +1 the port was opened, -1 it was closed, 0 nothing new (S3 boards; the C3 reports no changes).
int usb_link_port_event(void);
uint32_t usb_link_dropped(void);  // received frames dropped for lack of memory or queue space

// ---- Wi-Fi (wifi_link.cpp, boards with capabilities.wifi) -------------------------------------------------------------
typedef enum {
    WIFI_LINK_STATUS,  // `status` changed
    WIFI_LINK_UP,      // connected and handshake done: start the session (the deck sends Hello)
    WIFI_LINK_DOWN,    // the connection ended
    WIFI_LINK_RX,      // one decrypted envelope in `rx`
} wifi_link_event_type_t;

typedef struct {
    wifi_link_event_type_t type;
    link_rx_t rx;
    deckpult_v0_WifiStatus status;
} wifi_link_event_t;

// Loop task. Loads the stored network (NVS) and starts the Wi-Fi task; Wi-Fi itself starts only if one is configured.
void wifi_link_start(void);
// Loop task: a WifiConfig from the host (already on an allowed link). Checks, stores and applies it.
bool wifi_link_config(const deckpult_v0_WifiConfig *config, deckpult_v0_Error *error);
bool wifi_link_send(const uint8_t *envelope, size_t len);  // loop task; false if not connected or the queue is full
void wifi_link_drop(void);                                 // loop task: end the current connection (it reconnects)
bool wifi_link_next(wifi_link_event_t *out);               // loop task

#ifdef __cplusplus
}
#endif
