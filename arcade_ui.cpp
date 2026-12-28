/*
 * arcade_ui.cpp - see arcade_ui.h.
 */
#include "arcade_ui.h"
#include <string.h>

#if !FRENS_GFX_MENU
#error "arcade_ui.cpp needs the graphical menu: set(FRENS_GFX_MENU 1) in the port's CMakeLists.txt"
#endif

#ifdef CAROUSEL_HOST
#include "carousel_host.h"
#else
#include <stdio.h>
#include <stdlib.h>
#include "hardware/watchdog.h"
#include "FrensHelpers.h"
#if PSRAM_CS_PIN
#include "PicoPlusPsram.h"
#endif
#include "menu.h"
#include "settings.h"
#endif

namespace C = MenuGfx::Canvas;

namespace ArcadeUi
{
    static constexpr int BAR = 16; // the header's and the footer's height

    // Not from f_malloc(), which panics without memory: a game may have filled
    // PSRAM.
    Drawing::Drawing()
    {
        if (MenuGfx::isOpen())
            return;
        const size_t size = MenuGfx::WIDTH * sizeof(frens_pixel_t);
#if PSRAM_CS_PIN
        px = (frens_pixel_t *)(Frens::isPsramEnabled() ? PicoPlusPsram::getInstance().Malloc(size) : malloc(size));
#else
        px = (frens_pixel_t *)malloc(size);
#endif
        if (px)
            MenuGfx::begin([](int y) { return Frens::Video::fbLine(y); }, settings.lcd.menuTheme, 0, 0, px);
    }

    Drawing::~Drawing()
    {
        if (!px)
            return;
        MenuGfx::end();
        Frens::f_free(px);
    }

    bool splash()
    {
#if BOOTLOADER_BUILD
        return false;
#else
        if (watchdog_enable_caused_reboot())
            return false;
        printf("Showing splash screen\n");
        showSplashScreen();
        return true;
#endif
    }

    void header(const char *name, const char *right, int circle)
    {
        for (int y = 0; y < BAR; y++)
        {
            C::line(y, MenuGfx::BAND);
            C::fill(0, BAR - 1, MenuGfx::WIDTH, 1, MenuGfx::ACCENT);
            C::text(6, 4, MenuGfx::WIDTH - 70, name, MenuGfx::BAND_TEXT);
            if (right)
                C::textRight(MenuGfx::WIDTH - 66, 4, MenuGfx::WIDTH - 6, right, MenuGfx::BAND_SOFT);
            C::show(circle);
        }
    }

    void footer(const char *help, const char *right, int circle)
    {
        constexpr int top = MenuGfx::HEIGHT - BAR;
        for (int y = top; y < MenuGfx::HEIGHT; y++)
        {
            C::line(y, MenuGfx::BAND);
            if (help && right)
                C::text(6, top + 4, MenuGfx::WIDTH - 90, help, MenuGfx::BAND_TEXT);
            else if (help)
                C::textCentre(4, top + 4, MenuGfx::WIDTH - 4, help, MenuGfx::BAND_TEXT);
            if (right)
                C::textRight(MenuGfx::WIDTH - 86, top + 4, MenuGfx::WIDTH - 6, right, MenuGfx::BAND_SOFT);
            C::show(circle);
        }
    }

    static void body()
    {
        for (int y = BAR; y < MenuGfx::HEIGHT - BAR; y++)
        {
            C::line(y, MenuGfx::BG);
            C::show();
        }
    }

    static const char *shownSelect; // settingsLine(): the name on the screen, a constant

    void page(const char *name, const char *help)
    {
        const Drawing d;
        if (!d)
            return;
        header(name);
        body();
        footer(help);
        shownSelect = nullptr;
    }

    void settingsLine(const char *more)
    {
        const char *select = getSelectLabel();
        if (select == shownSelect)
            return;
        const Drawing d;
        if (!d)
            return;
        shownSelect = select;
        char s[48];
        snprintf(s, sizeof(s), "%s Settings%s", select, more);
        footer(s);
    }

    void text(int col, int row, const char *s, MenuGfx::Ink ink, const char *right)
    {
        const Drawing d;
        if (!d)
            return;
        constexpr int X1 = MenuGfx::WIDTH - 8, RIGHT_X = 224, PITCH = 9;
        const int top = BAR + 2 + (row - 3) * PITCH;
        if (row < 3 || top + 8 > MenuGfx::HEIGHT - BAR)
            return;
        for (int y = top; y < top + 8; y++)
        {
            C::line(y, MenuGfx::BG);
            if (col < 0)
                C::textCentre(8, top, X1, s, ink);
            else
                C::text(col * 8, top, right ? RIGHT_X - 4 : X1, s, ink);
            if (right)
                C::textRight(RIGHT_X, top, X1, right, ink);
            C::show();
        }
    }

    bool toMenuCanvas(frens_pixel_t *fb, int w, int h, bool stretched)
    {
        constexpr int W = 320, H = 240;
        // As the display showed it: a column of this canvas for each of the picture's, or 5 for 6
        const int cols = stretched || w > W ? w * 5 / 6 : w, rows = h > H ? H : h;
        if (cols <= 0 || rows <= 0 || cols > W)
        {
            memset(fb, 0, W * H * sizeof(*fb));
            return false;
        }
        const int x0 = (W - cols) / 2, y0 = (H - rows) / 2;
        // First the picture in its new size at the start of the memory: each pixel lands at or
        // before where it comes from
        frens_pixel_t *to = fb;
        const uint32_t step = ((uint32_t)w << 16) / cols; // 16.16
        for (int y = 0; y < rows; y++, to += cols)
        {
            const frens_pixel_t *src = fb + y * h / rows * w;
            if (cols == w)
                memmove(to, src, w * sizeof(*fb));
            else
                for (uint32_t x = 0, at = 0; x < (uint32_t)cols; x++, at += step)
                    to[x] = src[at >> 16];
        }
        // Then, from the last row to the first, to its place: each lands at or behind it
        memset(fb + (y0 + rows) * W, 0, (H - y0 - rows) * W * sizeof(*fb));
        for (int y = rows - 1; y >= 0; y--)
        {
            frens_pixel_t *dst = fb + (y0 + y) * W;
            memmove(dst + x0, fb + y * cols, cols * sizeof(*fb));
            memset(dst + x0 + cols, 0, (W - x0 - cols) * sizeof(*fb));
            memset(dst, 0, x0 * sizeof(*fb));
        }
        memset(fb, 0, y0 * W * sizeof(*fb));
        return true;
    }

    void loading(const char *title, const char *version)
    {
        const Drawing d;
        if (!d)
            return;
        MenuGfx::drawProgress({"Loading", title, 0, 0, false, version}, true);
    }

    void loadingBar(uint32_t done, uint32_t total)
    {
        const Drawing d;
        if (!d)
            return;
        MenuGfx::drawProgress({nullptr, nullptr, done, total, false}, false);
    }

    void failed(const char *name, const char *title, const char *why)
    {
        printf("%s could not be started: %s\n", title, why);
        page(name);
        settingsLine();
        const Drawing d;
        if (!d)
            return;
        MenuGfx::Message m = {"Not started", {title, why}, 2};
        m.warn = true;
        m.keys = "START Continue";
        MenuGfx::drawMessage(m, MenuGfx::Paint::OPAQUE);
    }
}
