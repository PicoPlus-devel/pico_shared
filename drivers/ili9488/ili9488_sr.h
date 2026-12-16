// Waveshare Pico-Eval-Board LCD (HW_CONFIG 22): a 3.5" ILI9488, 480x320, on a 16-bit parallel bus
// behind a shift-register bridge, driven by the RP2040 line engine (drivers/pico_lcd/lcd_lines.c).
//
// The bridge. MOSI and SCK feed two 74HC4094 shift registers, one per byte of the panel's bus. A
// 74HC4040 counts the falling SCK edges; after every 16th it latches the registers (strobe) and
// writes the word into the panel (WR, through an inverter). LCD_CS resets the counter. So every
// word costs 16 clocks, and the bus is write-only: no read-back, no tearing signal. Commands go
// as Waveshare's driver sends them, through the SPI block at 5 MHz: the command as 8 clocks in a
// CS cycle of its own (the CS rise writes it), each parameter as a 16-bit word in a CS cycle of
// its own. The pixels go through a PIO state machine; the two take turns on SCK and MOSI.
//
// The clock. Measured on the board: the high half of a bit must last about 12 ns (4 ns: nothing
// arrives, 8 ns: bits shift), and SCK/MOSI must drive 12 mA (at 8 mA dark pixels sparkle). The
// RP2040's SPI block cannot shape the halves, so a PIO state machine clocks the bridge: at
// 252 MHz 3 + 3 cycles, 42 MHz, 385 ns a pixel. A 256x240 frame then takes 23.6 ms, a 320x240
// one 29.5 ms: more than a 60 Hz tick, so the line engine sends the even rows of one frame and
// the odd rows of the next.
//
// Geometry: landscape (MADCTL LCD_MADCTL, Waveshare's 0x28 with Display Function Control B6 =
// 00 62), columns 0..479 (CASET), rows 0..319 (PASET).
//
// Standalone: pico-sdk hardware_* only.
#ifndef ILI9488_SR_H
#define ILI9488_SR_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "ili9341.h" // ili9341_config_t: the pins (spi, pin_miso and the SPI fields are not used)

#ifdef __cplusplus
extern "C" {
#endif

#define ILI9488SR_WIDTH 480
#define ILI9488SR_HEIGHT 320
// Shortest low and high half of a bit, picoseconds (the board: 11.9 ns clean, 7.9 ns not).
#ifndef ILI9488SR_MIN_HALF_PS
#define ILI9488SR_MIN_HALF_PS 11500
#endif
// The PIO block of the bridge's state machine.
#ifndef ILI9488SR_PIO
#define ILI9488SR_PIO pio0
#endif

// Bring the panel up: pins, the PIO state machine, reset, Waveshare's init sequence, a black
// screen, backlight on. cfg->spi: the SPI block of SCK and MOSI. cfg->write_hz: the highest bit
// clock of the pixels (the high and low halves are at least ILI9488SR_MIN_HALF_PS each). Core0,
// blocking, about 0.4 s. The panel cannot answer, so this returns true unless no PIO state machine
// is free.
bool ili9488sr_init(const ili9341_config_t *cfg);

// A command with parameters. Ends an open window.
void ili9488sr_command(uint8_t cmd, const uint8_t *data, size_t n);
// Start a window write: CASET (when the columns changed), PASET, RAMWR; CS stays low and the
// pixels follow through ili9488sr_tx_fifo(). x: columns 0..479, y: rows 0..319. RAM.
void ili9488sr_begin_window(uint16_t y0, uint16_t y1, uint16_t x0, uint16_t x1);
// End a window write: wait until the last pixel is in the panel, CS high. Nothing when no window is
// open. RAM.
void ili9488sr_end_window(void);
// After another user of the pins: CS high, the pins back on the state machine. RAM.
void ili9488sr_bus_restore(void);
// The state machine's TX FIFO and its DREQ, for the DMA (16-bit transfers, RGB565 pixels).
volatile void *ili9488sr_tx_fifo(void);
uint ili9488sr_tx_dreq(void);
// One word on the bus, in picoseconds (16 bits and the pause after them).
uint32_t ili9488sr_word_ps(void);
// The bit clock in use, Hz.
uint32_t ili9488sr_bit_hz(void);

#ifdef __cplusplus
}
#endif
#endif
