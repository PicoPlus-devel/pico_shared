/* Register-level driver for the Maxim/Analog Devices DS3231 real-time clock
 * (Adafruit DS3231 Precision RTC FeatherWing), trimmed from pico-rtc to what
 * rtc.c needs: probe, read and set the time, and the oscillator-stop flag.
 *
 * The bus and pins come from the RTC_I2C / RTC_PIN_SDA / RTC_PIN_SCL compile
 * definitions (BoardConfigs.cmake). rtc.c sets the bus up; this file only
 * talks to the chip. Everything here runs on core0, like every other user of
 * the shared bus.
 *
 * All int functions return 0 (PICO_OK) on success or a negative
 * pico_error_codes value on failure. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DS3231_ADDR           0x68

/* Registers used here */
#define DS3231_REG_SECONDS    0x00
#define DS3231_REG_CONTROL    0x0E
#define DS3231_REG_STATUS     0x0F

/* Control register (0x0E) */
#define DS3231_CTRL_EOSC      0x80 /* 1 = oscillator stops when on battery */
#define DS3231_CTRL_BBSQW     0x40 /* 1 = square wave also runs on battery */

/* Status register (0x0F) */
#define DS3231_STAT_OSF       0x80 /* oscillator has stopped at some point */
#define DS3231_STAT_BSY       0x04
#define DS3231_STAT_A2F       0x02
#define DS3231_STAT_A1F       0x01

/* Range of years the DS3231 can hold (two BCD digits plus the century bit). */
#define DS3231_YEAR_MIN       2000
#define DS3231_YEAR_MAX       2199

typedef struct {
    uint16_t year;   /* 2000..2199 */
    uint8_t month;   /* 1..12 */
    uint8_t day;     /* 1..31 */
    uint8_t hour;    /* 0..23 */
    uint8_t minute;  /* 0..59 */
    uint8_t second;  /* 0..59 */
} ds3231_time_t;

/* Is a DS3231 answering? Silent, at most 3 tries: a board without the clock
 * costs a few NACKs and no log noise. */
int ds3231_probe(void);

/* One burst read of the seven time registers. Does not look at OSF. */
int ds3231_get_time(ds3231_time_t *t);

/* Writes the time in 24-hour mode, keeps the oscillator running on battery
 * (clears EOSC and BBSQW, so the coin cell only runs the clock), then
 * clears OSF. */
int ds3231_set_time(const ds3231_time_t *t);

/* *stopped = OSF: the oscillator stopped at some point (first power-up, flat
 * coin cell), so the time is not to be trusted until it is set again. */
int ds3231_osf(bool *stopped);

int ds3231_clear_osf(void);

/* Calendar check, leap years included, within DS3231_YEAR_MIN..MAX. */
bool ds3231_date_valid(unsigned year, unsigned month, unsigned day);

#ifdef __cplusplus
}
#endif
