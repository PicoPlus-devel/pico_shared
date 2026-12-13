# pico-shared
Shared repository used by RP2040/RP2350 gameconsole emulators

## Display layer

The video back-end is chosen at compile time, one per binary:

| Back-end | Driver | Pixel format | Lines |
|---|---|---|---|
| HDMI through the HSTX peripheral (RP2350) | `drivers/pico_hdmi` | RGB555 | framebuffer in SRAM |
| LCD (HW_CONFIG 19 and 20) | `drivers/pico_lcd` | RGB555 | framebuffer in SRAM |
| PicoDVI | `pico_lib/dvi` | RGB444 | line queue; on the RP2350 optionally a framebuffer |

`frens_display.h` derives `HSTX`, `FRENS_LCD` and `FRENS_HDMI` from the board configuration. It also
defines capability macros (`FRENS_VIDEO_PICODVI`, `FRENS_VIDEO_LINE_QUEUE`, `FRENS_VIDEO_FB_ALWAYS`,
`FRENS_VIDEO_FB_RUNTIME`, `FRENS_VIDEO_HAS_FRAMEBUFFER`, `FRENS_VIDEO_HAS_MARGINS`,
`FRENS_VIDEO_HAS_BEAM`, `FRENS_VIDEO_NEEDS_PRESENT`). Code that depends on what a back-end can do
should test these instead of naming a back-end.

`frens_pixel.h` (C and C++) defines the pixel format of the build: `frens_pixel_t`, `FRENS_RGB(r, g, b)`,
`FRENS_RGB888(c)`, `FRENS_FROM_RGB555(x)` and `FRENS_ASSET_EXT` (`.555` or `.444`). All are constant
expressions, so palettes built with them stay in flash.

`frens_video.h` (C++, included by `FrensHelpers.h`) provides `Frens::Video`:

| Function | Purpose |
|---|---|
| `frameCount()` | frames shown since start |
| `fbActive()`, `fbBase()`, `fbLine(y)` | the framebuffer, when the build or the application uses one |
| `Line`, `lineBegin(line, y)`, `lineEnd(line, y)` | write one line, whichever way the back-end takes it |
| `audioFreeSamples()`, `audioPush(l, r)`, `audioWrite(n, gen)` | audio carried by the display (HDMI audio or the PicoDVI audio ring) |
| `marginsSuspend(top, bottom)`, `marginsRestore(top, bottom)` | PicoDVI blank lines above and below the picture; no effect elsewhere |

Every function is declared `__force_inline` and selects its implementation with the preprocessor, so
a call compiles to the same instructions as the back-end specific code it replaces. There are no
function pointers or virtual calls, and the layer uses no RAM.

Not covered by the layer: the drivers, the core 1 loops and interrupt handlers, pacing
(`Frens::PaceFrames60fps`, `Frens::waitForVSync`), screen modes and scanlines
(`Frens::applyScreenMode`), the LCD present (`display_sync.h`) and the flash progress screen. "DVI
mode" (`video_output_set_dvi_mode`) is the HDMI signal sent without audio, not the PicoDVI back-end.
