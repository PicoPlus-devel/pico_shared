// ILI9341 scan-out engine: sends a framebuffer to the panel page by page (screen column by
// screen column), each send started when the panel's refresh cannot cross it.
//
// Why column by column. The panel refreshes its 320 pages in order, about 60 times a second.
// A page is one screen column in landscape. A send that writes the pages in the same order,
// started just after the refresh has passed the first page of the window, stays behind the
// refresh for the whole send, and the refresh after it shows the new frame complete. The engine
// reads the refresh position (Get_Scanline) right before every send and, when the moment is
// wrong, waits for the right one (at most a few ms). See ili9341_scan.c for the rule.
//
// The framebuffer is row-major; a send transposes it, 8 columns at a time, into two small
// buffers that the DMA feeds to the SPI in turn. All of it runs in interrupts on the core that
// called lcd_scan_core_start(), from RAM.
//
// Two modes:
//   CONTINUOUS  frames are sent back to back (about 50 a second for 320x240). For code that
//               writes the framebuffer at any time and never says when a frame is complete.
//   ON_DEMAND   a frame is sent when lcd_scan_present() asks for one; lcd_scan_fb_busy() tells
//               the writer when the framebuffer may be changed again without tearing. When no
//               present comes for set_idle_refresh_ms, the whole view is sent anyway.
#ifndef ILI9341_SCAN_H
#define ILI9341_SCAN_H

#include <stdint.h>
#include <stdbool.h>
#include "ili9341.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    LCD_FMT_RGB555 = 0, // 0RRRRRGGGGGBBBBB (bit 15 ignored)
    LCD_FMT_RGB565 = 1,
    LCD_FMT_IDX8 = 2, // 8-bit indices into lut (RGB565)
} lcd_fmt_t;

typedef struct
{
    int16_t x, y, w, h; // screen rectangle, landscape 320x240
} lcd_rect_t;

typedef struct
{
    const void *base;      // first pixel of the source
    uint16_t stride;       // pixels per source row
    uint16_t w, h;         // source size
    uint8_t fmt;           // lcd_fmt_t
    const uint16_t *lut;   // LCD_FMT_IDX8: 256 RGB565 colours
    const int16_t *rowmap; // optional: source row shown for each source row, -1 = black
#if HSTX_ZOOM
    const uint16_t *around; // optional: a 320x240 RGB555 picture, shown outside dst instead of black
#endif
} lcd_source_t;

typedef enum
{
    LCD_SCAN_CONTINUOUS = 0,
    LCD_SCAN_ON_DEMAND = 1,
} lcd_scan_mode_t;

typedef struct
{
    uint32_t sends;          // sends completed
    uint32_t waits;          // sends that waited for a safe moment
    uint32_t unlocked;       // sends started without a scan line (no read-back or a bad read)
    uint32_t aborts;         // sends stopped by the watchdog
    uint32_t presents;       // lcd_scan_present() calls
    uint32_t idle_refreshes; // ON_DEMAND sends without a present
    uint32_t last_send_us;   // duration of the last send
    uint32_t max_wait_us;    // longest wait for a safe moment
    uint32_t irq_us;         // time spent in the engine's interrupts, total
    int32_t last_phase;      // refresh position at the last start, lines past the window start
    uint32_t px_ns_q8;       // time per pixel on the bus, ns * 256
    uint32_t wait_timeouts;   // sends started unlocked: no safe moment came in two refreshes
    uint32_t recoveries;      // times the panel was found reset
    uint32_t recoveries_done; // times it was set up again (all steps done)
    uint8_t lost_dpm;         // the RDDPM value read when it was last found reset
    bool lost_on_wait;        // found by a send that waited two refreshes, else the 1 s check
} lcd_scan_stats_t;

// Prepare the engine (after ili9341_init). Runs on any core.
void lcd_scan_init(void);
// Claim DMA channel dma_ch, DMA_IRQ_0 and TIMER1 alarms 1 and 2, install the interrupts on
// the calling core and start sending.
void lcd_scan_core_start(uint dma_ch);

// Stop sending: a running send is cut short, nothing is sent until lcd_scan_core_start().
// engine_core_running: the engine's core still runs (it is asked to stop); false after it was
// reset (multicore_reset_core1), when the hardware is stopped from the calling core.
void lcd_scan_halt(bool engine_core_running);
#if LCD_ST7789
// Core0, with the engine running on the other core: stop sending for a moment, so the caller
// can use the bus. lcd_scan_pause returns false when the engine was halted already; only after
// true does lcd_scan_resume go on sending (the whole view).
bool lcd_scan_pause(void);
void lcd_scan_resume(void);
#endif

// What to show: src scaled into dst: the nearest source pixel when enlarged, two source pixels
// blended per row and column when made smaller (IDX8 too, after its lut). Takes effect at the
// next send. The part of the screen outside dst is cleared to black by one full-screen send
// (HSTX_ZOOM: or painted with src->around, which is only read then).
void lcd_scan_set_view(const lcd_source_t *src, const lcd_rect_t *dst);
// As lcd_scan_set_view, and returns once no send reads the old view any more.
void lcd_scan_set_view_sync(const lcd_source_t *src, const lcd_rect_t *dst);

void lcd_scan_set_mode(lcd_scan_mode_t mode);
lcd_scan_mode_t lcd_scan_get_mode(void);
// ON_DEMAND: send this part of the screen (NULL: the whole view) at the next safe moment.
// Requests made while one is waiting are merged.
void lcd_scan_present(const lcd_rect_t *r);
// ON_DEMAND: a requested or running send still has to read the framebuffer.
bool lcd_scan_fb_busy(void);
void lcd_scan_wait_fb_free(void);
// No send running or waiting, and none asked for (ON_DEMAND; CONTINUOUS is never idle), so
// nothing reads the source: lcd_scan_idle tells, lcd_scan_wait_idle waits for it.
bool lcd_scan_idle(void);
void lcd_scan_wait_idle(void);
void lcd_scan_set_idle_refresh_ms(uint32_t ms);

// Screen x mirrored (x = 319 - page). Takes effect at the next send.
void lcd_scan_set_flip_x(bool flip);
// Refresh line of the first page (porch before it), and the safety margin in lines.
void lcd_scan_set_phase(int first_line, int margin);
// Bring-up: start every send at exactly this many lines past the window start (-1: normal).
void lcd_scan_force_phase(int lines);

void lcd_scan_get_stats(lcd_scan_stats_t *out);

#ifdef __cplusplus
}
#endif
#endif
