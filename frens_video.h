// Display layer: one API for the three video back-ends, chosen at compile time.
//
//   HSTX     HDMI through the RP2350's HSTX peripheral (drivers/pico_hdmi), RGB555 framebuffer
//   LCD      SPI LCD of the Fruit Jam Touch Deck (drivers/pico_lcd), the same API as HSTX
//   LCD_LINES  SPI LCD on an RP2040 (drivers/pico_lcd/lcd_lines.h): a line queue as on
//            PicoDVI, RGB444, no framebuffer
//   PICODVI  pico_lib/dvi, TMDS bit-banged by core1, RGB444; a line queue on the RP2040,
//            a framebuffer or the line queue on an RP2350 without HSTX pins
//
// Every function here is __force_inline and expands, per back-end, to the code an app would
// write with #if HSTX itself: there is no function pointer, no virtual call and no extra
// memory. A helper that is never called produces no code. The capability macros
// (FRENS_VIDEO_*) are in frens_display.h, the pixel format in frens_pixel.h; both can be used
// from C. This header is C++ only, as the PicoDVI driver is a C++ class.
//
// What stays with each back-end on purpose: core1 loops and interrupt handlers, beam timing
// (FRENS_VIDEO_HAS_BEAM), LCD presentation (display_sync.h), flashstore, and set-up of the
// display (Frens::initAll, applyScreenMode, scanlines).
#ifndef FRENS_VIDEO_H
#define FRENS_VIDEO_H // before the include below, so either header can be included first

#ifndef __cplusplus
#error "frens_video.h is C++ only; C code can use frens_display.h and frens_pixel.h"
#endif

#include "FrensHelpers.h"
#include "frens_pixel.h"
#include <pico/platform.h>

namespace Frens::Video
{
    // ---- frame ----------------------------------------------------------------------------

    // Frames shown since the display started (the 60 Hz frame counter).
    __force_inline uint32_t frameCount()
    {
#if FRENS_VIDEO_PICODVI
        return dvi_->getFrameCounter();
#elif FRENS_LCD_LINES
        return lcd_lines_frame_count();
#else
        return hstx_getframecounter();
#endif
    }

    // ---- framebuffer ----------------------------------------------------------------------

    // True when lines are written into a framebuffer: always on HSTX and the LCD, never on the
    // RP2040, and on an RP2350 with PicoDVI when the app asked initAll() for one.
    __force_inline bool fbActive()
    {
#if FRENS_VIDEO_FB_ALWAYS
        return true;
#elif FRENS_VIDEO_FB_RUNTIME
        return Frens::isFrameBufferUsed();
#else
        return false;
#endif
    }

#if FRENS_VIDEO_HAS_FRAMEBUFFER
    // The whole framebuffer, row 0 first. Like fbLine(), only where a framebuffer exists, and on
    // PicoDVI only while fbActive() is true.
    __force_inline uint16_t *fbBase()
    {
#if FRENS_VIDEO_FB_ALWAYS
        return (uint16_t *)hstx_getframebuffer();
#else
        return Frens::framebuffer;
#endif
    }

    // Row y of the framebuffer. Not declared where no framebuffer exists (RP2040), so using it
    // there is a compile error rather than a wrong pointer. On PicoDVI only valid while
    // fbActive() is true, and always at the 320-pixel stride: an app that changes the PicoDVI
    // layout (Frens::setFrameSize) reads its rows with Frens::getFrameBufferLine(). On HDMI and
    // the LCD the driver's current layout applies.
    __force_inline uint16_t *fbLine(int y)
    {
#if FRENS_VIDEO_FB_ALWAYS
        return hstx_getlineFromFramebuffer(y);
#else
        return &Frens::framebuffer[y * SCREENWIDTH];
#endif
    }
#endif

    // ---- one output line: lineBegin(), write line.px, lineEnd() ----------------------------

    // On a line queue (PicoDVI, the RP2040 LCD) lineBegin() waits for a free line buffer,
    // which is what paces an emulator there; lineEnd() hands the line to core1. In a framebuffer
    // both only compute the address. Keep the Line where the app keeps its line pointer today.
    struct Line
    {
        uint16_t *px; // first pixel of the line
#if FRENS_VIDEO_PICODVI
        dvi::DVI::LineBuffer *lb; // the queued buffer, only while the line queue is used
#endif
    };

    __force_inline void lineBegin(Line &line, int y)
    {
#if FRENS_VIDEO_FB_ALWAYS
        line.px = hstx_getlineFromFramebuffer(y);
#elif FRENS_LCD_LINES
        (void)y;
        line.px = lcd_lines_get();
#else
#if FRENS_VIDEO_FB_RUNTIME
        line.lb = nullptr;
        if (Frens::isFrameBufferUsed())
        {
            line.px = fbLine(y);
            return;
        }
#endif
        line.lb = dvi_->getLineBuffer();
        line.px = line.lb->data();
#endif
    }

    __force_inline void lineEnd(Line &line, int y)
    {
#if FRENS_LCD_LINES
        lcd_lines_put(y, line.px);
#elif FRENS_VIDEO_LINE_QUEUE
#if FRENS_VIDEO_FB_RUNTIME
        if (Frens::isFrameBufferUsed())
            return;
#endif
        dvi_->setLineBuffer(y, line.lb);
#else
        (void)line;
        (void)y;
#endif
    }

    // ---- audio carried by the display (HDMI audio); I2S output is not part of this -----------

    // Stereo samples that can be written now without one being dropped.
    __force_inline int audioFreeSamples()
    {
#if FRENS_VIDEO_PICODVI
        return (int)dvi_->getAudioRingBuffer().getFullWritableSize();
#elif FRENS_LCD_LINES
        return lcd_lines_audio_free();
#else
        int packets = HSTX_AUDIO_DI_HIGH_WATERMARK - (int)hstx_di_queue_get_level();
        return packets > 0 ? packets * 4 : 0; // an HDMI audio packet holds 4 samples
#endif
    }

    // One stereo sample; dropped when the display's audio buffer is full.
    __force_inline void audioPush(int left, int right)
    {
#if FRENS_VIDEO_PICODVI
        auto &ring = dvi_->getAudioRingBuffer();
        if (ring.getWritableSize() == 0)
            return;
        *ring.getWritePointer() = {(int16_t)left, (int16_t)right};
        ring.advanceWritePointer(1);
#elif FRENS_LCD_LINES
        lcd_lines_audio_push(left, right);
#else
        hstx_push_audio_sample(left, right);
#endif
    }

    // Up to n stereo samples from gen(int &left, int &right), written as a block where the
    // back-end allows; stops early when the buffer is full. gen must be inlined as well:
    // write it as [&](int &l, int &r) __attribute__((always_inline)) { ... }.
    template <class Gen>
    __force_inline void audioWrite(int n, Gen &&gen)
    {
#if FRENS_VIDEO_PICODVI
        while (n)
        {
            auto &ring = dvi_->getAudioRingBuffer();
            auto k = std::min<int>(n, ring.getWritableSize());
            if (!k)
                return;
            auto p = ring.getWritePointer();
            int ct = k;
            while (ct--)
            {
                int l, r;
                gen(l, r);
                *p++ = {static_cast<short>(l), static_cast<short>(r)};
            }
            ring.advanceWritePointer(k);
            n -= k;
        }
#elif FRENS_LCD_LINES
        while (n-- > 0)
        {
            int l, r;
            gen(l, r);
            lcd_lines_audio_push(l, r);
        }
#else
        while (n-- > 0)
        {
            int l, r;
            gen(l, r);
            hstx_push_audio_sample(l, r);
        }
#endif
    }

    // ---- blank margins of PicoDVI and the RP2040 LCD (menus use the whole screen) -----------
    // On the RP2040 LCD the pair also marks a menu: see lcd_lines_menu_enter().

    // Stores the blank lines above and below the picture in top and bottom and sets them to 0.
    // Elsewhere nothing happens and top and bottom keep their values.
    __force_inline void marginsSuspend(int &top, int &bottom)
    {
#if FRENS_LCD_LINES
        lcd_lines_get_margins(&top, &bottom);
        lcd_lines_set_margins(0, 0);
        lcd_lines_menu_enter();
#elif FRENS_VIDEO_HAS_MARGINS
        top = dvi_->getBlankSettings().top;
        bottom = dvi_->getBlankSettings().bottom;
        dvi_->getBlankSettings().top = 0;
        dvi_->getBlankSettings().bottom = 0;
#else
        (void)top;
        (void)bottom;
#endif
    }

    // Puts the margins back. Not while PicoDVI shows a framebuffer: changing them then locks
    // the display driver up, and the framebuffer keeps its own layout.
    __force_inline void marginsRestore(int top, int bottom)
    {
#if FRENS_LCD_LINES
        lcd_lines_set_margins(top, bottom);
        lcd_lines_menu_leave();
#elif FRENS_VIDEO_HAS_MARGINS
        if (!Frens::isFrameBufferUsed())
        {
            dvi_->getBlankSettings().top = top;
            dvi_->getBlankSettings().bottom = bottom;
        }
#else
        (void)top;
        (void)bottom;
#endif
    }
} // namespace Frens::Video

namespace Frens
{
    __force_inline uint32_t getFrameCount() { return Video::frameCount(); }
}

#endif
