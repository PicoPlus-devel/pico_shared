#pragma once
#if PICO_RP2350
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
#include "video_output.h"
#include "hstx_packet.h"
#include "hstx_data_island_queue.h"
extern volatile bool HSTX_vblank;
// Calculate HSTX output bit from GPIO number (GPIO12-19 => bit 0-7)
#define HSTX_BIT_FROM_GPIO(gpio) ((gpio) - 12)
#ifndef HSTX_AUDIO_DI_HIGH_WATERMARK
#define HSTX_AUDIO_DI_HIGH_WATERMARK 200  // ~16–18 ms at 4 samples/packet
#endif
uint32_t hstx_getframecounter(void);
void hstx_waitForVSync(void);
void hstx_paceFrame(bool init);
uint8_t *hstx_getframebuffer(void);
void hstx_setScanLines(int enable);
void hstx_setAspectRatio87(int enable);
void hstx_setScanLineType(int type);
uint16_t *hstx_getlineFromFramebuffer(int scanline);

#if HSTX_CUSTOM_FRAME_SIZE
// Framebuffer layout. Only built with HSTX_CUSTOM_FRAME_SIZE=1 in the app's
// CMake: it costs about 1.4 KB of SRAM, which the other apps keep.
// The default, 320x240, shows each row on two lines (and honours
// hstx_setAspectRatio87). Any other size: rows of `width` pixels (stride =
// width; even, at most 320) are pixel-doubled and centred between black
// borders, and the `height` rows (at most 480) are scaled to the 480 lines,
// blending a line that straddles two rows (see hstx_scale.h). For a picture
// taller than 240 rows, such as an upright arcade screen. Returns false, and
// leaves the layout as it was, if width * height * 2 bytes do not fit the
// framebuffer. hstx_getlineFromFramebuffer() follows the new stride.
// Wider than 320 (only with HSTX_MAX_FRAME_WIDTH, at most 384, and
// HSTX_FRAMEBUFFER_BYTES set to fit, in the app's CMake): the width a
// multiple of 6, every 3 pixels stretched to 5 (384 fills the 640 columns),
// each row on two lines (height at most 240), centred between black lines.
// For a 384-pixel arcade picture (pico-cps1).
bool hstx_setFrameSize(int width, int height);
#if defined(HSTX_MAX_FRAME_WIDTH) && HSTX_MAX_FRAME_WIDTH > 320
// The same 3:5 stretch for any even width up to 384 (each 6 pixels to 10; a
// remainder of 2 or 4 pixels doubled), the rows shown twice when there are
// at most 240 of them, else scaled to the 480 lines as above. For the
// upright picture of a vertical arcade game, 224 x 384 (pico-cps1).
bool hstx_setFrameSizeStretched(int width, int height);
#endif
#endif
#if HSTX_ZOOM
#include "hstx_zoom.h"
// A magnified window of the 320x240 framebuffer. Only built with HSTX_ZOOM=1
// in the app's CMake; the other apps keep the scanline callback as it is. The
// window, w x h pixels at (x, y) (x and w even), is shown centred on the
// 640x480 output at 3x3 (HSTX_ZOOM_3X) or every 3 pixels on 10
// (HSTX_ZOOM_10_3), over the rest of the framebuffer shown as usual: a
// 160x144 Game Boy picture at 480x432 or 534x480 with the bezel around it.
// With HSTX_ZOOM_WITH_5_2=1 as well, HSTX_ZOOM_5_2 shows every 2 pixels on 5
// (width a multiple of 4): a 256x192 Master System picture on the whole screen.
// With HSTX_ZOOM_WITH_15_7=1, HSTX_ZOOM_15_7 shows every 7 pixels on 15: a
// 256x224 picture (the Master System's 224-line mode) in the full height.
// The emulator keeps drawing into the framebuffer as before; nothing is
// allocated. See hstx_zoom.h. Takes effect at the next output line; the
// 320x240 layout only (not with hstx_setFrameSize). Returns false, with the
// zoom off, if the window does not fit. HSTX_ZOOM_OFF switches it off.
bool hstx_setZoom(int mode, int x, int y, int w, int h);
#endif
// Output resolution (video_output.h has the details). Set it before
// hstx_init(), with clk_hstx at 126 MHz (480p) or 369 MHz (720p).
#define HSTX_RES_480P 0
#define HSTX_RES_720P 1         // 3x: 960x720 between black borders
#define HSTX_RES_720P_STRETCH 2 // 4x: 1280x720
// false in builds that support only 480p (custom frame sizes, zoom)
bool hstx_resolutionsOffered(void);
// Returns the resolution set: 480p if res is not offered.
int hstx_setResolution(int res);
int hstx_getResolution(void);
void hstx_init(bool dviOnly);
void video_output_core1_run(void);
void hstx_push_audio_sample(const int left, const int right);

// Tear HSTX + core1 down and re-launch core1 with the supplied stack
// buffer. Used by pico-pcePlus to grow core1's stack at runtime when a
// CHD CD game is mounted (libchdr decompression needs ~8 KB). The caller
// must keep `new_stack` allocated until the next restart.
void hstx_restart_core1(uint32_t *new_stack, size_t new_stack_bytes);

// Return the boot-time static core1 stack pointer + size (in bytes via
// *out_bytes). Pass these back to hstx_restart_core1 to restore the
// default stack after the CHD game exits.
void *hstx_default_core1_stack(size_t *out_bytes);
#ifdef __cplusplus
}
#endif
#endif