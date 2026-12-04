#ifndef __FRENS_RTC_H__
#define __FRENS_RTC_H__
/*
 * rtc - battery-backed real-time clock (DS3231, drivers/ds3231).
 *
 * A board opts in with ENABLE_RTC in BoardConfigs.cmake, which also names the
 * I2C bus and pins (RTC_I2C, RTC_SDA, RTC_SCL) and makes pico_shared define
 * FRENS_RTC=1. The chip itself is optional: frens_rtc_init() looks for it at
 * boot, and a board without it behaves as one built without the option.
 *
 * Once the chip is found and its time is valid, newlib's clock is set from it,
 * so time() and gettimeofday() return the wall-clock time from then on.
 *
 * The DS3231 holds local time and knows no time zone. A time_t here is that
 * local time counted as if it were UTC: frens_rtc_to_tm() and
 * frens_rtc_from_tm() convert without any time-zone or DST rules.
 *
 * Without FRENS_RTC the calls are inline stubs that report "no clock", so
 * callers need no #if.
 */
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#ifndef FRENS_RTC
#define FRENS_RTC 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if FRENS_RTC
/* Core0, after the shared I2C bus is up (Frens::initAll). Looks for the chip,
 * reads it and sets the system clock. Returns frens_rtc_valid(). */
bool frens_rtc_init(void);
/* The chip answered at boot. */
bool frens_rtc_present(void);
/* The chip is present and holds a time that can be trusted (its oscillator
 * never stopped since the time was set, year 2000-2099). */
bool frens_rtc_valid(void);
/* Wall-clock seconds (see above), from the system clock: no I2C. 0 when the
 * clock is not valid. */
time_t frens_rtc_now(void);
/* Writes the date and time (tm_year, tm_mon, tm_mday, tm_hour, tm_min,
 * tm_sec; tm_wday is ignored) to the chip, reads it back and sets the system
 * clock. Core0. False on a bad date or an I2C failure. */
bool frens_rtc_set(const struct tm *t);
#else
static inline bool frens_rtc_init(void) { return false; }
static inline bool frens_rtc_present(void) { return false; }
static inline bool frens_rtc_valid(void) { return false; }
static inline time_t frens_rtc_now(void) { return 0; }
static inline bool frens_rtc_set(const struct tm *t) { (void)t; return false; }
#endif

/* Calendar conversions, available with or without the clock. tm_wday is
 * 0 = Sunday, tm_isdst is always 0. */
void frens_rtc_to_tm(time_t t, struct tm *out);
time_t frens_rtc_from_tm(const struct tm *t);
/* Days in a month (month 1..12). */
int frens_rtc_days_in_month(int year, int month);
/* "Sun".."Sat" for tm_wday 0..6. */
const char *frens_rtc_wday_name(int wday);

#ifdef __cplusplus
}
#endif
#endif // __FRENS_RTC_H__
