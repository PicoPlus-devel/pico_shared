// side_bezel.h - the bezel beside a magnified picture (hstx_setZoom()), on HDMI and on a 320x240 LCD
//
// A magnified picture leaves only an edge of the framebuffer visible:
// 26 columns left and right at 10/3, 40 columns and 12 rows at 3x. The bezels are pictures of the
// whole screen with the game small in the middle, so their logos and texts would be cut off there.
// Plain C without SDK dependencies, so a test on the PC can run the same code.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// A strip of 40 columns for each side, left and then right, made with tools/mksidebezel.py. What is
// drawn on it is in the middle, so that it also fits in 26 columns.
#define SIDE_BEZEL_WIDTH 40
typedef struct side_bezel
{
    uint16_t palette[256];                    // RGB555
    uint8_t pixels[240][2 * SIDE_BEZEL_WIDTH];
} side_bezel_t;

// fb: 320x240 pixels, RGB555. The picture is shown at x0..x1-1, y0..y1-1.
void side_bezel_draw(uint16_t *fb, int x0, int y0, int x1, int y1, const side_bezel_t *b);
// The same for a bezel that was loaded into fb: without what would be cut off, and with a thin edge
void side_bezel_finish(uint16_t *fb, int x0, int y0, int x1, int y1);

#ifdef __cplusplus
}
#endif
