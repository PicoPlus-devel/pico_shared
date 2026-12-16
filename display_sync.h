// Tear-free output on displays that need the application's help (FRENS_LCD).
//
// HDMI scans the framebuffer out continuously in hardware; an SPI LCD receives it over a serial
// bus that needs about as long for one frame as the panel needs to refresh. By default the LCD
// back-end sends the whole framebuffer over and over, so a frame that is drawn while a send is
// under way can show half old and half new. An application that knows when its frame is
// complete can avoid that:
//
//   display_sync_begin(x, y, w, h);  // the panel now shows framebuffer rectangle (x, y, w, h)
//                                    // only when told to; the screen is sent once in full
//   loop:
//       display_wait_fb_free();      // before writing into the rectangle: the previous
//                                    // present has been read out of the framebuffer
//       ... draw the frame ...
//       display_present();           // send the rectangle at a moment the refresh cannot
//                                    // overtake the send
//   display_sync_end();              // back to continuous sends, e.g. for a menu
//
// A rectangle that does not change for 100 ms is sent again anyway. With the Tear-free display
// setting off (the default, lcd_video_set_tear_free), the panel stays on continuous sends: present does
// nothing and the framebuffer is never busy. On any other display these calls do nothing and cost
// nothing.
//
// A screen that now and then redraws a large part of itself, such as the arcade carousel while it
// scrolls, needs no setting and no begin or end:
//
//   if (something to draw && display_frame_begin())
//   {
//       ... draw ...
//       display_frame_end();         // send it
//   }
//
// display_frame_begin() puts the panel on on-demand sends, whatever the Tear-free setting says,
// and returns false while the panel still reads the previous frame: draw next time, keeping
// what is still to be drawn. Call it only with something to draw. About 100 ms after the last
// display_frame_end() the panel goes back to continuous sends by itself. A full screen takes
// longer to send than a frame lasts, so a screen that changes every frame is drawn every other.
#pragma once
#include <stdbool.h>
#include "frens_display.h"
#if FRENS_LCD_FB
#include "lcd_video_ext.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if FRENS_LCD_FB // the RP2350 LCD; the RP2040 LCD sends lines as they come, as PicoDVI does
void display_sync_begin(int x, int y, int w, int h);
void display_sync_end(void);
void display_present(void);
static inline bool display_fb_busy(void) { return lcd_scan_fb_busy(); }
static inline void display_wait_fb_free(void) { lcd_scan_wait_fb_free(); }
bool display_frame_begin(void);
void display_frame_end(void);
#else
static inline void display_sync_begin(int x, int y, int w, int h)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}
static inline void display_sync_end(void) {}
static inline void display_present(void) {}
static inline bool display_fb_busy(void) { return false; }
static inline void display_wait_fb_free(void) {}
static inline bool display_frame_begin(void) { return true; }
static inline void display_frame_end(void) {}
#endif

#ifdef __cplusplus
}
#endif
