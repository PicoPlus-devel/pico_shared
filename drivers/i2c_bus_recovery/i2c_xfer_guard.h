#pragma once
#include <stdbool.h>

/* Keeps the USB console's background interrupt out of an I2C transfer.
 *
 * With the console on USB CDC (FRENS_USB_CDC_STDIO, HW_CONFIG 19) the TinyUSB
 * device task runs in the SDK's stdio_usb low-priority interrupt, and in USB
 * drive mode that task also serves the host's SD card reads, which take
 * milliseconds. The SDK's i2c_*_timeout_us() calls measure their timeout in
 * wall-clock time, so a transfer that is interrupted for longer than its
 * timeout is abandoned halfway, and the next transfer can find the bus or the
 * device wedged (the Wii pad stopped answering in drive mode).
 *
 * begin() disables that interrupt on the calling core and end() enables it
 * again and pends it, so USB work that arrived meanwhile runs right after the
 * transfer. The interrupt is claimed on core0 (stdio_init_all), so this only
 * protects transfers made on core0; every I2C user is on core0.
 *
 * The interrupt number is fixed with PICO_STDIO_USB_LOW_PRIORITY_IRQ in
 * pico_shared/CMakeLists.txt. On every other build these are no-ops. */
#if FRENS_USB_CDC_STDIO && defined(PICO_STDIO_USB_LOW_PRIORITY_IRQ)
#include "hardware/irq.h"

static inline bool i2c_xfer_guard_begin(void)
{
    bool was = irq_is_enabled(PICO_STDIO_USB_LOW_PRIORITY_IRQ);
    irq_set_enabled(PICO_STDIO_USB_LOW_PRIORITY_IRQ, false);
    return was;
}

static inline void i2c_xfer_guard_end(bool was)
{
    if (was) {
        irq_set_enabled(PICO_STDIO_USB_LOW_PRIORITY_IRQ, true);
        irq_set_pending(PICO_STDIO_USB_LOW_PRIORITY_IRQ);
    }
}
#else
static inline bool i2c_xfer_guard_begin(void) { return false; }
static inline void i2c_xfer_guard_end(bool was) { (void)was; }
#endif
