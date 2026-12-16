// ILI9341 SPI LCD, panel layer: bus set-up, init sequence, register reads, the scan line
// read-back (Get_Scanline, 0x45) and the frame-rate calibration.
//
// Standalone: pico-sdk hardware_* only, no pico_shared code, so the native ports can use it.
//
// Geometry. The panel is 240 source columns by 320 gate lines ("pages"). It is used in
// landscape: one page is one screen column of 240 pixels, and the panel refreshes the pages
// in order, 0 to 319. Frames are therefore written page by page (MADCTL MV=0), in the same
// direction as the refresh, so that a send started at the right moment never crosses the
// refresh (see ili9341_scan.h). Landscape x = page (or 319 - page, flip_x),
// landscape y = column (or 239 - column, flip_y, done by the panel through MADCTL MX).
//
// ST7789 (LCD_ST7789, HW_CONFIG 20): the same code drives an ST7789 panel of the same
// geometry, with its own init sequence, RGB order and colour inversion (ili9341_set_invert),
// and without MISO, so without the read-back and the frame-rate calibration.
//
// RP2040 line engine (drivers/pico_lcd/lcd_lines.c, HW_CONFIG 21), compile-time options:
// LCD_ROW_MAJOR 1 addresses the panel in landscape rows instead of pages (MADCTL LCD_MADCTL,
// MV=1; ili9341_begin_window() then takes rows for pages and columns 0..319), LCD_PIXEL_BITS 12
// sends 12-bit RGB444 pixel frames, LCD_ST7789_WAVESHARE selects Waveshare's init values. An
// ST7789 with MISO is identified and its scan line read and measured, but not calibrated.
#ifndef ILI9341_H
#define ILI9341_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "hardware/spi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ILI9341_WIDTH 320  // landscape: pages
#define ILI9341_HEIGHT 240 // landscape: columns

typedef struct
{
    spi_inst_t *spi;
    int8_t pin_sck, pin_mosi, pin_miso; // pin_miso -1: no read-back (no scan line, no phase lock)
    int8_t pin_cs, pin_dc;
    int8_t pin_rst;       // -1: none (software reset only)
    int8_t pin_bl;        // -1: none
    int8_t pin_hold_high; // CS of another device on the same SPI bus, held high; -1: none
    uint32_t write_hz;    // highest write clock; the result is clk_peri / even divisor
    uint32_t read_hz;     // highest read clock (datasheet: 6.6 MHz)
    uint8_t spi_mode;     // 0 or 3 (mode 3 has no gap between 16-bit frames)
    bool flip_x;          // screen x = 319 - page (applied by the scan engine)
    bool flip_y;          // screen y = 239 - column (MADCTL MX)
} ili9341_config_t;

typedef struct
{
    // identification reads at init
    uint8_t rddpm;     // 0x0A, 0x9C after sleep out + display on
    uint8_t rdcolmod;  // 0x0C, 0x55 or 0x05 for RGB565
    uint8_t id4[4];    // 0xD3 raw bytes
    // scan line read-back
    int8_t scan_shift; // bit offset of the 16-bit Get_Scanline value in the 32 bits read; -1: none
    uint16_t lines;    // scan lines per frame, porches included (N)
    uint32_t line_ns;  // one scan line, ns (T_line)
    uint32_t frame_mhz; // frame rate, mHz
    // panel timing in use
    uint8_t diva;  // B1 clock division: fosc / (1 << diva)
    uint8_t rtna, vfp, vbp;
    bool porch_ok; // the panel follows B5 (VFP/VBP) in this interface mode
    // bus
    uint32_t write_hz, read_hz; // actual clocks
    uint32_t fill_us;           // time of one full 320x240 write, measured at init
} ili9341_info_t;

// Bring the panel up: pins, reset, init sequence, black screen, display on, backlight on, the
// identification reads, the scan line read-back and the frame-rate calibration to
// target_mhz (60000 = 60.000 Hz; 0 = leave at about 61 Hz). Runs on the calling core, blocking,
// about 0.6 s. Returns false only when the panel does not answer at all.
bool ili9341_init(const ili9341_config_t *cfg, uint32_t target_mhz);
const ili9341_info_t *ili9341_get_info(void);
const ili9341_config_t *ili9341_get_config(void);

void ili9341_set_backlight(uint8_t percent);

#if LCD_ST7789
// ST7789 colour inversion (INVON/INVOFF): panels of the same size differ in what they need.
// ili9341_init() and the recovery send the value set last (default LCD_INVERT_COLORS);
// ili9341_set_invert() also sends it at once once the panel is up. Core0, with no send running.
void ili9341_set_invert(bool on);
bool ili9341_get_invert(void);
#endif

// ---- bus primitives. The bus must be idle (no send in progress) and CS high. ----
// A command with parameters, 8-bit, at the write clock.
void ili9341_command(uint8_t cmd, const uint8_t *data, size_t n);
// A read: the command, then n bytes clocked in at the read clock.
void ili9341_read(uint8_t cmd, uint8_t *out, size_t n);
// The scan line the panel is refreshing (0..lines-1), and the time of the read (µs, its middle).
// -1 when the panel has no read-back. Runs from RAM, takes about 8 µs.
int ili9341_get_scanline(uint32_t *t_us);
// Fill the whole panel with one RGB565 colour (blocking).
void ili9341_fill(uint16_t color565);
// Measure the panel's refresh (lines, line time) again; returns false without read-back.
bool ili9341_measure(void);

// ST7789 with MISO: the panel's refresh steered by its front porch, so it can follow a frame
// clock outside the panel (lcd_lines.c, the RP2040 line engine). ili9341_porch_lock_init(),
// once after ili9341_init(): sets the front porch whose frame is closest to frame_ns and
// checks that the panel follows it. ili9341_set_front_porch() then lengthens (more) or
// shortens (less) the coming frames by a line per step, within fpa_mid +- range.
typedef struct
{
    bool ok;            // the panel follows its front porch
    uint8_t fpa_mid;    // the front porch closest to frame_ns
    uint8_t range;      // steps either side of it that are allowed
    uint16_t lines_mid; // lines of a frame with fpa_mid
} ili9341_porch_lock_t;
bool ili9341_porch_lock_init(uint32_t frame_ns, ili9341_porch_lock_t *pl);
void ili9341_set_front_porch(uint8_t fpa); // RAM, bus in command mode

// ---- used by the scan engine ----
// Start a window write: CASET/PASET/RAMWR with CS left low and the bus switched to 16-bit
// frames. page0..page1 are panel pages (0..319), col0..col1 panel columns (0..239).
void ili9341_begin_window(uint16_t page0, uint16_t page1, uint16_t col0, uint16_t col1);
// End a window write: wait for the bus to drain, CS high, bus back to 8-bit.
void ili9341_end_window(void);
// Set the bus up for the panel again after another driver used it (an SD card on the same SPI
// bus): 8-bit frames at the write clock, no DMA requests, receive FIFO emptied. CS stays high.
// Runs from RAM.
void ili9341_bus_restore(void);
// The SPI data register and DREQ, for the DMA.
volatile void *ili9341_tx_fifo(void);
uint ili9341_tx_dreq(void);
// False when the panel no longer runs (RDDPM: sleep in, display off, as after a power-on reset;
// its screen is then lit white). True without read-back, when nothing can be told. *dpm (may
// be NULL): the RDDPM value read last.
bool ili9341_panel_ok(uint8_t *dpm);
// Set the panel up again as ili9341_init() left it, measured timing included, without
// blocking: run step 0, 1, ... in turn, each after the wait the previous one returned (µs);
// -1 when done. Runs from RAM.
int32_t ili9341_recover_step(int step);

#ifdef __cplusplus
}
#endif
#endif
