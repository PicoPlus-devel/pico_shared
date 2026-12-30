// SPI LCD back-end (FRENS_LCD): what it adds to the hstx.h / video_output.h API.
//
// The back-end implements hstx.h and video_output.h on an ILI9341 SPI LCD (drivers/ili9341), so
// code written for the HDMI framebuffer runs unchanged: the persistent 320x240 RGB555
// framebuffer, hstx_setFrameSize(), the 60 Hz frame counter and vblank flag, the vsync
// callback, the core1 background task and hstx_push_audio_sample() (to the I2S DAC).
// hstx_setZoom() shows the window with the shape it has on HDMI at half the size, centred, with
// black around it.
//
// By default the framebuffer is sent to the panel continuously. Code that knows when its frame
// is complete can switch to on-demand sends for tear-free output: see display_sync.h.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "ili9341.h"
#include "ili9341_scan.h"

#ifdef __cplusplus
extern "C" {
#endif

// How a framebuffer other than 320x240 fills the screen.
typedef enum
{
    LCD_FIT_AUTO = 0,    // 1:1 when it fits, else scaled to the shape it has on HDMI
    LCD_FIT_STRETCH = 1, // the whole screen
} lcd_fit_t;
void lcd_video_set_fit(lcd_fit_t fit);

// What hstx_setAspectRatio87(1) shows of a 320x240 framebuffer with a 256 pixel wide picture in
// columns 32..287 (NES, SNES).
typedef enum
{
    LCD_WIDE_8_7 = 0, // columns 34..285 across 288 pixels, as HDMI's 8:7 modes show them
    LCD_WIDE_FULL = 1, // columns 32..287 across the whole width
} lcd_wide_t;
void lcd_video_set_wide(lcd_wide_t wide);

// On: display_sync_begin() switches the panel to on-demand sends, so an app that presents its
// frames waits for them and cannot tear. Off (the default): the panel stays on continuous sends
// and the app never waits.
void lcd_video_set_tear_free(bool on);

#if LCD_ST7789
// Colour inversion of the ST7789 panel (the PicoPocket's 2-inch panel needs it, the Royale's
// 2.8-inch one does not). Before hstx_init(): the value it starts with; after: at once.
void lcd_video_set_invert(bool on);
bool lcd_video_get_invert(void);
#endif

// Show framebuffer row rowmap[r] in place of row r (-1: black); NULL: every row as it is.
// Returns once no send reads the old mapping. The array must stay valid while in use.
void lcd_video_set_rowmap_sync(const int16_t *rowmap);

#if HSTX_ZOOM
// The part of the framebuffer beside a magnified picture (hstx_setZoom()) was drawn anew: a bezel.
// It is not sent with every frame, only when the zoom is set and by this call.
void lcd_video_around_changed(void);
#endif

// The screen rectangle the framebuffer rectangle (x, y, w, h) is shown in.
lcd_rect_t lcd_video_fb_to_screen(int x, int y, int w, int h);

// Tear-free sends (display_sync.h): ON_DEMAND, send framebuffer rectangle r (NULL: all).
void lcd_video_set_on_demand(bool on);
void lcd_video_present(const lcd_rect_t *fb_rect);

void lcd_video_get_stats(lcd_scan_stats_t *st);
const ili9341_info_t *lcd_video_panel_info(void);
// Core0, once a frame (Frens::pollHeadPhoneJack): prints what the engine found, such as a panel
// that was reset (a dip in the supply) and set up again.
void lcd_video_poll_log(void);

#ifdef __cplusplus
}
#endif
