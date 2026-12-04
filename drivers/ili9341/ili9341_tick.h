// A steady 60.000 Hz frame tick from the crystal (TIMER1 alarm 0): 16667, 16667 and 16666 µs,
// so three ticks are exactly 50 ms, the rate of a 640x480 HDMI signal (25.2 MHz / 420000).
// It stands in for the HDMI vertical sync on a display without one. The callback runs in an
// interrupt on the core that called lcd_tick_start(), from RAM: at each tick with
// vblank_start = true, and vblank_us later with false (the end of the "vertical blank").
#ifndef ILI9341_TICK_H
#define ILI9341_TICK_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*lcd_tick_cb_t)(bool vblank_start);

void lcd_tick_start(lcd_tick_cb_t cb, uint32_t vblank_us);
void lcd_tick_stop(void);
uint32_t lcd_tick_count(void);

#ifdef __cplusplus
}
#endif
#endif
