// The HID report descriptor sent over BLE (Report Map characteristic): a keyboard with report ID 1 and a consumer
// control with report ID 4. These are TinyUSB's standard templates TUD_HID_REPORT_DESC_KEYBOARD and
// TUD_HID_REPORT_DESC_CONSUMER (tinyusb/src/class/hid/hid_device.h, MIT), expanded to bytes, which is what the
// Arduino core's USBHIDKeyboard and USBHIDConsumerControl send over USB; usb_hid.cpp checks at compile time that both
// are identical. The keyboard part is the boot keyboard of HID 1.11 Appendix B.1 plus a report ID.
#pragma once

#include <stdint.h>

#include "hid_engine.h"  // DECK_HID_ID_*

// clang-format off
#define HID_DESCRIPTOR_BYTES                                                                                     \
    /* Keyboard */                                                                                               \
    0x05, 0x01,        /* Usage Page (Generic Desktop) */                                                        \
    0x09, 0x06,        /* Usage (Keyboard) */                                                                    \
    0xA1, 0x01,        /* Collection (Application) */                                                            \
    0x85, DECK_HID_ID_KEYBOARD, /* Report ID */                                                                \
    0x05, 0x07,        /*   Usage Page (Keyboard/Keypad) */                                                      \
    0x19, 0xE0,        /*   Usage Minimum (Left Control) */                                                      \
    0x29, 0xE7,        /*   Usage Maximum (Right GUI) */                                                         \
    0x15, 0x00,        /*   Logical Minimum (0) */                                                               \
    0x25, 0x01,        /*   Logical Maximum (1) */                                                               \
    0x95, 0x08,        /*   Report Count (8) */                                                                  \
    0x75, 0x01,        /*   Report Size (1) */                                                                   \
    0x81, 0x02,        /*   Input (Data, Variable, Absolute): modifier byte */                                   \
    0x95, 0x01,        /*   Report Count (1) */                                                                  \
    0x75, 0x08,        /*   Report Size (8) */                                                                   \
    0x81, 0x01,        /*   Input (Constant): reserved byte */                                                   \
    0x05, 0x08,        /*   Usage Page (LEDs) */                                                                 \
    0x19, 0x01,        /*   Usage Minimum (Num Lock) */                                                          \
    0x29, 0x05,        /*   Usage Maximum (Kana) */                                                              \
    0x95, 0x05,        /*   Report Count (5) */                                                                  \
    0x75, 0x01,        /*   Report Size (1) */                                                                   \
    0x91, 0x02,        /*   Output (Data, Variable, Absolute): LEDs */                                           \
    0x95, 0x01,        /*   Report Count (1) */                                                                  \
    0x75, 0x03,        /*   Report Size (3) */                                                                   \
    0x91, 0x01,        /*   Output (Constant): padding */                                                        \
    0x05, 0x07,        /*   Usage Page (Keyboard/Keypad) */                                                      \
    0x19, 0x00,        /*   Usage Minimum (0) */                                                                 \
    0x2A, 0xFF, 0x00,  /*   Usage Maximum (255) */                                                               \
    0x15, 0x00,        /*   Logical Minimum (0) */                                                               \
    0x26, 0xFF, 0x00,  /*   Logical Maximum (255) */                                                             \
    0x95, 0x06,        /*   Report Count (6) */                                                                  \
    0x75, 0x08,        /*   Report Size (8) */                                                                   \
    0x81, 0x00,        /*   Input (Data, Array, Absolute): 6 key codes */                                        \
    0xC0,              /* End Collection */                                                                      \
    /* Consumer control */                                                                                       \
    0x05, 0x0C,        /* Usage Page (Consumer) */                                                               \
    0x09, 0x01,        /* Usage (Consumer Control) */                                                            \
    0xA1, 0x01,        /* Collection (Application) */                                                            \
    0x85, DECK_HID_ID_CONSUMER, /* Report ID */                                                                \
    0x15, 0x00,        /*   Logical Minimum (0) */                                                               \
    0x26, 0xFF, 0x03,  /*   Logical Maximum (0x3FF) */                                                           \
    0x19, 0x00,        /*   Usage Minimum (0) */                                                                 \
    0x2A, 0xFF, 0x03,  /*   Usage Maximum (0x3FF) */                                                             \
    0x95, 0x01,        /*   Report Count (1) */                                                                  \
    0x75, 0x10,        /*   Report Size (16) */                                                                  \
    0x81, 0x00,        /*   Input (Data, Array, Absolute): one 16-bit usage */                                   \
    0xC0               /* End Collection */
// clang-format on

// Report payloads without the report ID (BLE sends the ID in the Report Reference descriptor).
#define HID_KEYBOARD_INPUT_LEN 8  // modifiers, reserved, 6 keys
#define HID_CONSUMER_INPUT_LEN 2  // 16-bit usage, little endian
#define HID_KEYBOARD_OUTPUT_LEN 1 // LEDs

// Payload bytes of `r`; returns its length.
static inline uint8_t hid_report_bytes(const hid_report_t *r, uint8_t out[8]) {
    if (r->kind == HID_REPORT_CONSUMER) {
        out[0] = (uint8_t)(r->usage & 0xFF);
        out[1] = (uint8_t)(r->usage >> 8);
        return HID_CONSUMER_INPUT_LEN;
    }
    out[0] = r->modifiers;
    out[1] = 0;
    for (int i = 0; i < 6; i++) out[2 + i] = r->keys[i];
    return HID_KEYBOARD_INPUT_LEN;
}
