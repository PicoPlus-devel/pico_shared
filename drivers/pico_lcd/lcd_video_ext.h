// SPI LCD back-end (FRENS_LCD): what it adds to the hstx.h / video_output.h API.
//
// The back-end implements hstx.h and video_output.h on an ILI9341 SPI LCD (drivers/ili9341), so
// code written for the HDMI framebuffer runs unchanged: the persistent 320x240 RGB555
// framebuffer, hstx_setFrameSize(), the 60 Hz frame counter and vblank flag, the vsync
// callback, the core1 background task and hstx_push_audio_sample() (to the I2S DAC).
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

// Show framebuffer row rowmap[r] in place of row r (-1: black); NULL: every row as it is.
// Returns once no send reads the old mapping. The array must stay valid while in use.
void lcd_video_set_rowmap_sync(const int16_t *rowmap);

// The screen rectangle the framebuffer rectangle (x, y, w, h) is shown in.
lcd_rect_t lcd_video_fb_to_screen(int x, int y, int w, int h);

// Tear-free sends (display_sync.h): ON_DEMAND, send framebuffer rectangle r (NULL: all).
void lcd_video_set_on_demand(bool on);
void lcd_video_present(const lcd_rect_t *fb_rect);

void lcd_video_get_stats(lcd_scan_stats_t *st);
const ili9341_info_t *lcd_video_panel_info(void);

#ifdef __cplusplus
}
#endif
