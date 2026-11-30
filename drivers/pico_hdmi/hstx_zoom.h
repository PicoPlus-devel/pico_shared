#ifndef HSTX_ZOOM_H
#define HSTX_ZOOM_H
/*
 * A magnified window of the 320x240 framebuffer, for hstx_setZoom()
 * (HSTX_ZOOM=1 in the app's CMake). Plain C without SDK dependencies, so a
 * host-side preview can produce the same picture as the scanline callback.
 *
 * The framebuffer is shown as usual (each pixel on 2x2 output pixels), except
 * where the window, magnified and centred on the 640x480 output, covers it:
 *   HSTX_ZOOM_3X   each window pixel on 3x3 output pixels. 160x144 becomes
 *                  480x432, with 80 columns and 24 lines of the rest around it.
 *   HSTX_ZOOM_10_3 every 3 window pixels on 10 output pixels, both ways, in
 *                  the pattern 3, 3, 4. 160x144 becomes 534x480: the full
 *                  height, with 52 and 54 columns of the rest beside it.
 *   HSTX_ZOOM_5_2  every 2 window pixels on 5 output pixels, both ways, in
 *                  the pattern 3, 2; the width a multiple of 4. 256x192
 *                  becomes 640x480: the whole screen. Only built with
 *                  HSTX_ZOOM_WITH_5_2=1 as well, so the apps that do not use
 *                  it keep the smaller scanline callback.
 *   HSTX_ZOOM_15_7 every 7 window pixels on 15 output pixels, both ways, in
 *                  the pattern 3, 2, 2, 2, 2, 2, 2; pixels past the last 14
 *                  on 2. 256x224 becomes 548x480: the full height, with 46
 *                  columns of the rest each side. Only built with
 *                  HSTX_ZOOM_WITH_15_7=1 as well.
 * The picture under the window is not shown; the window itself must lie in
 * that part, as a 160x144 game at (80, 48) does.
 *
 * Scanlines as in the 320x240 layout, over the whole output, window included:
 * Simple darkens every odd output line, LCD also every odd output column. So
 * they are as regular as in the normal layout, and the window blends with the
 * rest beside it.
 *
 * The functions are always inlined: the scanline callback runs from RAM and
 * must not call into flash.
 */
#include <stdint.h>
#include <stdbool.h>

#define HSTX_ZOOM_INLINE static inline __attribute__((always_inline))

enum
{
    HSTX_ZOOM_OFF = 0,
    HSTX_ZOOM_3X = 1,
    HSTX_ZOOM_10_3 = 2,
    HSTX_ZOOM_5_2 = 3,  // with HSTX_ZOOM_WITH_5_2=1
    HSTX_ZOOM_15_7 = 4, // with HSTX_ZOOM_WITH_15_7=1
};

#ifndef HSTX_ZOOM_WITH_5_2
#define HSTX_ZOOM_WITH_5_2 0
#endif
#ifndef HSTX_ZOOM_WITH_15_7
#define HSTX_ZOOM_WITH_15_7 0
#endif

#define HSTX_ZOOM_OUT_WORDS 320 // two output pixels per word: 640
#define HSTX_ZOOM_OUT_LINES 480
#define HSTX_ZOOM_DARK16 0x7BDEu // (px & mask) >> 1 halves each RGB555 channel

/// Output words (of two pixels) taken by a window row of w pixels.
HSTX_ZOOM_INLINE uint32_t hstx_zoom_words(uint32_t mode, uint32_t w)
{
    if (mode == HSTX_ZOOM_3X)
        return w * 3 / 2;
#if HSTX_ZOOM_WITH_5_2
    if (mode == HSTX_ZOOM_5_2)
        return (w & 3) ? 0xFFFFu : w / 4 * 5; // 4 pixels on 5 words; other widths do not fit
#endif
#if HSTX_ZOOM_WITH_15_7
    if (mode == HSTX_ZOOM_15_7)
        return (w / 14) * 15 + w % 14; // 14 pixels on 15 words, the rest on one each
#endif
    // 3 pixels on 5 words; 1 or 2 left over on 2 or 3 words (4 or 6 pixels)
    const uint32_t rest = w % 3;
    return (w / 3) * 5 + (rest ? rest + 1 : 0);
}

/// Output lines taken by h window rows.
HSTX_ZOOM_INLINE uint32_t hstx_zoom_lines(uint32_t mode, uint32_t h)
{
#if HSTX_ZOOM_WITH_5_2
    if (mode == HSTX_ZOOM_5_2)
        return (h * 5 + 1) / 2;
#endif
#if HSTX_ZOOM_WITH_15_7
    if (mode == HSTX_ZOOM_15_7)
        return (h * 15 + 6) / 7;
#endif
    return mode == HSTX_ZOOM_3X ? h * 3 : (h * 10 + 2) / 3;
}

/// Output line `line` (0..479) into `buff` (320 words), for a framebuffer `fb`
/// of `stride` pixels per row with the w x h window at (x, y) magnified by
/// `mode`. Returns false, writing nothing, for a line above or below the
/// magnified window, or a window that does not fit; the caller then shows the
/// line as usual. scanlines: the effect is on; stype 1 is LCD, else Simple.
HSTX_ZOOM_INLINE bool hstx_zoom_line(uint32_t line, const uint16_t *fb, uint32_t stride, uint32_t mode,
                                     uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t *buff,
                                     int scanlines, int stype)
{
    const uint32_t lines = hstx_zoom_lines(mode, h);
    const uint32_t used = hstx_zoom_words(mode, w);
    if (lines > HSTX_ZOOM_OUT_LINES || used > HSTX_ZOOM_OUT_WORDS)
        return false;
    const uint32_t top = (HSTX_ZOOM_OUT_LINES - lines) / 2;
    if (line < top || line >= top + lines)
        return false;

    // The window row on this line
    const uint32_t l = line - top;
    uint32_t row = mode == HSTX_ZOOM_3X ? l / 3 : l * 3 / 10;
#if HSTX_ZOOM_WITH_5_2
    if (mode == HSTX_ZOOM_5_2)
        row = l * 2 / 5;
#endif
#if HSTX_ZOOM_WITH_15_7
    if (mode == HSTX_ZOOM_15_7)
        row = l * 7 / 15;
#endif

    // Scanlines as in the 320x240 layout, over the whole line: Simple darkens
    // the odd output lines, LCD also the second pixel of each output pair (the
    // high half of each word). By mask and shift, (px & 0x7BDE) >> 1, or by
    // 0xFFFF and 0 for none, instead of branches.
    const uint32_t dark = scanlines && (line & 1);
    const uint32_t m = dark ? HSTX_ZOOM_DARK16 : 0xFFFFu;
    const uint32_t lcd = scanlines && stype == 1;
    const uint32_t lm = lcd ? HSTX_ZOOM_DARK16 : 0xFFFFu;
#define HSTX_ZOOM_PX(v) (((uint32_t)(v) & m) >> dark) /* a pixel on this line */
#define HSTX_ZOOM_HI(p) ((((p) & lm) >> lcd) << 16)   /* the second of a pair */

    // The rest of the framebuffer row beside the window, each pixel on one
    // word as in the 320x240 layout: words 0..left-1, then right..319. Volatile
    // stores, so GCC cannot turn the loop into a call into flash.
    const uint32_t left = (HSTX_ZOOM_OUT_WORDS - used) / 2;
    const uint32_t right = left + used;
    {
        const uint16_t *rest = fb + (line >> 1) * stride;
        volatile uint32_t *bp = buff;
        for (uint32_t i = 0, end = left; i < HSTX_ZOOM_OUT_WORDS; i++)
        {
            if (i == end)
            {
                i = right;
                end = HSTX_ZOOM_OUT_WORDS;
                if (i == end)
                    break;
            }
            const uint32_t p = HSTX_ZOOM_PX(rest[i]);
            bp[i] = p | HSTX_ZOOM_HI(p);
        }
    }

    // The window, pixel by pixel: a pair a, b on 3 words (a|a, a|b, b|b),
    // then in 10/3 a single pixel c on 2 (c|c, c|c): 3 pixels on 10. 3x has
    // only pairs (w even); 10/3 ends with 1 or 2 pixels left over on 4 or 6.
    const uint16_t *src = fb + (y + row) * stride + x;
    uint32_t *dst = buff + left;
#if HSTX_ZOOM_WITH_5_2
    if (mode == HSTX_ZOOM_5_2)
    {
        // 4 pixels a, b, c, d on 5 words: a|a, a|b, b|c, c|c, d|d (3, 2, 3, 2)
        for (uint32_t i = 0; i < w; i += 4, dst += 5)
        {
            const uint32_t a = HSTX_ZOOM_PX(src[i]), b = HSTX_ZOOM_PX(src[i + 1]);
            const uint32_t c = HSTX_ZOOM_PX(src[i + 2]), d = HSTX_ZOOM_PX(src[i + 3]);
            dst[0] = a | HSTX_ZOOM_HI(a);
            dst[1] = a | HSTX_ZOOM_HI(b);
            dst[2] = b | HSTX_ZOOM_HI(c);
            dst[3] = c | HSTX_ZOOM_HI(c);
            dst[4] = d | HSTX_ZOOM_HI(d);
        }
    }
    else
#endif
#if HSTX_ZOOM_WITH_15_7
    if (mode == HSTX_ZOOM_15_7)
    {
        // 14 pixels a..n on 15 words (30 pixels, 3, 2, 2, 2, 2, 2, 2 twice):
        // a|a, a|b, b|c, ... g|h, then h|h, i|i, ... n|n. After the last
        // 14, any pixels left over on one word each.
        uint32_t i = 0;
        for (; i + 14 <= w; i += 14, dst += 15)
        {
            uint32_t prev = HSTX_ZOOM_PX(src[i]);
            dst[0] = prev | HSTX_ZOOM_HI(prev);
            for (uint32_t k = 1; k < 8; k++)
            {
                const uint32_t p = HSTX_ZOOM_PX(src[i + k]);
                dst[k] = prev | HSTX_ZOOM_HI(p);
                prev = p;
            }
            for (uint32_t k = 8; k < 15; k++)
            {
                const uint32_t p = HSTX_ZOOM_PX(src[i + k - 1]);
                dst[k] = p | HSTX_ZOOM_HI(p);
            }
        }
        for (; i < w; i++)
        {
            const uint32_t p = HSTX_ZOOM_PX(src[i]);
            *dst++ = p | HSTX_ZOOM_HI(p);
        }
    }
    else
#endif
    {
        uint32_t i = 0;
        while (i < w)
        {
            const uint32_t a = HSTX_ZOOM_PX(src[i]);
            if (i + 1 < w)
            {
                const uint32_t b = HSTX_ZOOM_PX(src[i + 1]);
                const uint32_t hb = HSTX_ZOOM_HI(b);
                dst[0] = a | HSTX_ZOOM_HI(a);
                dst[1] = a | hb;
                dst[2] = b | hb;
                dst += 3;
                i += 2;
                if (mode == HSTX_ZOOM_3X)
                    continue;
                if (i == w)
                    break;
                // 10/3: the third pixel of the group, on 4
                const uint32_t c = HSTX_ZOOM_PX(src[i]);
                dst[0] = dst[1] = c | HSTX_ZOOM_HI(c);
                dst += 2;
                i++;
            }
            else
            {
                // 10/3: a last pixel on its own, on 4
                dst[0] = dst[1] = a | HSTX_ZOOM_HI(a);
                i++;
            }
        }
    }
#undef HSTX_ZOOM_PX
#undef HSTX_ZOOM_HI
    return true;
}

#endif // HSTX_ZOOM_H
