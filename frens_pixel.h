// Pixel format of the display, for C and C++ (part of the display layer, see frens_video.h).
//
//   frens_pixel_t        one pixel as the display back-end stores it (16 bits)
//   FRENS_RGB(r,g,b)     8-bit channels to a pixel
//   FRENS_RGB888(c)      0xRRGGBB to a pixel
//   FRENS_FROM_RGB555(x) a 0RRRRRGGGGGBBBBB colour to a pixel
//   FRENS_ASSET_EXT      ".555" or ".444", the extension of the matching image assets
//
// HSTX and the LCD store RGB555 (0RRRRRGGGGGBBBBB), PicoDVI RGB444 (xxxxRRRRGGGGBBBB). The
// RGB444 forms keep the top 4 bits of each channel, as menu.cpp's colour tables do. All of
// them are constant expressions, so colour tables built with them stay in .rodata.
#ifndef FRENS_PIXEL_H
#define FRENS_PIXEL_H

#include <stdint.h>
#ifndef HSTX // a host test or o2em_pico.h may set HSTX itself
#include "frens_display.h"
#endif

typedef uint16_t frens_pixel_t;

#if HSTX
#define FRENS_RGB(r, g, b) \
    ((frens_pixel_t)((((r) & 0xF8) << 7) | (((g) & 0xF8) << 2) | (((b) & 0xF8) >> 3)))
#define FRENS_FROM_RGB555(x) ((frens_pixel_t)(x))
#define FRENS_ASSET_EXT ".555"
#else
#define FRENS_RGB(r, g, b) \
    ((frens_pixel_t)((((r) & 0xF0) << 4) | ((g) & 0xF0) | (((b) & 0xF0) >> 4)))
#define FRENS_FROM_RGB555(x) \
    ((frens_pixel_t)((((x) >> 1) & 15) | ((((x) >> 6) & 15) << 4) | ((((x) >> 11) & 15) << 8)))
#define FRENS_ASSET_EXT ".444"
#endif
#define FRENS_RGB888(c) FRENS_RGB(((c) >> 16) & 0xFF, ((c) >> 8) & 0xFF, (c) & 0xFF)

#endif
