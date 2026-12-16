// The panel under the RP2040 line engine (lcd_lines.c), chosen at compile time:
//   - an ILI9341 or ST7789 on SPI, 320x240 (drivers/ili9341; HW_CONFIG 20 with a Pico, 21);
//   - the Waveshare Pico-Eval-Board's 480x320 ILI9488 behind a shift-register bridge
//     (drivers/ili9488, LCD_ILI9488_SR; HW_CONFIG 22): RGB565 only, the picture in the middle.
#ifndef LCD_PANEL_H
#define LCD_PANEL_H

#if LCD_ILI9488_SR
#include "ili9488_sr.h"
#define PANEL_WIDTH ILI9488SR_WIDTH
#define PANEL_HEIGHT ILI9488SR_HEIGHT
#define PANEL_RGB565 1 // the lines are converted from RGB444 on their way out
#define panel_init(cfg) ili9488sr_init(cfg)
#define panel_begin_window ili9488sr_begin_window // (y0, y1, x0, x1) in panel rows and columns
#define panel_end_window ili9488sr_end_window
#define panel_bus_restore ili9488sr_bus_restore
#define panel_tx_fifo ili9488sr_tx_fifo
#define panel_tx_dreq ili9488sr_tx_dreq
#define panel_word_ps ili9488sr_word_ps // one pixel on the bus, ps
#else
#include "ili9341.h"
#define PANEL_WIDTH ILI9341_WIDTH
#define PANEL_HEIGHT ILI9341_HEIGHT
#define PANEL_RGB565 0 // the app's RGB444 goes out as it is (or as RGB565 by the panel's set-up)
#define panel_init(cfg) ili9341_init(cfg, 0)
#define panel_begin_window ili9341_begin_window
#define panel_end_window ili9341_end_window
#define panel_bus_restore ili9341_bus_restore
#define panel_tx_fifo ili9341_tx_fifo
#define panel_tx_dreq ili9341_tx_dreq
#define panel_word_ps() 0u // fast enough for every frame
#endif

#endif
