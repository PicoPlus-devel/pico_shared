/* Register-level driver for the DS3231 real-time clock. See ds3231.h.
 * Ported from pico-rtc (src/ds3231.c); alarms, temperature, square wave and
 * aging are left out. */
#include "ds3231.h"

#if FRENS_RTC

#include <string.h>

#include "hardware/i2c.h"
#include "i2c_xfer_guard.h"
#include "pico/error.h"
#include "pico/stdlib.h"

/* One transfer may take this long before it is given up, so a missing or
 * wedged device cannot hang the caller. */
#define XFER_TIMEOUT_US 10000

/* The bus is shared with the TLV320 DAC and the Wii pad. An SNES classic-mini
 * pad on it sporadically disturbs transfers addressed to other devices, so
 * every access gets a settle gap and a few retries, as in tlv320dac3100.c. */
#define XFER_GAP_US     150
#define XFER_RETRY_US   500
#define XFER_RETRIES    3

#define NUM_REGS        0x13

/* ---- raw register access ------------------------------------------------- */

static int read_regs_once(uint8_t reg, uint8_t *buf, size_t n)
{
    /* Set the register pointer, then read with a repeated start. Both halves
     * are one transaction, so the USB console stays held off for both
     * (i2c_xfer_guard.h). */
    bool g = i2c_xfer_guard_begin();
    int r = i2c_write_timeout_us(RTC_I2C, DS3231_ADDR, &reg, 1, true, XFER_TIMEOUT_US);
    if (r == 1) {
        r = i2c_read_timeout_us(RTC_I2C, DS3231_ADDR, buf, n, false, XFER_TIMEOUT_US);
        i2c_xfer_guard_end(g);
        if (r < 0) {
            return r;
        }
        return (size_t)r == n ? PICO_OK : PICO_ERROR_IO;
    }
    i2c_xfer_guard_end(g);
    return r < 0 ? r : PICO_ERROR_IO;
}

static int write_regs_once(uint8_t reg, const uint8_t *buf, size_t n)
{
    uint8_t tx[1 + NUM_REGS];
    tx[0] = reg;
    memcpy(&tx[1], buf, n);
    bool g = i2c_xfer_guard_begin();
    int r = i2c_write_timeout_us(RTC_I2C, DS3231_ADDR, tx, n + 1, false, XFER_TIMEOUT_US);
    i2c_xfer_guard_end(g);
    if (r < 0) {
        return r;
    }
    return (size_t)r == n + 1 ? PICO_OK : PICO_ERROR_IO;
}

static int read_regs(uint8_t reg, uint8_t *buf, size_t n)
{
    if (n == 0 || reg + n > NUM_REGS) {
        return PICO_ERROR_INVALID_ARG;
    }
    int r = PICO_ERROR_GENERIC;
    for (int attempt = 0; attempt < XFER_RETRIES; attempt++) {
        if (attempt) {
            busy_wait_us(XFER_RETRY_US);
        }
        r = read_regs_once(reg, buf, n);
        busy_wait_us(XFER_GAP_US);
        if (r == PICO_OK) {
            break;
        }
    }
    return r;
}

static int write_regs(uint8_t reg, const uint8_t *buf, size_t n)
{
    if (n == 0 || reg + n > NUM_REGS) {
        return PICO_ERROR_INVALID_ARG;
    }
    int r = PICO_ERROR_GENERIC;
    for (int attempt = 0; attempt < XFER_RETRIES; attempt++) {
        if (attempt) {
            busy_wait_us(XFER_RETRY_US);
        }
        r = write_regs_once(reg, buf, n);
        busy_wait_us(XFER_GAP_US);
        if (r == PICO_OK) {
            break;
        }
    }
    return r;
}

static int read_reg(uint8_t reg, uint8_t *val)
{
    return read_regs(reg, val, 1);
}

static int write_reg(uint8_t reg, uint8_t val)
{
    return write_regs(reg, &val, 1);
}

/* Read-modify-write of the control register. */
static int control_modify(uint8_t clear, uint8_t set)
{
    uint8_t c;
    int r = read_reg(DS3231_REG_CONTROL, &c);
    if (r) {
        return r;
    }
    uint8_t n = (uint8_t)((c & ~clear) | set);
    return n == c ? PICO_OK : write_reg(DS3231_REG_CONTROL, n);
}

/* Read-modify-write of the status register. A1F and A2F can only be written
 * to 0; writing 1 leaves them unchanged. They are therefore written as 1
 * unless they are being cleared, so a flag that is set between the read and
 * the write survives. */
static int status_modify(uint8_t clear, uint8_t set)
{
    uint8_t s;
    int r = read_reg(DS3231_REG_STATUS, &s);
    if (r) {
        return r;
    }
    s |= DS3231_STAT_A1F | DS3231_STAT_A2F;
    s = (uint8_t)((s & ~clear) | set);
    s &= (uint8_t)~DS3231_STAT_BSY; /* read-only */
    return write_reg(DS3231_REG_STATUS, s);
}

int ds3231_probe(void)
{
    uint8_t reg = DS3231_REG_SECONDS;
    int r = PICO_ERROR_GENERIC;
    for (int attempt = 0; attempt < 3; attempt++) {
        if (attempt) {
            busy_wait_us(XFER_RETRY_US);
        }
        bool g = i2c_xfer_guard_begin();
        r = i2c_write_timeout_us(RTC_I2C, DS3231_ADDR, &reg, 1, false, XFER_TIMEOUT_US);
        i2c_xfer_guard_end(g);
        busy_wait_us(XFER_GAP_US);
        if (r == 1) {
            return PICO_OK;
        }
    }
    return r < 0 ? r : PICO_ERROR_IO;
}

/* ---- BCD and date helpers -------------------------------------------------- */

static uint8_t bcd2bin(uint8_t v)
{
    return (uint8_t)((v >> 4) * 10 + (v & 0x0F));
}

static uint8_t bin2bcd(uint8_t v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

/* Hours register, in either 12-hour or 24-hour mode, to 0..23. */
static uint8_t decode_hours(uint8_t v)
{
    if (v & 0x40) {
        uint8_t h = bcd2bin(v & 0x1F) % 12;
        return (uint8_t)((v & 0x20) ? h + 12 : h);
    }
    return bcd2bin(v & 0x3F);
}

static bool is_leap(unsigned y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

bool ds3231_date_valid(unsigned year, unsigned month, unsigned day)
{
    static const uint8_t mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    if (year < DS3231_YEAR_MIN || year > DS3231_YEAR_MAX || month < 1 || month > 12 || day < 1) {
        return false;
    }
    unsigned max = mdays[month - 1] + ((month == 2 && is_leap(year)) ? 1 : 0);
    return day <= max;
}

/* The weekday register counts 1..7 from a day the user picks. pico-rtc uses
 * 1 = Monday; this keeps the same convention, so either firmware reads the
 * other's setting the same way. Nothing in pico_shared reads it. */
static uint8_t weekday_register(unsigned year, unsigned month, unsigned day)
{
    /* Sakamoto's method: 0 = Sunday .. 6 = Saturday */
    static const uint8_t t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) {
        year -= 1;
    }
    unsigned w = (year + year / 4 - year / 100 + year / 400 + t[month - 1] + day) % 7;
    return (uint8_t)(w == 0 ? 7 : w);
}

/* ---- time ------------------------------------------------------------------ */

int ds3231_get_time(ds3231_time_t *t)
{
    uint8_t r[7];
    /* One burst read: the DS3231 copies the time into its read buffer at the
     * start of the transfer, so the fields are consistent. */
    int e = read_regs(DS3231_REG_SECONDS, r, sizeof r);
    if (e) {
        return e;
    }
    t->second = bcd2bin(r[0] & 0x7F);
    t->minute = bcd2bin(r[1] & 0x7F);
    t->hour = decode_hours(r[2]);
    t->day = bcd2bin(r[4] & 0x3F);
    t->month = bcd2bin(r[5] & 0x1F);
    t->year = (uint16_t)(DS3231_YEAR_MIN + bcd2bin(r[6]) + ((r[5] & 0x80) ? 100 : 0));
    return PICO_OK;
}

int ds3231_set_time(const ds3231_time_t *t)
{
    if (!ds3231_date_valid(t->year, t->month, t->day) || t->hour > 23 || t->minute > 59 ||
        t->second > 59) {
        return PICO_ERROR_INVALID_ARG;
    }
    unsigned yy = t->year - DS3231_YEAR_MIN;
    uint8_t r[7] = {
        bin2bcd(t->second),
        bin2bcd(t->minute),
        bin2bcd(t->hour), /* bit 6 = 0: 24-hour mode */
        weekday_register(t->year, t->month, t->day),
        bin2bcd(t->day),
        (uint8_t)(bin2bcd(t->month) | (yy >= 100 ? 0x80 : 0)),
        bin2bcd((uint8_t)(yy % 100)),
    };
    /* Writing the seconds register also resets the countdown chain, so the
     * new second starts at the end of this transfer. */
    int e = write_regs(DS3231_REG_SECONDS, r, sizeof r);
    if (e) {
        return e;
    }
    /* EOSC set would stop the clock whenever the board is off; BBSQW set
     * would run the square wave from the coin cell and drain it. */
    e = control_modify(DS3231_CTRL_EOSC | DS3231_CTRL_BBSQW, 0);
    if (e) {
        return e;
    }
    return ds3231_clear_osf();
}

int ds3231_osf(bool *stopped)
{
    uint8_t s;
    int r = read_reg(DS3231_REG_STATUS, &s);
    if (r) {
        return r;
    }
    *stopped = (s & DS3231_STAT_OSF) != 0;
    return PICO_OK;
}

int ds3231_clear_osf(void)
{
    return status_modify(DS3231_STAT_OSF, 0);
}

#endif /* FRENS_RTC */
