#pragma once

#include <cstddef>
#include <cstdio>

namespace esp_brookesia::apps::photos {

// The date a photo was taken, from its file name: exported files start with YYYYMMDD_ ("20230803_ab12.jpg").
// The eight digits must be followed by something other than a digit and make a real day (month 1 to 12,
// the day within that month, February 29 only in a leap year, year 1900 to 2099). Host tested
// (test/host/test_photos.cpp).
struct PhotoDate {
    int year;
    int month;  // 1..12
    int day;    // 1..31
};

inline bool is_leap_year(int y)
{
    return ((y % 4 == 0) && (y % 100 != 0)) || (y % 400 == 0);
}

inline int days_in_month(int y, int m)
{
    static const int DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if ((m < 1) || (m > 12)) {
        return 0;
    }
    return ((m == 2) && is_leap_year(y)) ? 29 : DAYS[m - 1];
}

inline bool date_from_name(const char *name, PhotoDate *out)
{
    if (name == nullptr) {
        return false;
    }
    int v[8];
    for (int i = 0; i < 8; i++) {
        char c = name[i];
        if ((c < '0') || (c > '9')) {
            return false;
        }
        v[i] = c - '0';
    }
    char after = name[8];
    if ((after >= '0') && (after <= '9')) {
        return false;
    }
    int y = v[0] * 1000 + v[1] * 100 + v[2] * 10 + v[3];
    int m = v[4] * 10 + v[5];
    int d = v[6] * 10 + v[7];
    if ((y < 1900) || (y > 2099) || (d < 1) || (d > days_in_month(y, m))) {
        return false;
    }
    if (out != nullptr) {
        *out = {y, m, d};
    }
    return true;
}

// "August 3, 2023": the full month, the day without a leading zero, the year.
inline void format_date(const PhotoDate &date, char *out, size_t len)
{
    static const char *MONTHS[] = {"January", "February", "March", "April", "May", "June", "July", "August",
                                   "September", "October", "November", "December"
                                  };
    if ((date.month < 1) || (date.month > 12)) {
        if (len > 0) {
            out[0] = '\0';
        }
        return;
    }
    snprintf(out, len, "%s %d, %d", MONTHS[date.month - 1], date.day, date.year);
}

// The title for a file name: its date, or "" when the name has no valid date.
inline void title_from_name(const char *name, char *out, size_t len)
{
    PhotoDate date = {};
    if (date_from_name(name, &date)) {
        format_date(date, out, len);
    } else if (len > 0) {
        out[0] = '\0';
    }
}

} // namespace esp_brookesia::apps::photos
