// VBA's cartridge RTC requests the local calendar as two consecutive libc calls.
// Supply that calendar directly through NanoApps, without a timezone database.
#include "hb_sdk.h"
#include <time.h>
static struct tm calendar;
static int leap(int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
time_t time(time_t *out) {
    hb_rtc_time_t r = {0};
    hb_rtc_read(&r);
    int y = r.year, m = r.month;
    if (y < 1970 || y > 2099 || m < 1 || m > 12) {
        y = 1970;
        m = 1;
        r.day_of_month = 1;
    }
    static const int before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    int day = before[m - 1] + (m > 2 && leap(y)) + r.day_of_month - 1;
    calendar.tm_year = y - 1900;
    calendar.tm_mon = m - 1;
    calendar.tm_mday = r.day_of_month;
    calendar.tm_yday = day;
    for (int i = 1970; i < y; i++)
        day += 365 + leap(i);
    calendar.tm_wday = (day + 4) % 7;
    calendar.tm_hour = r.hours;
    calendar.tm_min = r.minutes;
    calendar.tm_sec = r.seconds;
    time_t result = (time_t)((uint32_t)day * 86400u + r.hours * 3600u + r.minutes * 60u + r.seconds);
    if (out)
        *out = result;
    return result;
}
struct tm *localtime(const time_t *when) {
    (void)when;
    return &calendar;
}
