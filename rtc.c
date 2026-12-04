/*
 * rtc - battery-backed real-time clock. See rtc.h.
 */
#include "rtc.h"

#include <stdint.h>

/* ---- calendar conversions (always built; unused ones are dropped at link) --- */

/* Days since 1970-01-01 for a proleptic Gregorian date (H. Hinnant's
 * days_from_civil). month 1..12. */
static int64_t days_from_civil(int64_t y, int m, int d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;                                 /* 0..399 */
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; /* 0..365 */
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;          /* 0..146096 */
    return era * 146097 + doe - 719468;
}

static void civil_from_days(int64_t z, int64_t *y, int *m, int *d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2);
}

void frens_rtc_to_tm(time_t t, struct tm *out)
{
    int64_t days = (int64_t)t / 86400;
    int64_t secs = (int64_t)t % 86400;
    if (secs < 0) {
        secs += 86400;
        days -= 1;
    }
    int64_t y;
    int m, d;
    civil_from_days(days, &y, &m, &d);
    out->tm_year = (int)(y - 1900);
    out->tm_mon = m - 1;
    out->tm_mday = d;
    out->tm_hour = (int)(secs / 3600);
    out->tm_min = (int)(secs / 60 % 60);
    out->tm_sec = (int)(secs % 60);
    /* 1970-01-01 was a Thursday (4). */
    out->tm_wday = (int)(((days % 7) + 11) % 7);
    out->tm_yday = (int)(days - days_from_civil(y, 1, 1));
    out->tm_isdst = 0;
}

time_t frens_rtc_from_tm(const struct tm *t)
{
    int64_t days = days_from_civil((int64_t)t->tm_year + 1900, t->tm_mon + 1, t->tm_mday);
    return (time_t)(days * 86400 + t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec);
}

int frens_rtc_days_in_month(int year, int month)
{
    static const uint8_t mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 31;
    }
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return mdays[month - 1] + ((month == 2 && leap) ? 1 : 0);
}

const char *frens_rtc_wday_name(int wday)
{
    static const char *const names[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    return (wday >= 0 && wday <= 6) ? names[wday] : "???";
}

#if FRENS_RTC

#include <stdio.h>
#include <sys/time.h>

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "ds3231.h"
#include "i2c_bus_recovery.h"
#include "ff.h"

/* The years the menu and the cartridge clocks work with. The DS3231 itself
 * goes to 2199. */
#define RTC_YEAR_MIN 2000
#define RTC_YEAR_MAX 2099

static bool s_present;
static bool s_valid;

static bool fields_sane(const ds3231_time_t *d)
{
    return d->year >= RTC_YEAR_MIN && d->year <= RTC_YEAR_MAX &&
           ds3231_date_valid(d->year, d->month, d->day) && d->hour <= 23 && d->minute <= 59 &&
           d->second <= 59;
}

static time_t ds_to_epoch(const ds3231_time_t *d)
{
    struct tm t = {0};
    t.tm_year = d->year - 1900;
    t.tm_mon = d->month - 1;
    t.tm_mday = d->day;
    t.tm_hour = d->hour;
    t.tm_min = d->minute;
    t.tm_sec = d->second;
    return frens_rtc_from_tm(&t);
}

static void set_system_clock(time_t now)
{
    struct timeval tv = {.tv_sec = now, .tv_usec = 0};
    settimeofday(&tv, NULL);
}

/* Reads the time twice: a transfer that a pad on the shared bus disturbed
 * can still report success, but it will not produce two sane readings that
 * agree. */
static bool read_checked(time_t *out)
{
    ds3231_time_t a, b;
    if (ds3231_get_time(&a) != 0 || ds3231_get_time(&b) != 0) {
        return false;
    }
    if (!fields_sane(&a) || !fields_sane(&b)) {
        return false;
    }
    time_t ta = ds_to_epoch(&a), tb = ds_to_epoch(&b);
    if (tb < ta || tb - ta > 1) {
        return false;
    }
    *out = tb;
    return true;
}

static void log_time(const char *what, time_t now)
{
    struct tm t;
    frens_rtc_to_tm(now, &t);
    printf("RTC: %s %s %02d/%02d/%04d %02d:%02d:%02d\n", what, frens_rtc_wday_name(t.tm_wday),
           t.tm_mday, t.tm_mon + 1, t.tm_year + 1900, t.tm_hour, t.tm_min, t.tm_sec);
}

bool frens_rtc_init(void)
{
    s_present = false;
    s_valid = false;
    if (RTC_PIN_SDA < 0 || RTC_PIN_SCL < 0) {
        printf("RTC: no I2C pins configured\n");
        return false;
    }
    /* Same bus set-up wiipad_begin() and the TLV320 driver do on a shared
     * bus; harmless when they already did it. */
    i2c_bus_clear(RTC_PIN_SDA, RTC_PIN_SCL, "rtc");
    i2c_init(RTC_I2C, 400 * 1000);
    gpio_set_function(RTC_PIN_SDA, GPIO_FUNC_I2C);
    gpio_set_function(RTC_PIN_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(RTC_PIN_SDA);
    gpio_pull_up(RTC_PIN_SCL);

    if (ds3231_probe() != 0) {
        printf("RTC: no DS3231 found at 0x%02x\n", DS3231_ADDR);
        return false;
    }
    s_present = true;

    bool stopped = true;
    if (ds3231_osf(&stopped) != 0) {
        printf("RTC: DS3231 found, cannot read its status\n");
        return false;
    }
    if (stopped) {
        printf("RTC: DS3231 found, clock not set (oscillator stopped; set it in the settings menu)\n");
        return false;
    }
    time_t now;
    if (!read_checked(&now)) {
        printf("RTC: DS3231 found, time unreadable or out of range\n");
        return false;
    }
    set_system_clock(now);
    s_valid = true;
    log_time("DS3231 found,", now);
    return true;
}

bool frens_rtc_present(void)
{
    return s_present;
}

bool frens_rtc_valid(void)
{
    return s_valid;
}

time_t frens_rtc_now(void)
{
    return s_valid ? time(NULL) : 0;
}

bool frens_rtc_set(const struct tm *t)
{
    if (!s_present) {
        return false;
    }
    ds3231_time_t d = {
        .year = (uint16_t)(t->tm_year + 1900),
        .month = (uint8_t)(t->tm_mon + 1),
        .day = (uint8_t)t->tm_mday,
        .hour = (uint8_t)t->tm_hour,
        .minute = (uint8_t)t->tm_min,
        .second = (uint8_t)t->tm_sec,
    };
    if (!fields_sane(&d)) {
        return false;
    }
    if (ds3231_set_time(&d) != 0) {
        printf("RTC: writing the time failed\n");
        return false;
    }
    /* Read back: the clock now runs from the time written, so the reading is
     * at most a second or two later. */
    time_t wrote = ds_to_epoch(&d), now;
    bool stopped = true;
    if (!read_checked(&now) || now < wrote || now - wrote > 2 || ds3231_osf(&stopped) != 0 ||
        stopped) {
        printf("RTC: time written but the read-back does not match\n");
        return false;
    }
    set_system_clock(now);
    s_valid = true;
    log_time("set to", now);
    return true;
}

/* FatFs file timestamps (FF_FS_NORTC=0 when the board has ENABLE_RTC).
 * Overrides the weak stub in tf_card.c. Without a valid time it stamps the
 * same fixed date FatFs uses when built without a clock. */
#if !FF_FS_NORTC
DWORD get_fattime(void)
{
    int year = FF_NORTC_YEAR, mon = FF_NORTC_MON, mday = FF_NORTC_MDAY;
    int hour = 0, min = 0, sec = 0;
    time_t now = frens_rtc_now();
    if (now) {
        struct tm t;
        frens_rtc_to_tm(now, &t);
        year = t.tm_year + 1900;
        mon = t.tm_mon + 1;
        mday = t.tm_mday;
        hour = t.tm_hour;
        min = t.tm_min;
        sec = t.tm_sec;
    }
    return ((DWORD)(year - 1980) << 25) | ((DWORD)mon << 21) | ((DWORD)mday << 16) |
           ((DWORD)hour << 11) | ((DWORD)min << 5) | ((DWORD)sec >> 1);
}
#endif

#endif /* FRENS_RTC */
