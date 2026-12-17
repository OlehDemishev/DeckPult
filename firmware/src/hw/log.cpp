#include "log.h"

#include <Arduino.h>
#include <esp_log.h>
#include <stdarg.h>
#include <stdio.h>

namespace {

// The first lines of the log (board, drivers, errors), kept for monitors that connect after boot.
char boot_log[1024];
size_t boot_log_len;
bool was_connected;

int idf_vprintf(const char *fmt, va_list args) {
    char line[160];
    int n = vsnprintf(line, sizeof(line), fmt, args);
    if (n > 0) Serial.write(line, n < (int)sizeof(line) ? n : sizeof(line) - 1);
    return n;
}

}  // namespace

void deck_log_init() {
    Serial.begin(115200);
    // ESP-IDF drivers log with ESP_LOGx to the UART0 console; send them to Serial, which is the port the owner sees
    // on every board (USB CDC on the ES3C35P, USB Serial/JTAG on the ESP32-C3, UART0 on the 7B).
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
    Serial.write(line, n);
    if (boot_log_len + n <= sizeof(boot_log)) {
        memcpy(boot_log + boot_log_len, line, n);
        boot_log_len += n;
    }
}

void deck_log_poll() {
#if ARDUINO_USB_CDC_ON_BOOT
    // USB serial: `Serial` is true while a monitor has the port open. Replay the boot log when one connects.
    bool connected = Serial;
    if (connected && !was_connected) {
        Serial.write("--- boot log ---\n");
        Serial.write(boot_log, boot_log_len);
        Serial.write("--- end of boot log ---\n");
    }
    was_connected = connected;
#endif
}
