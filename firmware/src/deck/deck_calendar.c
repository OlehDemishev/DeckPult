#include "deck_calendar.h"

#include <stdio.h>
#include <string.h>

int32_t deck_calendar_days(int32_t year, int32_t month) {
    static const uint8_t k_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : k_days[month - 1];
}

int32_t deck_calendar_wday(int32_t year, int32_t month, int32_t day) {
    static const uint8_t k_shift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) year--;
    int32_t sunday0 = (year + year / 4 - year / 100 + year / 400 + k_shift[month - 1] + day) % 7;
    return (sunday0 + 6) % 7;
}

void deck_calendar_shift(int32_t *year, int32_t *month, int32_t by) {
    int32_t n = *year * 12 + *month - 1 + by;
    *year = n / 12;
    *month = n % 12 + 1;
}

bool deck_calendar_parse(const char *s, deck_calendar_day_t *out) {
    int y, m, d, w, end = 0;
    if (strncmp(s, "month:", 6) != 0) return false;
    if (sscanf(s + 6, "%4d-%2d-%2d/%1d%n", &y, &m, &d, &w, &end) != 4 || s[6 + end]) return false;
    if (y < 2000 || y > 2199 || m < 1 || m > 12 || d < 1 || d > deck_calendar_days(y, m) || w < 0 || w > 6) return false;
    *out = (deck_calendar_day_t){y, m, d, w};
    return true;
}

void deck_calendar_name(const char *list, int32_t index, char *out, uint32_t cap) {
    while (index > 0 && *list)
        if (*list++ == ',') index--;
    uint32_t n = 0;
    while (list[n] && list[n] != ',' && n + 1 < cap) n++;
    memcpy(out, list, n);
    out[n] = 0;
}
