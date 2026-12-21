// Serial log. Every line also goes into a small boot log that is printed again when a USB serial monitor connects
// later (boards whose log is on native USB lose what was printed before the port was opened).
// deck_log() is also called from plain C (src/deck); the simulator and host tests provide their own deck_log().
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void deck_log_init(void);                                                 // Serial + ESP-IDF log output to Serial
void deck_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  // one line, newline added
void deck_log_poll(void);                                                 // call from loop()

#ifdef __cplusplus
}
#endif
