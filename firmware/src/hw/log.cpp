#include "log.h"

#include <Arduino.h>
#include <esp_log.h>
#include <stdarg.h>
#include <stdio.h>

#if DECKPULT_LOG_USB_CDC
#include <USB.h>
extern USBCDC LogSerial;  // usb_hid.cpp: a CDC port next to USB HID
#define LOG_PORT LogSerial
#else
#define LOG_PORT Serial
#endif

namespace {

// The first lines of the log (board, drivers, errors), kept for monitors that connect after boot.
char boot_log[1024];
size_t boot_log_len;
bool was_connected;

int idf_vprintf(const char *fmt, va_list args) {
    char line[160];
    int n = vsnprintf(line, sizeof(line), fmt, args);
    if (n > 0) LOG_PORT.write(line, n < (int)sizeof(line) ? n : sizeof(line) - 1);
    return n;
}

}  // namespace

void deck_log_init() {
    LOG_PORT.begin(115200);
    // ESP-IDF drivers log with ESP_LOGx to the UART0 console; send them to the port the owner sees on every board
    // (TinyUSB CDC next to USB HID on the ES3C35P, USB Serial/JTAG on the ESP32-C3, UART0 on the 7B).
    esp_log_set_vprintf(idf_vprintf);
}

void deck_log(const char *fmt, ...) {
    char line[160];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(line, sizeof(line) - 1, fmt, args);
    va_end(args);
    if (n < 0) return;
    if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
    line[n++] = '\n';
    LOG_PORT.write(line, n);
    if (boot_log_len + n <= sizeof(boot_log)) {
        memcpy(boot_log + boot_log_len, line, n);
        boot_log_len += n;
    }
}

void deck_log_poll() {
#if ARDUINO_USB_CDC_ON_BOOT || DECKPULT_LOG_USB_CDC
    // USB serial: `Serial` is true while a monitor has the port open. Replay the boot log when one connects.
    bool connected = LOG_PORT;
    if (connected && !was_connected) {
        LOG_PORT.write("--- boot log ---\n");
        LOG_PORT.write(boot_log, boot_log_len);
        LOG_PORT.write("--- end of boot log ---\n");
    }
    was_connected = connected;
#endif
}
