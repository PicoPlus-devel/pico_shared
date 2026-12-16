// Display back-end selection, shared by FrensHelpers.h and anything that must know which
// display a build drives without pulling in all of FrensHelpers.h.
//
//   HSTX       1 = the RP2350 RGB555 framebuffer API of drivers/pico_hdmi/hstx.h:
//                  hstx_getframebuffer(), hstx_getlineFromFramebuffer(), hstx_paceFrame(), ...
//              0 = PicoDVI (pico_lib/dvi) line-by-line output, RGB444.
//   FRENS_LCD  1 = an SPI LCD instead of HDMI (HW_CONFIG 19, 20, 21, 22). Two back-ends:
//     FRENS_LCD_FB    RP2350: drivers/pico_lcd implements that framebuffer API (HSTX is 1).
//     FRENS_LCD_LINES RP2040: no framebuffer; the app's RGB444 lines go to the panel as they
//                     come, through the same line calls as PicoDVI (drivers/pico_lcd/lcd_lines.h).
//                     HSTX is 0, so the pixel format and the assets are those of PicoDVI.
//   FRENS_HDMI 1 = that API drives a real HDMI/DVI signal through the HSTX peripheral.
//
// Rule for code that tests these:
//   - About the framebuffer API (where pixels go, RGB555, .555 assets): test HSTX.
//   - About the HDMI signal itself (DVI mode, PLL_USB / clk_hstx, monitor lock, scan lines,
//     beam position, HDMI audio data islands): test FRENS_HDMI.
#ifndef FRENS_DISPLAY_H
#define FRENS_DISPLAY_H

#ifndef FRENS_LCD
#define FRENS_LCD 0
#endif
#ifndef LCD_ILI9488_SR
#define LCD_ILI9488_SR 0 // 1: the Pico-Eval-Board's ILI9488 behind a shift-register bridge (HW_CONFIG 22)
#endif

#if FRENS_LCD && !PICO_RP2350
#define FRENS_LCD_LINES 1
#else
#define FRENS_LCD_LINES 0
#endif
#define FRENS_LCD_FB (FRENS_LCD && !FRENS_LCD_LINES)

#if FRENS_LCD_FB
#define HSTX 1
#elif GPIOHSTXD0 && GPIOHSTXD1 && GPIOHSTXD2 && GPIOHSTXCK && PICO_RP2350
#define HSTX 1
#else
#define HSTX 0
#endif

#define FRENS_HDMI (HSTX && !FRENS_LCD)

// Capability macros of the display layer (frens_video.h, frens_pixel.h). They only name what a
// build's back-end can do, so code can test the capability instead of the back-end:
//   FRENS_VIDEO_BACKEND        FRENS_VIDEO_BACKEND_PICODVI, _HSTX (HDMI), _LCD (framebuffer)
//                              or _LCD_LINES
//   FRENS_VIDEO_PICODVI        pico_lib/dvi drives the output. "PICODVI" always means this
//                              back-end; "DVI mode" (video_output_set_dvi_mode) is the HSTX
//                              signal sent as DVI, which is FRENS_HDMI.
//   FRENS_VIDEO_LINE_QUEUE     lines may go through a line queue (PicoDVI's or the LCD's)
//   FRENS_VIDEO_FB_ALWAYS      every line is in a RAM framebuffer (HSTX, LCD)
//   FRENS_VIDEO_FB_RUNTIME     a framebuffer is used when the app asks for it (RP2350 PicoDVI)
//   FRENS_VIDEO_HAS_FRAMEBUFFER   one of the two above
//   FRENS_VIDEO_HAS_MARGINS    blank lines above and below the picture (PicoDVI, LCD lines)
//   FRENS_VIDEO_HAS_BEAM       a scan position to race (HDMI: MODE_V_*, scanline callback)
//   FRENS_VIDEO_NEEDS_PRESENT  frames must be presented (display_sync.h does real work)
#define FRENS_VIDEO_BACKEND_PICODVI 1
#define FRENS_VIDEO_BACKEND_HSTX 2
#define FRENS_VIDEO_BACKEND_LCD 3
#define FRENS_VIDEO_BACKEND_LCD_LINES 4
#if FRENS_LCD_LINES
#define FRENS_VIDEO_BACKEND FRENS_VIDEO_BACKEND_LCD_LINES
#elif FRENS_LCD
#define FRENS_VIDEO_BACKEND FRENS_VIDEO_BACKEND_LCD
#elif HSTX
#define FRENS_VIDEO_BACKEND FRENS_VIDEO_BACKEND_HSTX
#else
#define FRENS_VIDEO_BACKEND FRENS_VIDEO_BACKEND_PICODVI
#endif
#define FRENS_VIDEO_PICODVI (!HSTX && !FRENS_LCD)
#define FRENS_VIDEO_LINE_QUEUE (!HSTX)
#define FRENS_VIDEO_FB_ALWAYS (HSTX)
#if !HSTX && !FRENS_LCD && PICO_RP2350 // 0 or 1, so it can be used in C and C++ expressions as well
#define FRENS_VIDEO_FB_RUNTIME 1
#else
#define FRENS_VIDEO_FB_RUNTIME 0
#endif
#define FRENS_VIDEO_HAS_FRAMEBUFFER (FRENS_VIDEO_FB_ALWAYS || FRENS_VIDEO_FB_RUNTIME)
#define FRENS_VIDEO_HAS_MARGINS (!HSTX)
#define FRENS_VIDEO_HAS_BEAM FRENS_HDMI
#define FRENS_VIDEO_NEEDS_PRESENT FRENS_LCD_FB

#endif
