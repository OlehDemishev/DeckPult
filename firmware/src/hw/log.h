// Serial log. Every line also goes into a small boot log that is printed again when a USB serial monitor connects
// later (boards whose log is on native USB lose what was printed before the port was opened).
#pragma once

void deck_log_init();                                                 // Serial + ESP-IDF log output to Serial
void deck_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // one line, newline added
void deck_log_poll();                                                 // call from loop()
