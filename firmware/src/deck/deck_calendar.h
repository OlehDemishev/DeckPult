// The month a calendar tile shows. Plain date arithmetic, no clock: the deck has none, the computer sends the day.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t year;
    int32_t month;        // 1..12
    int32_t day;          // 1..31, today
    int32_t first_wday;   // the week starts with: 0 = Monday, 6 = Sunday
} deck_calendar_day_t;

// "month:2026-12-23/0" (D-057). False = the text is something else, or no such day.
bool deck_calendar_parse(const char *value_text, deck_calendar_day_t *out);

int32_t deck_calendar_days(int32_t year, int32_t month);
int32_t deck_calendar_wday(int32_t year, int32_t month, int32_t day);  // 0 = Monday
// Moves a month by `by` months, back or forth.
void deck_calendar_shift(int32_t *year, int32_t *month, int32_t by);
// Part `index` of a list with commas, cut to `cap`.
void deck_calendar_name(const char *list, int32_t index, char *out, uint32_t cap);

#ifdef __cplusplus
}
#endif
