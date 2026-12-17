#include "log.h"

#include <Arduino.h>
#include <esp_log.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "deckpult_board.h"
#include "device_link.h"

// ES3C35P and ESP32-C3: the log shares the USB data port with the host app's frames; every line goes through
// usb_link_log(), which writes it whole and ends it with 0x00. 7B: the log has UART0 to itself.
#if DECKPULT_LOG_ON_DATA_PORT
void log_write(const char *text, size_t len) { usb_link_log(text, len); }
bool log_port_open() { return usb_link_port_open(); }
#else
void log_write(const char *text, size_t len) { Serial.write(text, len); }
#endif

namespace {

// The first lines of the log (board, drivers, errors), kept for monitors that connect after boot.
// deck_log() runs on several tasks (loop, usb_io, wifi, NimBLE): the boot log is only touched under this lock.
char boot_log[1024];
size_t boot_log_len;
portMUX_TYPE boot_log_lock = portMUX_INITIALIZER_UNLOCKED;
bool was_connected;

int idf_vprintf(const char *fmt, va_list args) {
    char line[160];
    int n = vsnprintf(line, sizeof(line), fmt, args);
    if (n > 0) log_write(line, n < (int)sizeof(line) ? (size_t)n : sizeof(line) - 1);
    return n;
}

}  // namespace

void deck_log_init() {
#if !DECKPULT_LOG_ON_DATA_PORT
    Serial.begin(115200);  // 7B: UART0; the shared USB port is started by usb_link_start()
#endif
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
    log_write(line, n);
    portENTER_CRITICAL(&boot_log_lock);
    if (boot_log_len + n <= sizeof(boot_log)) {
        memcpy(boot_log + boot_log_len, line, n);
        boot_log_len += n;
    }
    portEXIT_CRITICAL(&boot_log_lock);
}

void deck_log_poll() {
#if DECKPULT_LOG_ON_DATA_PORT
    // USB serial: replay the boot log when a program opens the port (it missed what was printed before), line by line.
    bool connected = log_port_open();
    if (connected && !was_connected) {
        static const char kBegin[] = "--- boot log ---\n", kEnd[] = "--- end of boot log ---\n";
        static char copy[sizeof(boot_log)];  // loop task only
        portENTER_CRITICAL(&boot_log_lock);
        size_t len = boot_log_len;
        memcpy(copy, boot_log, len);
        portEXIT_CRITICAL(&boot_log_lock);
        log_write(kBegin, sizeof(kBegin) - 1);
        for (size_t at = 0; at < len;) {
            const char *nl = static_cast<const char *>(memchr(copy + at, '\n', len - at));
            size_t n = nl ? (size_t)(nl - (copy + at)) + 1 : len - at;
            log_write(copy + at, n);
            at += n;
        }
        log_write(kEnd, sizeof(kEnd) - 1);
    }
    was_connected = connected;
#endif
}
