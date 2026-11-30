#if PICO_RP2350
#include "hstx.h"
#if HSTX_CUSTOM_FRAME_SIZE
#include "hstx_scale.h"
#endif
#include "pwm_audio.h"
#include "pico/multicore.h" 
#include "stdio.h"
// Custom changes
volatile bool HSTX_vblank = false;
// The framebuffer, 320x240 RGB555 by default. An app with a wider picture
// (HSTX_MAX_FRAME_WIDTH, see hstx_setFrameSize) gives its size in bytes.
#ifndef HSTX_FRAMEBUFFER_BYTES
#define HSTX_FRAMEBUFFER_BYTES ((MODE_H_ACTIVE_PIXELS / 2) * (MODE_V_ACTIVE_LINES / 2) * 2)
#endif
static uint8_t FRAMEBUFFER[HSTX_FRAMEBUFFER_BYTES] __attribute__((aligned(4)));
// uint16_t ALIGNED HDMIlines[2][MODE_H_ACTIVE_PIXELS] = {0};
static uint8_t *WriteBuf = FRAMEBUFFER;
static uint8_t *DisplayBuf = FRAMEBUFFER;
static uint8_t *LayerBuf = FRAMEBUFFER;
static uint16_t *tilefcols;
static uint16_t *tilebcols;
static volatile int enableScanLines = 0;
static volatile int enableAspectRatio87 = 0;
static volatile int scanlineType = 0;
static volatile int scanlineMode = 0;
#define HRes (MODE_H_ACTIVE_PIXELS / 2) // 320
#define VRes (MODE_V_ACTIVE_LINES / 2)  // 240
// The widest framebuffer hstx_setFrameSize() takes: 320 unless the app's
// CMake sets more (at most 384, see stretch35_line); widths above 320 need
// HSTX_CUSTOM_FRAME_SIZE.
#ifndef HSTX_MAX_FRAME_WIDTH
#define HSTX_MAX_FRAME_WIDTH HRes
#endif
#if HSTX_MAX_FRAME_WIDTH > HRes && !HSTX_CUSTOM_FRAME_SIZE
#error "HSTX_MAX_FRAME_WIDTH above 320 needs HSTX_CUSTOM_FRAME_SIZE=1"
#endif
#if HSTX_CUSTOM_FRAME_SIZE
// The framebuffer layout, width | height << 16; see hstx_setFrameSize(). One
// word, so the scanline callback on core 1 never sees half a change.
#define FRAME_SIZE(w, h) ((uint32_t)(w) | ((uint32_t)(h) << 16))
// with hstx_setFrameSizeStretched(): the 3:5 stretch at any width
#define FRAME_STRETCH 0x80000000u
static volatile uint32_t frameSize = FRAME_SIZE(HRes, VRes);
// A blended line of a custom-size framebuffer (in SRAM, like the callback)
static uint32_t blendLine[HSTX_MAX_FRAME_WIDTH / 2];
#endif
void hstx_waitForVSync(void)
{
    // Wait until the frame counter advances, indicating a new vsync edge.
    // video_frame_count is incremented exactly once per frame in the DMA ISR
    // on core1 (video_output.c), so this guarantees one-frame synchronization
    // without the race conditions of a bool flag approach.
    uint32_t current = video_frame_count;
    while (video_frame_count == current)
    {
        tight_loop_contents();
    }
}

void hstx_paceFrame(bool init)
{
    // Slack-aware pacing to true PCE NTSC rate (59.8261 Hz), not the HDMI
    // signal's 60 Hz. video_frame_count ticks at 60 Hz, so on average we wait
    // 60/59.8261 ≈ 1.00291 vsyncs per emulator frame: most calls advance by 1,
    // and roughly once every 344 frames (~5.7s) we advance by 2 — invisible to
    // the eye but it brings game-side per-vsync logic (music tempo, bullet
    // velocity) into agreement with native PCE timing.
    //
    // If the caller overran a frame, resync to the current counter instead of
    // stalling, which would otherwise harmonic-lock the loop to 30fps.
    static uint32_t target_frame = 0;
    static uint32_t pace_accum = 0;   // scaled by 10000
    if (init)
    {
        target_frame = video_frame_count;
        pace_accum = 0;
    }
    // accum += 60.0 / 59.8261, both scaled by 10000.
    pace_accum += 600000u;
    uint32_t step = pace_accum / 598261u;   // 1 or 2
    pace_accum -= step * 598261u;
    target_frame += step;
    int32_t lag = (int32_t)(video_frame_count - target_frame);
    if (lag < 0)
    {
        // On schedule: wait for the target tick. Signed comparison, not !=:
        // robust even if the counter ever steps past target_frame between
        // checks (a != loop would spin until wrap).
        while ((int32_t)(video_frame_count - target_frame) < 0)
        {
            tight_loop_contents();
        }
    }
    else if (lag > 0)
    {
        // More than one full frame behind: drop the missed frames.
        target_frame = video_frame_count;
    }
    // lag == 0 — a vsync tick landed inside this frame's execution. Do NOT
    // resync: that forgets the tick phase, and in heavy scenes (frame time
    // close to the tick period) nearly every frame spans a tick, so the
    // resync path would let the loop free-run at raw emulation speed
    // (observed: 62/63 fps in Aero Blasters gameplay). Leaving target_frame
    // alone means this frame consumed exactly its one tick and the next call
    // waits as usual — overspeed is impossible, and a genuinely slow frame
    // still passes through without stalling (no 30fps harmonic lock).
}
uint8_t *hstx_getframebuffer(void)
{
    // Return the pointer to the framebuffer
    return WriteBuf;
}

void hstx_setScanLines(int enable)
{
    // Set the scanlines effect flag
    enableScanLines = enable ? 1 : 0;
}

void hstx_setAspectRatio87(int enable)
{
    enableAspectRatio87 = enable ? 1 : 0;
}

void hstx_setScanLineType(int type)
{
    scanlineType = type;
}

uint16_t *__not_in_flash_func(hstx_getlineFromFramebuffer)(int scanline)
{
#if HSTX_CUSTOM_FRAME_SIZE
    return (uint16_t *)(WriteBuf + (scanline * (frameSize & 0xFFFF) * 2));
#else
    return (uint16_t *)(WriteBuf + (scanline * HRes * 2));
#endif
}

#if HSTX_CUSTOM_FRAME_SIZE
bool hstx_setFrameSize(int width, int height)
{
    if (width <= 0 || height <= 0 || (width & 1) || width > HSTX_MAX_FRAME_WIDTH || height > MODE_V_ACTIVE_LINES ||
        (uint32_t)width * (uint32_t)height * 2 > sizeof(FRAMEBUFFER))
        return false;
    // wider than 320: stretched 3:5, rows on two lines each (stretch35_line)
    if (width > HRes && (width % 6 || width * 5 / 3 > MODE_H_ACTIVE_PIXELS || height * 2 > MODE_V_ACTIVE_LINES))
        return false;
    frameSize = FRAME_SIZE(width, height);
    return true;
}
#if HSTX_MAX_FRAME_WIDTH > HRes
bool hstx_setFrameSizeStretched(int width, int height)
{
    if (width <= 0 || height <= 0 || (width & 1) || width > HSTX_MAX_FRAME_WIDTH || height > MODE_V_ACTIVE_LINES ||
        (uint32_t)width * (uint32_t)height * 2 > sizeof(FRAMEBUFFER) || (width / 6) * 10 + (width % 6) * 2 > MODE_H_ACTIVE_PIXELS)
        return false;
    frameSize = FRAME_SIZE(width, height) | FRAME_STRETCH;
    return true;
}
#endif
#endif
void __not_in_flash_func(hstx_vsync_callbackfunc)(void)
{
   HSTX_vblank = true;
}

#if HSTX_CUSTOM_FRAME_SIZE
/// 1:1 pixel doubling of `pairs` source pixel pairs into dst, with the
/// scanline effects described at scanline_callbackfunc() (the same loops as
/// its 320x240 path). Returns the end of the output.
static inline __attribute__((always_inline)) uint32_t *double_pixels(uint32_t *dst, const uint32_t *src,
                                                                     uint32_t pairs, int do_scanline, int stype)
{
    const uint32_t DARKEN_MASK = 0x7BDE7BDEu;
    const uint16_t DM = 0x7BDEu;
    if (stype == 1) {
        for (uint32_t i = 0; i < pairs; i++) {
            uint32_t pair = src[i];
            if (do_scanline) pair = (pair & DARKEN_MASK) >> 1;
            uint32_t px0 = pair & 0xFFFFu;
            uint32_t px1 = pair >> 16;
            // normal pixel in low half, darkened copy in high half
            *dst++ = px0 | (((px0 & DM) >> 1) << 16);
            *dst++ = px1 | (((px1 & DM) >> 1) << 16);
        }
    } else if (do_scanline) {
        for (uint32_t i = 0; i < pairs; i++) {
            uint32_t pair = (src[i] & DARKEN_MASK) >> 1;
            uint32_t px0 = pair & 0xFFFFu;
            uint32_t px1 = pair >> 16;
            *dst++ = px0 | (px0 << 16);
            *dst++ = px1 | (px1 << 16);
        }
    } else {
        for (uint32_t i = 0; i < pairs; i++) {
            uint32_t pair = src[i];
            uint32_t px0 = pair & 0xFFFFu;
            uint32_t px1 = pair >> 16;
            *dst++ = px0 | (px0 << 16);
            *dst++ = px1 | (px1 << 16);
        }
    }
    return dst;
}

#if HSTX_MAX_FRAME_WIDTH > HRes
/// One output line of a framebuffer wider than 320 (pico-cps1: 384x224), or of
/// any width set with hstx_setFrameSizeStretched (pico-cps1's upright view,
/// 224x384): every 3 source pixels become 5 output pixels (2, 2, 1: 384 to
/// 640), a remainder of 2 or 4 pixels is doubled, and the picture is centred
/// between black columns. At most 240 rows: each row on two lines, centred
/// between black lines; more: the rows scaled to the 480 lines, blended as in
/// scale_line. Per 6 source pixels a..f, read as three pairs, the 5 output
/// words are a|a, b|b, c|d, d|e, e|f: the second and the fourth pair as they
/// are. Scanlines as in the 320x240 layout.
static void __not_in_flash_func(stretch35_line)(int load_line, uint32_t w, uint32_t h, uint32_t *buff,
                                                int do_scanline, int stype)
{
    const uint32_t groups = w / 6, rest = (w % 6) / 2; /* pairs after the groups */
    const uint32_t used = groups * 5 + rest * 2;       /* output words */
    const uint32_t border = (MODE_H_ACTIVE_PIXELS / 2 - used) / 2;
    const uint32_t border_r = MODE_H_ACTIVE_PIXELS / 2 - used - border;
    // volatile stores: no call to flash-resident memset (see scale_line)
    volatile uint32_t *bp = buff;
    const uint32_t *src;
    if (2 * h <= MODE_V_ACTIVE_LINES)
    {
        const uint32_t top = (MODE_V_ACTIVE_LINES - 2 * h) / 2;
        if ((uint32_t)load_line < top || (uint32_t)load_line >= top + 2 * h)
        {
            for (uint32_t i = 0; i < MODE_H_ACTIVE_PIXELS / 2; i++)
                bp[i] = 0;
            return;
        }
        const uint32_t row = ((uint32_t)load_line - top) >> 1;
        src = (const uint32_t *)&DisplayBuf[row * w * 2];
    }
    else
    {
        uint32_t q;
        const uint32_t row = hstx_scale_row(load_line, h, MODE_V_ACTIVE_LINES, &q);
        src = (const uint32_t *)&DisplayBuf[row * w * 2];
        if (q)
        {
            hstx_scale_blend(blendLine, src, src + w / 2, w / 2, q);
            src = blendLine;
        }
    }
    for (uint32_t i = 0; i < border; i++)
        bp[i] = 0;
    uint32_t *dst = buff + border;
    const uint32_t DARKEN_MASK = 0x7BDE7BDEu;
    if (stype == 1)
    {
        // LCD: the high half of each output word darkened
        for (uint32_t g = 0; g < groups; g++, src += 3, dst += 5)
        {
            uint32_t p0 = src[0], p1 = src[1], p2 = src[2];
            if (do_scanline)
            {
                p0 = (p0 & DARKEN_MASK) >> 1;
                p1 = (p1 & DARKEN_MASK) >> 1;
                p2 = (p2 & DARKEN_MASK) >> 1;
            }
            const uint32_t d0 = (p0 & DARKEN_MASK) >> 1, d1 = (p1 & DARKEN_MASK) >> 1, d2 = (p2 & DARKEN_MASK) >> 1;
            dst[0] = (p0 & 0xFFFFu) | (d0 << 16);
            dst[1] = (p0 >> 16) | (d0 & 0xFFFF0000u);
            dst[2] = (p1 & 0xFFFFu) | (d1 & 0xFFFF0000u);
            dst[3] = (p1 >> 16) | (d2 << 16);
            dst[4] = (p2 & 0xFFFFu) | (d2 & 0xFFFF0000u);
        }
    }
    else if (do_scanline)
    {
        for (uint32_t g = 0; g < groups; g++, src += 3, dst += 5)
        {
            const uint32_t p0 = (src[0] & DARKEN_MASK) >> 1, p1 = (src[1] & DARKEN_MASK) >> 1,
                           p2 = (src[2] & DARKEN_MASK) >> 1;
            dst[0] = (p0 & 0xFFFFu) | (p0 << 16);
            dst[1] = (p0 >> 16) | (p0 & 0xFFFF0000u);
            dst[2] = p1;
            dst[3] = (p1 >> 16) | (p2 << 16);
            dst[4] = p2;
        }
    }
    else
    {
        for (uint32_t g = 0; g < groups; g++, src += 3, dst += 5)
        {
            const uint32_t p0 = src[0], p1 = src[1], p2 = src[2];
            dst[0] = (p0 & 0xFFFFu) | (p0 << 16);
            dst[1] = (p0 >> 16) | (p0 & 0xFFFF0000u);
            dst[2] = p1;
            dst[3] = (p1 >> 16) | (p2 << 16);
            dst[4] = p2;
        }
    }
    if (rest)
        dst = double_pixels(dst, src, rest, do_scanline, stype);
    bp = dst;
    for (uint32_t i = 0; i < border_r; i++)
        bp[i] = 0;
}
#endif

/// One output line of a w x h framebuffer (stride w) other than 320x240: the
/// rows are scaled to the 480 lines as described in hstx_scale.h, and each
/// pixel is doubled between black borders of (640 - 2w) / 2 pixels. Scanlines
/// darken the odd output lines, as in the 320x240 layout.
static void __not_in_flash_func(scale_line)(int load_line, uint32_t w, uint32_t h, uint32_t *buff,
                                            int do_scanline, int stype)
{
    uint32_t q;
    const uint32_t row = hstx_scale_row(load_line, h, MODE_V_ACTIVE_LINES, &q);
    const uint32_t pairs = w / 2;
    const uint32_t *src = (const uint32_t *)&DisplayBuf[row * w * 2];
    if (q)
    {
        hstx_scale_blend(blendLine, src, src + pairs, pairs, q);
        src = blendLine;
    }

    // Borders in words. Volatile stores, so GCC cannot turn the loops into a
    // call to flash-resident memset (see the 8:7 path below).
    const uint32_t border = (HRes - w) / 2;
    volatile uint32_t *bp = buff;
    for (uint32_t i = 0; i < border; i++)
        bp[i] = 0;
    bp = double_pixels(buff + border, src, pairs, do_scanline, stype);
    for (uint32_t i = 0; i < border; i++)
        bp[i] = 0;
}
#endif

/// Per-scanline callback invoked by the HSTX video output on core 1.
/// Converts one row of the 320x240 RGB555 framebuffer into a 640-pixel
/// output scanline in `buff`, applying vertical line-doubling, optional
/// scanline darkening, and either 1:1 or 8:7 horizontal scaling.
///
/// Framebuffer layout : 320 x 240 pixels (the default), 16 bpp (RGB555),
///                      row stride = MODE_H_ACTIVE_PIXELS bytes (640).
/// Output             : 640 x 480, each framebuffer row used twice
///                      (load_line >> 1 maps two output lines to one row).
///
/// Darkening math     : halve every RGB555 channel in one step by masking
///                      out the per-channel LSB and shifting right:
///                        dark(px) = (px & 0x7BDE) >> 1
///                      For a pair of pixels packed in a uint32_t:
///                        dark(pair) = (pair & 0x7BDE7BDE) >> 1
///
/// Scanline effects (active only when enableScanLines != 0):
///   stype 0 (Simple) : darken the entire odd output line by 50 %.
///   stype 1 (LCD)    : darken every other *output column* (the high
///                       half of each uint32_t word) on all lines;
///                       odd lines are additionally darkened by 50 %
///                       before the column effect is applied.
///
/// Two horizontal scaling paths:
///
/// -- 8:7 PAR (enableAspectRatio87) --
///   Source  : 252 pixels starting at offset 34 (clips 2 px overscan each
///             side of the NES 256-pixel output centred at column 32).
///   Output  : 32 px black + 576 px scaled + 32 px black = 640.
///
///   Bresenham-style integer scaling stretches 7 source pixels into 16
///   output pixels (ratio 16/7).  Each pixel needs at least 2 copies
///   (7 x 2 = 14); the 2 remaining slots are distributed as evenly as
///   possible, giving the pattern [2, 2, 3, 2, 2, 3, 2]:
///
///     p0 p0 | p1 p1 | p2 p2 p2 | p3 p3 | p4 p4 | p5 p5 p5 | p6 p6
///      2       2        3          2        2        3          2   = 16
///
///   Each uint32_t word packs two output pixels (low + high half):
///     word 0: p0 | p0    word 1: p1 | p1    word 2: p2 | p2
///     word 3: p2 | p3    word 4: p3 | p4    word 5: p4 | p5
///     word 6: p5 | p5    word 7: p6 | p6
///
///   This repeats 36 times (36 x 7 = 252 src, 36 x 16 = 576 dst).
///
/// -- 1:1 pixel doubling --
///   Each source pixel is written twice (low and high half of a uint32_t).
///   320 source pixels -> 640 output pixels, 160 loop iterations (reading
///   two source pixels per uint32_t).
///
/// Any other framebuffer size (hstx_setFrameSize, HSTX_CUSTOM_FRAME_SIZE)
/// goes to scale_line(). A magnified window (hstx_setZoom, HSTX_ZOOM) has a
/// callback of its own, zoom_scanline_callback(), which hands this one the
/// lines it does not cover.
void __not_in_flash_func(scanline_callbackfunc)(uint32_t v_scanline, uint32_t active_line, uint32_t *buff)
{
    int load_line = v_scanline - (MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES);
    if (load_line < 0 || load_line >= MODE_V_ACTIVE_LINES)
        return;

    HSTX_vblank = false;
    __dmb();

#if HSTX_CUSTOM_FRAME_SIZE
    const uint32_t size = frameSize;
#if HSTX_MAX_FRAME_WIDTH > HRes
    if ((size & 0xFFFF) > HRes || (size & FRAME_STRETCH))
    {
        stretch35_line(load_line, size & 0xFFFF, (size >> 16) & 0x7FFF, buff, (load_line & 1) && enableScanLines,
                       enableScanLines ? scanlineType : 0);
        return;
    }
#endif
    if (size != FRAME_SIZE(HRes, VRes))
    {
        scale_line(load_line, size & 0xFFFF, size >> 16, buff, (load_line & 1) && enableScanLines,
                   enableScanLines ? scanlineType : 0);
        return;
    }
#endif

    int Line_dup = load_line >> 1;
    const uint32_t DARKEN_MASK = 0x7BDE7BDEu;
    const uint16_t DM = 0x7BDEu;
    int is_odd_line = load_line & 1;
    int do_scanline = is_odd_line && enableScanLines;
    int stype = enableScanLines ? scanlineType : 0;

    if (enableAspectRatio87) {
        const uint16_t *sp = (const uint16_t *)&DisplayBuf[Line_dup * MODE_H_ACTIVE_PIXELS] + 34;
        uint32_t *dp = buff;

        // 32 px left black border (16 uint32_t words). Volatile stores so GCC
        // cannot replace the loop with a call to flash-resident memset: this
        // runs in the scanline DMA IRQ, and a flash fetch here can stall
        // behind QMI traffic (e.g. a CHD hunk decompress hammering PSRAM),
        // blowing the line-fill deadline and scanning out a corrupt line.
        volatile uint32_t *bp = dp;
        for (int i = 0; i < 16; i++)
            bp[i] = 0;
        dp += 16;

        if (stype == 1) {
            for (int g = 0; g < 36; g++) {
                uint32_t p0=*sp++,p1=*sp++,p2=*sp++,p3=*sp++,p4=*sp++,p5=*sp++,p6=*sp++;
                if (do_scanline) {
                    p0=(p0&DM)>>1; p1=(p1&DM)>>1; p2=(p2&DM)>>1; p3=(p3&DM)>>1;
                    p4=(p4&DM)>>1; p5=(p5&DM)>>1; p6=(p6&DM)>>1;
                }
                uint32_t d0=(p0&DM)>>1,d1=(p1&DM)>>1,d2=(p2&DM)>>1,d3=(p3&DM)>>1;
                uint32_t d4=(p4&DM)>>1,d5=(p5&DM)>>1,d6=(p6&DM)>>1;
                // [2,2,2,3,2,2,3] pattern: normal pixel in low half, darkened in high half
                *dp++=p0|(d0<<16); *dp++=p1|(d1<<16);
                *dp++=p2|(d2<<16); *dp++=p2|(d3<<16);
                *dp++=p3|(d4<<16); *dp++=p4|(d5<<16);
                *dp++=p5|(d5<<16); *dp++=p6|(d6<<16);
            }
        } else if (do_scanline) {
            for (int g = 0; g < 36; g++) {
                uint32_t p0=(*sp++&DM)>>1,p1=(*sp++&DM)>>1,p2=(*sp++&DM)>>1;
                uint32_t p3=(*sp++&DM)>>1,p4=(*sp++&DM)>>1,p5=(*sp++&DM)>>1;
                uint32_t p6=(*sp++&DM)>>1;
                *dp++=p0|(p0<<16); *dp++=p1|(p1<<16);
                *dp++=p2|(p2<<16); *dp++=p2|(p3<<16);
                *dp++=p3|(p4<<16); *dp++=p4|(p5<<16);
                *dp++=p5|(p5<<16); *dp++=p6|(p6<<16);
            }
        } else {
            for (int g = 0; g < 36; g++) {
                uint32_t p0=*sp++,p1=*sp++,p2=*sp++,p3=*sp++,p4=*sp++,p5=*sp++,p6=*sp++;
                *dp++=p0|(p0<<16); *dp++=p1|(p1<<16);
                *dp++=p2|(p2<<16); *dp++=p2|(p3<<16);
                *dp++=p3|(p4<<16); *dp++=p4|(p5<<16);
                *dp++=p5|(p5<<16); *dp++=p6|(p6<<16);
            }
        }

        // 32 px right black border (volatile: see left border above)
        bp = dp;
        for (int i = 0; i < 16; i++)
            bp[i] = 0;
        dp += 16;
    } else {
        const uint32_t *src = (const uint32_t *)&DisplayBuf[Line_dup * MODE_H_ACTIVE_PIXELS];
        uint32_t *dst = buff;
        const uint32_t iters = MODE_H_ACTIVE_PIXELS / 4; // 160

        if (stype == 1) {
            for (uint32_t i = 0; i < iters; i++) {
                uint32_t pair = src[i];
                if (do_scanline) pair = (pair & DARKEN_MASK) >> 1;
                uint32_t px0 = pair & 0xFFFFu;
                uint32_t px1 = pair >> 16;
                // normal pixel in low half, darkened copy in high half
                *dst++ = px0 | (((px0 & DM) >> 1) << 16);
                *dst++ = px1 | (((px1 & DM) >> 1) << 16);
            }
        } else if (do_scanline) {
            for (uint32_t i = 0; i < iters; i++) {
                uint32_t pair = (src[i] & DARKEN_MASK) >> 1;
                uint32_t px0 = pair & 0xFFFFu;
                uint32_t px1 = pair >> 16;
                *dst++ = px0 | (px0 << 16);
                *dst++ = px1 | (px1 << 16);
            }
        } else {
            for (uint32_t i = 0; i < iters; i++) {
                uint32_t pair = src[i];
                uint32_t px0 = pair & 0xFFFFu;
                uint32_t px1 = pair >> 16;
                *dst++ = px0 | (px0 << 16);
                *dst++ = px1 | (px1 << 16);
            }
        }
    }
}

#if HSTX_ZOOM
// The magnified window (hstx_setZoom, hstx_zoom.h). While it is on, the video
// output calls zoom_scanline_callback() instead of scanline_callbackfunc(), so
// the latter, and every app without HSTX_ZOOM, stays exactly as it was.
//
// Only built with HSTX_ZOOM=1, so an app without the zoom carries none of it.
// The callback runs from SRAM, like scanline_callbackfunc(): it must not wait
// for flash while the scan-out needs its line.

// The zoom mode, and the window as x/2 | y << 8 | w/2 << 16 | h << 24: one word,
// so the callback never sees half a window. hstx_zoom_line() refuses a mode
// and window that do not fit together, for the moment between the stores.
static volatile uint32_t zoomMode = HSTX_ZOOM_OFF;
static volatile uint32_t zoomWindow = 0;

/// The scanline callback while a window is magnified. Optimised for size: at
/// -O3 GCC unrolls and versions the loops of hstx_zoom_line() into twice the
/// code, for work that takes a fraction of the line time either way.
static void __attribute__((optimize("Os"))) __not_in_flash_func(zoom_scanline_callback)(uint32_t v_scanline,
                                                                                   uint32_t active_line,
                                                                                   uint32_t *buff)
{
    const int load_line = v_scanline - (MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES);
    const uint32_t win = zoomWindow;
    if (load_line >= 0 && load_line < MODE_V_ACTIVE_LINES &&
#if HSTX_CUSTOM_FRAME_SIZE
        frameSize == FRAME_SIZE(HRes, VRes) && // the 320x240 layout only
#endif
        hstx_zoom_line(load_line, (const uint16_t *)DisplayBuf, HRes, zoomMode, (win & 0xFF) * 2, (win >> 8) & 0xFF,
                       ((win >> 16) & 0xFF) * 2, win >> 24, buff, enableScanLines, scanlineType))
    {
        HSTX_vblank = false;
        return;
    }
    // above or below the window, or in the vertical blank: as usual
    scanline_callbackfunc(v_scanline, active_line, buff);
}

bool hstx_setZoom(int mode, int x, int y, int w, int h)
{
    if (mode == HSTX_ZOOM_OFF)
    {
        video_output_set_scanline_callback(scanline_callbackfunc);
        zoomMode = HSTX_ZOOM_OFF;
        return true;
    }
    if ((mode != HSTX_ZOOM_3X && mode != HSTX_ZOOM_10_3 && !(HSTX_ZOOM_WITH_5_2 && mode == HSTX_ZOOM_5_2) &&
         !(HSTX_ZOOM_WITH_15_7 && mode == HSTX_ZOOM_15_7)) ||
        x < 0 || y < 0 || w <= 0 || h <= 0 || (x & 1) || (w & 1) || x + w > HRes || y + h > VRes ||
        hstx_zoom_words(mode, w) > HRes || hstx_zoom_lines(mode, h) > MODE_V_ACTIVE_LINES)
    {
        video_output_set_scanline_callback(scanline_callbackfunc);
        zoomMode = HSTX_ZOOM_OFF;
        return false;
    }
    zoomWindow = (uint32_t)(x / 2) | (uint32_t)y << 8 | (uint32_t)(w / 2) << 16 | (uint32_t)h << 24;
    zoomMode = mode;
    __dmb();
    video_output_set_scanline_callback(zoom_scanline_callback);
    return true;
}
#endif

extern volatile uint32_t video_frame_count;
uint32_t hstx_getframecounter(void)
{
    return video_frame_count;
}

void __not_in_flash_func(hstx_push_audio_sample)(const int left, const int right)
{
    pwm_audio_push(left, right); // the PWM audio jack plays the same samples (no-op without one)
    static int g_hdmi_audio_frame_counter = 0;
    static audio_sample_t acc_buf[4];
    static int acc_count = 0;
    static  uint32_t video_frame_count = 0;
    // Masked index + >= reset: if two producers ever race this function
    // (menu wavplayer on core0 vs a core1 mixer), a lost update could step
    // acc_count past 4 — with an exact == check that would never reset
    // again and acc_buf[acc_count] would write through adjacent memory at
    // the audio sample rate. The mask bounds every write; >= guarantees
    // the reset. Costs one AND per sample.
    acc_buf[acc_count & 3].left = left;
    acc_buf[acc_count & 3].right = right;
    acc_count++;
    if (acc_count >= 4)
    {
        if (hstx_di_queue_get_level() >= HSTX_AUDIO_DI_HIGH_WATERMARK)
        {
            acc_count = 0;
            return;
        }
        hstx_packet_t packet;
        // _cs variant: carries IEC 60958 channel status with a valid
        // sample-frequency code. Strict HDMI sinks mute all-zero channel
        // status even with a correct Audio InfoFrame; lax sinks (capture
        // cards) decode it but with glitches.
        g_hdmi_audio_frame_counter = hstx_packet_set_audio_samples_cs(&packet, acc_buf, 4, g_hdmi_audio_frame_counter);

        hstx_data_island_t island;
        hstx_encode_data_island(&island, &packet, false, true);
        (void)hstx_di_queue_push(&island);
        acc_count = 0;
    }
}
// core1 boot stack — two variants:
//
// Opt-in (HSTX_CORE1_STACK_IN_SCRATCH_X=1, set by the app's CMake): use
// the linker-reserved SCRATCH_X region (__StackOneBottom..__StackOneTop,
// PICO_CORE1_STACK_SIZE bytes) — the stack multicore_launch_core1()'s
// default path would use, which sits idle because this driver always
// launches with an explicit stack. Returns 4 KB of .bss to the app's
// SRAM heap, and the dedicated scratch bank has no bus contention with
// DMA or core0. Apps opting in should also set PICO_CORE1_STACK_SIZE=4096
// to claim the full bank — the default (= PICO_STACK_SIZE, typically
// 3072) leaves only 3 KB, which is tight for the resync path's core1
// printf (newlib vfprintf uses 1-2 KB). First user: pico_snesPlus.
//
// Default: the original 4 KB static buffer, so existing emulators keep
// byte-identical behavior without needing CMake changes. Either way,
// emulators needing a deeper stack (pico-pcePlus CHD: ~8 KB) relaunch
// onto a caller-owned buffer via hstx_restart_core1().
static bool s_hstx_dvi_mode = false;

#if HSTX_CORE1_STACK_IN_SCRATCH_X
extern uint32_t __StackOneBottom[];
extern uint32_t __StackOneTop[];

void *hstx_default_core1_stack(size_t *out_bytes)
{
    if (out_bytes)
        *out_bytes = (size_t)((uintptr_t)__StackOneTop - (uintptr_t)__StackOneBottom);
    return __StackOneBottom;
}
#else
static uint32_t core1_stack[1024] __attribute__((aligned(8)));

void *hstx_default_core1_stack(size_t *out_bytes)
{
    if (out_bytes) *out_bytes = sizeof(core1_stack);
    return core1_stack;
}
#endif

void hstx_init(bool dviOnly)
{
    s_hstx_dvi_mode = dviOnly;
    video_output_set_dvi_mode(dviOnly);
    hstx_di_queue_init();
    video_output_set_vsync_callback(hstx_vsync_callbackfunc);
    video_output_init(640, 480);
    pico_hdmi_set_audio_sample_rate(44100);
    video_output_set_scanline_callback(scanline_callbackfunc);
    size_t stack_bytes;
    uint32_t *stack = (uint32_t *)hstx_default_core1_stack(&stack_bytes);
    multicore_launch_core1_with_stack(video_output_core1_run, stack, stack_bytes);
    printf("Pico HDMI initialized.\n");
}

// Tear HSTX + core1 down and relaunch core1 with a different stack buffer.
// Used by pico-pcePlus to grow core1's stack to ~8 KB only when a CHD CD
// game is mounted — libchdr's chd_read uses ~6-10 KB and overflows the
// default stack (PICO_CORE1_STACK_SIZE in SCRATCH_X) otherwise. The caller owns new_stack
// (must be 8-byte aligned) and is responsible for freeing it once hstx is
// restarted onto a different stack again. Passing the pointer returned by
// hstx_default_core1_stack() restores the boot-time stack.
void hstx_restart_core1(uint32_t *new_stack, size_t new_stack_bytes)
{
    // Capture the caller-configured audio rate BEFORE teardown:
    // video_output_init below resets it to a 48 kHz default, and the
    // hardcoded 44100 that used to be here silently clobbered emulators
    // running any other rate.
    uint32_t audio_rate = pico_hdmi_get_audio_sample_rate();

    video_output_stop();
    multicore_reset_core1();

    // Repeat the init steps that video_output_stop undid. The scanline /
    // vsync callbacks set via the setters are not cleared by stop, but
    // hstx_di_queue / video_output_init reprogram the parts that were
    // physically torn down.
    video_output_set_dvi_mode(s_hstx_dvi_mode);
    hstx_di_queue_init();
    video_output_set_vsync_callback(hstx_vsync_callbackfunc);
    video_output_init(640, 480);
    pico_hdmi_set_audio_sample_rate(audio_rate);
    video_output_set_scanline_callback(scanline_callbackfunc);

    multicore_launch_core1_with_stack(video_output_core1_run, new_stack, new_stack_bytes);
}
#endif