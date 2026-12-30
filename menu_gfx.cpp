// The graphical menu's drawing, see menu_gfx.h.
#include "menu_gfx.h"

#if FRENS_GFX_MENU
#include "FrensFonts.h"
#ifdef MENU_GFX_HOST
#include "browser_host.h"
#else
#include "FrensHelpers.h"
#endif
#include <stdio.h>
#include <string.h>

namespace MenuGfx
{
    const Theme themes[THEMES] = {
        {"Dark",
         {FRENS_RGB(16, 18, 28), FRENS_RGB(32, 36, 52), FRENS_RGB(240, 240, 240), FRENS_RGB(144, 150, 172),
          FRENS_RGB(28, 32, 46), FRENS_RGB(72, 78, 100), FRENS_RGB(236, 236, 236), FRENS_RGB(136, 142, 164),
          FRENS_RGB(208, 32, 40), FRENS_RGB(255, 255, 255), FRENS_RGB(240, 184, 72), FRENS_RGB(255, 200, 48), FRENS_RGB(232, 72, 72)}},
        {"Light",
         {FRENS_RGB(240, 240, 240), FRENS_RGB(208, 212, 224), FRENS_RGB(24, 24, 40), FRENS_RGB(88, 92, 112),
          FRENS_RGB(224, 226, 234), FRENS_RGB(160, 164, 180), FRENS_RGB(24, 24, 32), FRENS_RGB(112, 116, 132),
          FRENS_RGB(40, 88, 200), FRENS_RGB(255, 255, 255), FRENS_RGB(208, 136, 24), FRENS_RGB(224, 144, 0), FRENS_RGB(200, 32, 32)}},
        {"NES grey",
         {FRENS_RGB(200, 196, 188), FRENS_RGB(40, 40, 44), FRENS_RGB(236, 232, 224), FRENS_RGB(168, 168, 168),
          FRENS_RGB(176, 172, 164), FRENS_RGB(120, 116, 112), FRENS_RGB(24, 24, 28), FRENS_RGB(96, 92, 88),
          FRENS_RGB(184, 24, 32), FRENS_RGB(255, 255, 255), FRENS_RGB(120, 72, 24), FRENS_RGB(224, 56, 40), FRENS_RGB(184, 24, 32)}},
    };

    // GLASS: the bits of a pixel that hold the darkened picture; the menu has the others
#if HSTX
    constexpr frens_pixel_t PICTURE = 0x1CE7; // the low 3 of 5 bits
    constexpr frens_pixel_t MENU = 0x6318;
#else
    constexpr frens_pixel_t PICTURE = 0x0333; // the low 2 of 4 bits
    constexpr frens_pixel_t MENU = 0x0CCC;
#endif

    // The line being drawn, from begin() to end(). Not on the 3 KB stack.
    static frens_pixel_t *s_px;
    static bool s_pxMine; // from f_malloc()
    static int s_y;
    static LineFn s_line;
    static const frens_pixel_t *s_ink = themes[0].ink;
    static frens_pixel_t s_glassInk[INKS];
    static int s_mx, s_my;
    static int s_circle; // only while drawBrowser() draws, see Browser::circle

    // ---- one line ---------------------------------------------------------------------------

    static inline void fill(int x0, int x1, frens_pixel_t c)
    {
        if (x0 < 0)
            x0 = 0;
        if (x1 > WIDTH)
            x1 = WIDTH;
        for (int x = x0; x < x1; x++)
            s_px[x] = c;
    }

    static void putPixels(frens_pixel_t *fb, int x0, int x1, Paint paint)
    {
        if (paint == Paint::OPAQUE)
        {
            memcpy(fb + x0, s_px + x0, (x1 - x0) * sizeof(frens_pixel_t));
            return;
        }
        for (int x = x0; x < x1; x++)
            fb[x] = (frens_pixel_t)((fb[x] & PICTURE) | (s_px[x] & MENU));
    }

    // Where the splash screen's firework explodes
    constexpr int BANG_X = 298, BANG_Y = 24;

    // The part of the line inside the circle. Every pixel is written once, so nothing flickers.
    static void putCircle(frens_pixel_t *fb, int x0, int x1)
    {
        static const frens_pixel_t glow[] = {FRENS_RGB(255, 255, 255), FRENS_RGB(255, 240, 144), FRENS_RGB(255, 208, 64),
                                             FRENS_RGB(255, 152, 48), FRENS_RGB(240, 96, 40), FRENS_RGB(208, 32, 40)};
        constexpr int EDGE = sizeof(glow) / sizeof(glow[0]);
        const int dy = s_y - BANG_Y, in = s_circle > EDGE ? s_circle - EDGE : 0;
        for (int x = x0; x < x1; x++)
        {
            const int d = (x - BANG_X) * (x - BANG_X) + dy * dy;
            if (d >= s_circle * s_circle)
                continue;
            int i = EDGE;
            if (d >= in * in)
                for (i = 0; i < EDGE - 1 && d < (s_circle - i - 1) * (s_circle - i - 1); i++)
                    ;
            fb[x] = i < EDGE ? glow[i] : s_px[x];
        }
    }

    static inline void copyLine(int x0, int x1, Paint paint)
    {
        if (s_circle)
            putCircle(s_line(s_y), x0, x1);
        else
            putPixels(s_line(s_y), x0, x1, paint);
    }

    static inline bool inRow(int top, int h) { return s_y >= top && s_y < top + h; }

    static void rect(int x0, int top, int x1, int h, frens_pixel_t c)
    {
        if (inRow(top, h))
            fill(x0, x1, c);
    }

    // How far a box with rounded corners is cut off at row r of h
    static int cornerCut(int r, int h, int radius)
    {
        static const uint8_t cut[4][4] = {{0, 0, 0, 0}, {1, 0, 0, 0}, {2, 1, 0, 0}, {3, 1, 1, 0}};
        const int edge = r < h - 1 - r ? r : h - 1 - r;
        return edge < 4 ? cut[radius][edge] : 0;
    }

    static void box(int x0, int top, int x1, int h, int radius, frens_pixel_t c)
    {
        if (!inRow(top, h))
            return;
        const int cut = cornerCut(s_y - top, h, radius);
        fill(x0 + cut, x1 - cut, c);
    }

    static void frame(int x0, int top, int x1, int h, int radius, frens_pixel_t line, frens_pixel_t inside)
    {
        box(x0, top, x1, h, radius, line);
        box(x0 + 1, top + 1, x1 - 1, h - 2, radius ? radius - 1 : 0, inside);
    }

    // ---- text -------------------------------------------------------------------------------

    struct Glyph
    {
        uint8_t left, advance;
    };

    // The letters' left edge and advance in the 8x8 font, packed as left << 4 | advance: in flash,
    // so that it takes no RAM. The PC tools check it against the font (glyphTableOk()).
    static const uint8_t glyphTable[FONT_N_CHARS] = {
        0x04, 0x15, 0x16, 0x08, 0x07, 0x08, 0x08, 0x04, 0x15, 0x15, 0x09, 0x07, 0x14, 0x07, 0x23, 0x08,
        0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x23, 0x14, 0x06, 0x07, 0x16, 0x07,
        0x08, 0x07, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08, 0x07, 0x15, 0x08, 0x08, 0x08, 0x08, 0x08, 0x08,
        0x08, 0x07, 0x08, 0x07, 0x07, 0x07, 0x07, 0x08, 0x08, 0x07, 0x08, 0x15, 0x08, 0x15, 0x08, 0x09,
        0x24, 0x08, 0x08, 0x07, 0x08, 0x07, 0x07, 0x08, 0x08, 0x15, 0x07, 0x08, 0x15, 0x08, 0x07, 0x07,
        0x08, 0x08, 0x08, 0x07, 0x16, 0x08, 0x07, 0x08, 0x08, 0x07, 0x07, 0x07, 0x33, 0x07, 0x08,
    };

    static Glyph glyphOf(char ch, int &code)
    {
        code = (unsigned char)ch;
        if (code < FONT_FIRST_ASCII || code >= FONT_FIRST_ASCII + FONT_N_CHARS)
            code = ' ';
        const uint8_t g = glyphTable[code - FONT_FIRST_ASCII];
        return {(uint8_t)(g >> 4), (uint8_t)(g & 15)};
    }

#ifdef MENU_GFX_HOST
    // Works the table out from the font, and prints it when the one above is not the same
    bool glyphTableOk()
    {
        uint8_t t[FONT_N_CHARS];
        bool ok = true;
        for (int i = 0; i < FONT_N_CHARS; i++)
        {
            const int code = FONT_FIRST_ASCII + i;
            unsigned bits = 0;
            for (int r = 0; r < FONT_CHAR_HEIGHT; r++)
                bits |= (unsigned char)getcharslicefrom8x8font((char)code, r);
            int l = 0, r = 7;
            while (bits && !(bits & (1u << l)))
                l++;
            while (bits && !(bits & (1u << r)))
                r--;
            t[i] = code >= '0' && code <= '9' ? 7 // figures keep one width, so numbers do not dance
                   : !bits                    ? 4
                                              : l << 4 | (r - l + 2);
            ok = ok && t[i] == glyphTable[i];
        }
        for (int i = 0; !ok && i < FONT_N_CHARS; i++)
            printf("%s0x%02X,%s", i % 16 ? " " : "        ", t[i], i % 16 == 15 || i == FONT_N_CHARS - 1 ? "\n" : "");
        return ok;
    }
#endif

    int textWidth(const char *s, int n)
    {
        int w = 0, code;
        for (; *s && n != 0; s++, n--)
            w += glyphOf(*s, code).advance;
        return w;
    }

    // Draws text from x on, what falls in clip0..clip1. Returns where it ends.
    static int textClip(int x, int top, const char *s, int n, frens_pixel_t c, int clip0, int clip1)
    {
        const int r = s_y - top;
        if (r < 0 || r >= FONT_CHAR_HEIGHT || !s)
            return x;
        for (; *s && n != 0 && x < clip1; s++, n--)
        {
            int code;
            const Glyph g = glyphOf(*s, code);
            unsigned bits = (unsigned char)getcharslicefrom8x8font((char)code, r) >> g.left;
            for (int px = x; bits; bits >>= 1, px++)
                if ((bits & 1) && px >= clip0 && px < clip1)
                    s_px[px] = c;
            x += g.advance;
        }
        return x;
    }

    // Characters of s that fit in width; all is true when nothing is cut off
    static int fitting(const char *s, int n, int width, bool &all)
    {
        const int dots = 9;
        int w = 0, code, fit = 0;
        all = true;
        for (int i = 0; s[i] && i != n; i++)
        {
            w += glyphOf(s[i], code).advance;
            if (w - 1 > width)
            {
                all = false;
                return fit;
            }
            if (w + dots <= width)
                fit = i + 1;
        }
        return fit;
    }

    // One line of text in x0..x1, ending in "..." when it is too long
    static void text(int x0, int top, int x1, const char *s, frens_pixel_t c)
    {
        if (!s || !inRow(top, FONT_CHAR_HEIGHT))
            return;
        bool all;
        const int fit = fitting(s, -1, x1 - x0, all);
        const int end = textClip(x0, top, s, all ? -1 : fit, c, x0, x1);
        if (!all)
            textClip(end, top, "...", 3, c, x0, x1);
    }

    static void textRight(int x0, int top, int x1, const char *s, frens_pixel_t c)
    {
        if (!s || !inRow(top, FONT_CHAR_HEIGHT))
            return;
        const int x = x1 - textWidth(s) + 1;
        text(x > x0 ? x : x0, top, x1, s, c);
    }

    static void textCentre(int x0, int top, int x1, const char *s, frens_pixel_t c)
    {
        if (!s || !inRow(top, FONT_CHAR_HEIGHT))
            return;
        const int x = x0 + (x1 - x0 - textWidth(s) + 1) / 2;
        text(x > x0 ? x : x0, top, x1, s, c);
    }

    // The font twice as large, 16 rows, its steps smoothed (Scale2x on whole rows of bits)
    static void bigText(int x, int top, int x1, const char *s, int n, frens_pixel_t c)
    {
        const int r = (s_y - top) >> 1;
        if (s_y < top || r >= FONT_CHAR_HEIGHT || !s)
            return;
        const bool lower = (s_y - top) & 1;
        for (; *s && n != 0; s++, n--)
        {
            int code;
            const Glyph g = glyphOf(*s, code);
            if (x + 2 * (g.advance - 1) > x1)
                return;
            auto row = [&](int i) -> unsigned {
                return i < 0 || i >= FONT_CHAR_HEIGHT ? 0 : (unsigned char)getcharslicefrom8x8font((char)code, i);
            };
            const unsigned p = row(r), up = row(r - 1), down = row(r + 1), left = p << 1, right = p >> 1;
            const unsigned v = lower ? down : up, o = lower ? up : down;
            const unsigned l = ~(left ^ v) & (left ^ o) & (v ^ right);
            const unsigned q = ~(v ^ right) & (v ^ left) & (right ^ o);
            unsigned a = ((l & v) | (~l & p)) >> g.left, b = ((q & right) | (~q & p)) >> g.left;
            for (int px = x, i = 0; i < 8; i++, px += 2, a >>= 1, b >>= 1)
            {
                if ((a & 1) && px >= 0 && px < x1)
                    s_px[px] = c;
                if ((b & 1) && px + 1 >= 0 && px + 1 < x1)
                    s_px[px + 1] = c;
            }
            x += 2 * g.advance;
        }
    }

    int wrapText(const char *text, int width, uint16_t *start, uint8_t *len, int max)
    {
        int lines = 0, i = 0;
        while (text[i] && lines < max)
        {
            while (text[i] == ' ')
                i++;
            if (!text[i])
                break;
            int w = 0, code, end = i, space = -1;
            for (; text[end] && text[end] != '\n' && end - i < 255; end++)
            {
                if (text[end] == ' ')
                    space = end;
                w += glyphOf(text[end], code).advance;
                if (w - 1 > width)
                    break;
            }
            int next = end;
            if (text[end] == '\n')
                next = end + 1;
            else if (text[end] && text[end] != ' ' && space > i)
                end = next = space;
            start[lines] = (uint16_t)i;
            len[lines++] = (uint8_t)(end - i);
            i = next;
        }
        return lines;
    }

    void cleanText(char *s)
    {
        static const struct
        {
            const char *entity;
            char c;
        } entities[] = {{"&amp;", '&'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&#39;", '\''}, {"&lt;", '<'}, {"&gt;", '>'}};
        // U+00C0 to U+00FF without their accents
        static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
        char *d = s;
        while (*s)
        {
            const unsigned char c = (unsigned char)*s;
            if (c == '&')
            {
                bool found = false;
                for (const auto &e : entities)
                    if (!strncmp(s, e.entity, strlen(e.entity)))
                    {
                        *d++ = e.c;
                        s += strlen(e.entity);
                        found = true;
                        break;
                    }
                if (found)
                    continue;
            }
            if (c == '\r')
            {
                s++;
                continue;
            }
            if (c < 0x80)
            {
                *d++ = c == '\t' ? ' ' : (char)c;
                s++;
                continue;
            }
            // UTF-8: a character of two to four bytes becomes one, so the text never grows
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
            unsigned u = more ? c & (0x3F >> more) : 0;
            s++;
            for (; more && ((unsigned char)*s & 0xC0) == 0x80; more--, s++)
                u = u << 6 | ((unsigned char)*s & 0x3F);
            if (u >= 0xC0 && u <= 0xFF)
                *d++ = latin[u - 0xC0];
            else if (u == 0x2018 || u == 0x2019)
                *d++ = '\'';
            else if (u == 0x201C || u == 0x201D || u == 0xAB || u == 0xBB)
                *d++ = '"';
            else if (u == 0x2013 || u == 0x2014)
                *d++ = '-';
            else if (u == 0x12B || u == 0x113 || u == 0x14D || u == 0x16B) // long vowels of Japanese names
                *d++ = u == 0x12B ? 'i' : u == 0x113 ? 'e' : u == 0x14D ? 'o' : 'u';
            else if (u == 0x2026)
                *d++ = '.';
            else if (u == 0xA0)
                *d++ = ' ';
        }
        *d = 0;
    }

    // ---- small pictures: bit 0 of a row is its left pixel -------------------------------------

    constexpr int ICON_W = 11, ICON_H = 9;
    static const uint16_t folderIcon[ICON_H] = {0x01E, 0x03F, 0x7FF, 0x7FF, 0x7FF, 0x7FF, 0x7FF, 0x7FF, 0x3FE};
    static const uint16_t romIcon[ICON_H] = {0x3FE, 0x3FE, 0x306, 0x306, 0x306, 0x306, 0x3FE, 0x1FC, 0x1FC};
    static const uint16_t diskIcon[ICON_H] = {0x7FF, 0x7FF, 0x78F, 0x707, 0x707, 0x78F, 0x7FF, 0x7DF, 0x7DF};
    static const uint16_t musicIcon[ICON_H] = {0x3F0, 0x3F0, 0x210, 0x210, 0x210, 0x210, 0x31C, 0x39E, 0x18C};
    static const uint16_t starIcon[ICON_H] = {0x020, 0x020, 0x070, 0x7FF, 0x3FE, 0x1FC, 0x1FC, 0x3DE, 0x306};

    static void bitmap(int x, int top, const uint16_t *rows, int h, frens_pixel_t c, unsigned mask = 0xFFFF)
    {
        if (!inRow(top, h))
            return;
        for (unsigned bits = rows[s_y - top] & mask; bits; bits >>= 1, x++)
            if ((bits & 1) && x >= 0 && x < WIDTH)
                s_px[x] = c;
    }

    static void icon(int x, int top, Icon i, frens_pixel_t c)
    {
        static const uint16_t *const icons[] = {nullptr, folderIcon, romIcon, diskIcon, musicIcon};
        if (i != Icon::NONE)
            bitmap(x, top, icons[(int)i], ICON_H, c);
    }

    // A triangle of 4 x 7 pixels that points to the left or the right
    static void arrow(int x, int top, bool right, frens_pixel_t c)
    {
        const int r = s_y - top;
        if (r < 0 || r >= 7)
            return;
        const int w = r < 4 ? r + 1 : 7 - r;
        if (right)
            fill(x, x + w, c);
        else
            fill(x + 4 - w, x + 4, c);
    }

    // Five stars of 11 pixels, 12 apart; rating 0-10
    static void stars(int x, int top, int rating, frens_pixel_t on, frens_pixel_t off)
    {
        for (int i = 0; i < 5; i++, x += 12)
        {
            bitmap(x, top, starIcon, ICON_H, off);
            const int half = rating - 2 * i;
            if (half > 0)
                bitmap(x, top, starIcon, ICON_H, on, half == 1 ? 0x03F : 0xFFFF);
        }
    }

    static void scrollBar(int x, int top, int h, int first, int shown, int count, frens_pixel_t bar, frens_pixel_t rail)
    {
        if (count <= shown || !inRow(top, h))
            return;
        int size = h * shown / count;
        if (size < 10)
            size = 10;
        const int at = (h - size) * first / (count - shown);
        fill(x, x + 3, inRow(top + at, size) ? bar : rail);
    }

    // ---- set-up -------------------------------------------------------------------------------

    void begin(LineFn line, int theme, int marginX, int marginY, frens_pixel_t *mem)
    {
        if (!s_px)
        {
            s_pxMine = !mem;
            s_px = mem ? mem : (frens_pixel_t *)Frens::f_malloc(WIDTH * sizeof(frens_pixel_t));
        }
        if (theme < 0 || theme >= THEMES)
            theme = 0;
        s_line = line;
        s_ink = themes[theme].ink;
        s_mx = marginX;
        s_my = marginY;
        // Over a picture every theme is light on dark: only the bright bits are the menu's. The
        // selection keeps the theme's colour.
        memcpy(s_glassInk, themes[0].ink, sizeof(s_glassInk));
        s_glassInk[ACCENT] = s_ink[ACCENT];
        s_glassInk[PANEL] = s_glassInk[BG] = 0;
        s_glassInk[SOFT] = FRENS_RGB(144, 144, 144);
        s_glassInk[LINE] = FRENS_RGB(80, 80, 80);
    }

    void end()
    {
        if (s_px && s_pxMine)
            Frens::f_free(s_px);
        s_px = nullptr;
    }

    bool isOpen() { return s_px != nullptr; }

    frens_pixel_t *lineAt(int y) { return s_line(y); }

    // The part that is darkened now
    static int16_t s_gx0, s_gy0, s_gx1, s_gy1;

    void glassArea(int x0, int y0, int x1, int y1)
    {
        if (x0 == s_gx0 && y0 == s_gy0 && x1 == s_gx1 && y1 == s_gy1)
            return;
        for (int y = 0; y < HEIGHT; y++)
        {
            const bool wasRow = y >= s_gy0 && y < s_gy1, isRow = y >= y0 && y < y1;
            if (!wasRow && !isRow)
                continue;
            frens_pixel_t *fb = s_line(y);
            for (int x = 0; x < WIDTH; x++)
            {
                const bool was = wasRow && x >= s_gx0 && x < s_gx1, is = isRow && x >= x0 && x < x1;
                if (was && is)
                    fb[x] &= PICTURE;
                else if (is)
                    fb[x] = (frens_pixel_t)((fb[x] >> 2) & PICTURE);
                else if (was)
                    fb[x] = (frens_pixel_t)((fb[x] & PICTURE) << 2);
            }
        }
        s_gx0 = (int16_t)x0;
        s_gy0 = (int16_t)y0;
        s_gx1 = (int16_t)x1;
        s_gy1 = (int16_t)y1;
    }

    void glassOff() { glassArea(0, 0, 0, 0); }

    void clear()
    {
        fill(0, WIDTH, s_ink[BG]);
        for (s_y = 0; s_y < HEIGHT; s_y++)
            copyLine(0, WIDTH, Paint::OPAQUE);
    }

    frens_pixel_t ink(Ink i, Paint paint) { return paint == Paint::GLASS ? s_glassInk[i] : s_ink[i]; }

    frens_pixel_t *lineBuffer() { return s_px; }

    void putLine(frens_pixel_t *fb, Paint paint) { putPixels(fb, 0, WIDTH, paint); }

    // ---- the bars at the top and the bottom ----------------------------------------------------

    constexpr int HEADER_H = 16;
    static int footerHeight() { return s_my ? 12 : 22; } // no small print with an overscan margin
    static int footerTop() { return HEIGHT - s_my - footerHeight(); }

    static void edgesAndBand(int y, int top, int h)
    {
        s_y = y;
        fill(0, WIDTH, s_ink[BG]);
        rect(s_mx, top, WIDTH - s_mx, h, s_ink[BAND]);
    }

    static void drawHeader(const char *left, const char *clock, const char *display)
    {
        const int x0 = s_mx + 5, x1 = WIDTH - s_mx - 5, top = s_my + 4;
        const int displayW = textWidth(display), clockW = textWidth(clock);
        const char *path = left; // of a long path the end is what matters
        while (*path && textWidth(path) - 1 > x1 - displayW - clockW - 24 - x0)
        {
            const char *next = strchr(path + 1, '/');
            if (!next)
                break;
            path = next;
        }
        for (int y = 0; y < s_my + HEADER_H + 1; y++)
        {
            edgesAndBand(y, s_my, HEADER_H);
            rect(s_mx, s_my + HEADER_H, WIDTH - s_mx, 1, s_ink[ACCENT]);
            textRight(x0, top, x1, display, s_ink[BAND_SOFT]);
            textRight(x0, top, x1 - displayW - 8, clock, s_ink[BAND_TEXT]);
            text(x0, top, x1 - displayW - clockW - 24, path, s_ink[BAND_TEXT]);
            copyLine(0, WIDTH, Paint::OPAQUE);
        }
    }

    // "A Play   B Back": the button in the accent colour, what it does after it. A key ends at
    // its first space, an entry at two or more, the line at a line feed.
    static void keyLine(int x, int top, int x1, const char *keys, frens_pixel_t key, frens_pixel_t what)
    {
        if (!keys || !inRow(top, FONT_CHAR_HEIGHT))
            return;
        while (*keys && *keys != '\n')
        {
            const int keyLen = (int)strcspn(keys, " \n");
            int all = keyLen;
            while (keys[all] && keys[all] != '\n' && !(keys[all] == ' ' && keys[all + 1] == ' '))
                all++;
            x = textClip(x, top, keys, keyLen, key, x, x1);
            if (all > keyLen)
                x = textClip(x, top, keys + keyLen, all - keyLen, what, x, x1);
            x += 10;
            keys += all;
            while (*keys == ' ')
                keys++;
        }
    }

    static void drawFooter(const char *keys, const char *status, const char *version)
    {
        const int top = footerTop(), h = footerHeight(), x0 = s_mx + 5, x1 = WIDTH - s_mx - 5;
        for (int y = top; y < HEIGHT; y++)
        {
            edgesAndBand(y, top, h);
            keyLine(x0, top + 2, x1, keys, s_ink[STAR], s_ink[BAND_TEXT]);
            if (!s_my)
            {
                const int versionW = version ? textWidth(version) : 0;
                textRight(x0, top + 12, x1, version, s_ink[BAND_SOFT]);
                text(x0, top + 12, x1 - versionW - 8, status, s_ink[BAND_SOFT]);
            }
            copyLine(0, WIDTH, Paint::OPAQUE);
        }
    }

    // ---- the game's card -----------------------------------------------------------------------

    constexpr int ART_W = ART_MAX_W, ART_H = ART_MAX_H, CARD_W = 124;
    static int bodyTop() { return s_my + HEADER_H + 1; }
    static int cardX(bool infoScreen) { return infoScreen ? s_mx + 4 : WIDTH - s_mx - CARD_W; }
    static int cardArtTop() { return bodyTop() + 3; }

    void artAt(const Game &g, bool infoScreen, int &x, int &y)
    {
        x = cardX(infoScreen) + (ART_W - g.artWidth) / 2;
        y = cardArtTop() + (ART_H - g.artHeight) / 2;
    }

    // What stands in for the box art: a cartridge or a folder, and a line of text
    static void placeholder(const Game &g, int x, int top)
    {
        frame(x + 2, top, x + ART_W - 2, ART_H, 3, s_ink[LINE], s_ink[PANEL]);
        const int cx = x + ART_W / 2;
        const char *line = nullptr;
        if (g.state == Game::FOLDER)
        {
            box(cx - 32, top + 48, cx - 4, 16, 2, s_ink[FOLDER]);
            box(cx - 32, top + 54, cx + 32, 44, 2, s_ink[FOLDER]);
            line = "Folder";
        }
        else if (g.state == Game::MUSIC)
        {
            const int r = (s_y - top - 48) / 5; // the note of the list, five times as large
            if (s_y >= top + 48 && r < ICON_H)
                for (int i = 0; i < ICON_W; i++)
                    if (musicIcon[r] >> i & 1)
                        fill(cx - 28 + 5 * i, cx - 23 + 5 * i, s_ink[SOFT]);
            line = "Music";
        }
        else if (g.state != Game::EMPTY)
        {
            const int t = top + 36;
            box(cx - 32, t, cx + 32, 70, 2, s_ink[SOFT]);
            box(cx - 22, t + 70, cx + 22, 6, 0, s_ink[SOFT]);
            for (int i = 0; i < 4; i++) // the grip at the left
                rect(cx - 28, t + 8 + 4 * i, cx - 18, 2, s_ink[PANEL]);
            box(cx - 14, t + 6, cx + 27, 48, 1, s_ink[PANEL]);
            rect(cx - 14, t + 14, cx + 27, 3, s_ink[ACCENT]);
            line = g.state == Game::READING ? "Looking up..." : g.state == Game::WAITING ? nullptr : "No box art";
        }
        textCentre(x + 4, top + 128, x + ART_W - 4, line, s_ink[SOFT]);
        if (g.state == Game::READING)
        {
            const int w = 80;
            rect(cx - w / 2, top + 142, cx + w / 2, 3, s_ink[LINE]);
            rect(cx - w / 2, top + 142, cx - w / 2 + w * g.progress / 100, 3, s_ink[ACCENT]);
        }
    }

    // A QR code with its edge at x, top: on white in every theme, for a phone to read
    static int codeSide(const Code &code) { return 2 * code.size + 16; }
    static void codeRow(const Code &code, int x, int top)
    {
        const int side = codeSide(code), row = (s_y - top - 8) >> 1;
        rect(x, top, x + side, side, FRENS_RGB(255, 255, 255));
        if (s_y < top + 8 || row >= code.size)
            return;
        const uint8_t *bits = code.bits + row * ((code.size + 7) / 8);
        for (int i = 0; i < code.size; i++)
            if (bits[i / 8] >> (7 - i % 8) & 1)
                fill(x + 8 + 2 * i, x + 10 + 2 * i, FRENS_RGB(0, 0, 0));
    }

    // In place of the box art
    static void codeCard(const Code &code, int x, int top)
    {
        const int side = codeSide(code), at = top + 24;
        frame(x + 2, top, x + ART_W - 2, ART_H, 3, s_ink[LINE], s_ink[PANEL]);
        textCentre(x + 4, top + 9, x + ART_W - 4, "No metadata", s_ink[TEXT]);
        textCentre(x + 4, at + side + 7, x + ART_W - 4, "Scan to get the", s_ink[SOFT]);
        textCentre(x + 4, at + side + 17, x + ART_W - 4, "box art pack", s_ink[SOFT]);
        codeRow(code, x + ART_W / 2 - side / 2, at);
    }

    static void drawCard(const Game &g, bool infoScreen)
    {
        const int x = cardX(infoScreen), top = cardArtTop(), x1 = x + ART_W;
        const int fact = top + ART_H + 3, facts = infoScreen ? fact + 2 : fact + 19;
        const bool art = g.artWidth > 0;
        int ax = 0, ay = 0;
        artAt(g, infoScreen, ax, ay);
        char last[24] = "", when[72] = "", size[16] = "";
        const int tenths = (g.sizeKB * 10 + 512) / 1024; // of a MB
        if (g.sizeKB >= 1000 && tenths % 10)
            snprintf(size, sizeof(size), "%d.%dM", tenths / 10, tenths % 10);
        else if (g.sizeKB >= 1000)
            snprintf(size, sizeof(size), "%dM", tenths / 10);
        else if (g.sizeKB)
            snprintf(size, sizeof(size), "%dK", g.sizeKB);
        // The size of a cue sheet is not known
        const bool players = g.players && g.players[0];
        if (g.sizeKB && players)
        {
            snprintf(last, sizeof(last), "%sP %s", g.players, size);
            // No room for both beside the stars: without the size, not half of it
            if (g.rating >= 0 && textWidth(last) > ART_W - 61)
                snprintf(last, sizeof(last), "%sP", g.players);
        }
        else if (g.sizeKB)
            snprintf(last, sizeof(last), "%s", size);
        else if (players)
            snprintf(last, sizeof(last), "%sP", g.players);
        snprintf(when, sizeof(when), "%s%s%s", g.year ? g.year : "", g.year && g.year[0] ? " " : "", g.maker ? g.maker : "");
        // Without metadata: the name of the file, on two lines
        uint16_t nameAt[2] = {0, 0};
        uint8_t nameLen[2] = {0, 0};
        const bool plain = g.state == Game::PLAIN && !infoScreen && g.title;
        const int nameLines = plain ? wrapText(g.title, ART_W, nameAt, nameLen, 2) : 0;
        for (int y = bodyTop(); y < footerTop(); y++)
        {
            s_y = y;
            fill(x - 3, x1 + 4, s_ink[BG]);
            if (nameLines > 0)
                textClip(x, fact, g.title + nameAt[0], nameLen[0], s_ink[TEXT], x, x1);
            if (nameLines > 1)
                text(x, fact + 10, x1, g.title + nameAt[1], s_ink[TEXT]);
            if (g.code)
                codeCard(*g.code, x, top);
            else if (!art)
                placeholder(g, x, top);
            else
                rect(ax - 1, ay - 1, ax + g.artWidth + 1, g.artHeight + 2, s_ink[LINE]);
            if (g.state == Game::KNOWN && !infoScreen)
            {
                text(x, fact, x1, g.genre, s_ink[TEXT]);
                text(x, fact + 10, x1, when, s_ink[SOFT]);
            }
            if (g.rating >= 0 && g.state == Game::KNOWN)
                stars(x, facts, g.rating, s_ink[STAR], s_ink[LINE]);
            textRight(x + (g.rating >= 0 ? 61 : 0), facts + 1, x1, last, s_ink[SOFT]);
            // Not over box art that is there already
            if (art && inRow(ay, g.artHeight))
            {
                copyLine(x - 3, ax, Paint::OPAQUE);
                copyLine(ax + g.artWidth, x1 + (infoScreen ? 4 : 0), Paint::OPAQUE);
            }
            else
                copyLine(x - 3, x1 + (infoScreen ? 4 : 0), Paint::OPAQUE);
        }
    }

    // ---- the rom browser -----------------------------------------------------------------------

    constexpr int ROW_H = 12;
    static int listTop() { return bodyTop() + 3; }
    static bool s_wide;
    static int listRight() { return (s_wide ? WIDTH - s_mx : cardX(false)) - 9; }
    constexpr int NAME_X = 18;

    void browserWide(bool wide) { s_wide = wide; }
    int browserRows() { return (footerTop() - listTop()) / ROW_H; }
    int browserNameWidth() { return listRight() - 4 - (s_mx + 3 + NAME_X); }

    static void drawListRow(const Browser &b, int row)
    {
        const int index = b.first + row, top = listTop() + row * ROW_H;
        const int x0 = s_mx + 3, x1 = listRight(), nameX = x0 + NAME_X;
        const bool there = index < b.count, on = there && index == b.selected;
        ListRow r = {"", Icon::NONE};
        if (there)
            b.row(b.context, index, r);
        // The region and version of a No-Intro name, "(USA) (Rev 1)", is less important
        const char *tag = r.icon == Icon::FOLDER ? nullptr : strstr(r.name, " (");
        const int nameLen = tag ? (int)(tag - r.name) : (int)strlen(r.name);
        const frens_pixel_t ink = on ? s_ink[ON_ACCENT] : s_ink[TEXT];
        const frens_pixel_t tagInk = on ? s_ink[ON_ACCENT] : s_ink[SOFT];
        const frens_pixel_t iconInk = on ? s_ink[ON_ACCENT] : r.icon == Icon::FOLDER ? s_ink[FOLDER] : s_ink[SOFT];
        bool all;
        const int fit = fitting(r.name, -1, x1 - 4 - nameX, all);
        const int shown = all || on ? 1000 : fit;
        for (s_y = top; s_y < top + ROW_H; s_y++)
        {
            fill(0, x1 + 1, s_ink[BG]);
            if (on)
                box(x0, top, x1, ROW_H, 2, s_ink[ACCENT]);
            icon(x0 + 3, top + 1, r.icon, iconInk);
            const int scroll = on ? b.scroll : 0;
            const int clip = x1 - 4;
            int x = textClip(nameX - scroll, top + 2, r.name, nameLen < shown ? nameLen : shown, ink, nameX, clip);
            if (tag && shown > nameLen)
                x = textClip(x, top + 2, tag, shown - nameLen, tagInk, nameX, clip);
            if (!all && !on)
                textClip(x, top + 2, "...", 3, tagInk, nameX, clip);
            copyLine(0, x1 + 1, Paint::OPAQUE);
        }
    }

    void drawBrowser(const Browser &b, const Game &g, uint8_t parts)
    {
        s_circle = b.circle;
        if (parts & HEADER)
            drawHeader(b.path, b.clock, b.display);
        const int rows = browserRows(), x1 = listRight();
        if (parts & LIST)
        {
            for (int i = 0; i < rows; i++)
                drawListRow(b, i);
            const int end = listTop() + rows * ROW_H;
            for (s_y = bodyTop(); s_y < footerTop(); s_y++)
            {
                fill(0, WIDTH, s_ink[BG]);
                if (s_y < listTop() || s_y >= end)
                    copyLine(0, x1 + 1, Paint::OPAQUE);
                scrollBar(x1 + 2, listTop(), rows * ROW_H, b.first, rows, b.count, s_ink[SOFT], s_ink[PANEL]);
                copyLine(x1 + 1, s_wide ? WIDTH : cardX(false) - 3, Paint::OPAQUE);
                if (!s_wide)
                    copyLine(WIDTH - s_mx - CARD_W + ART_W, WIDTH, Paint::OPAQUE);
            }
        }
        else if ((parts & SELECTED) && b.selected >= b.first && b.selected < b.first + rows)
            drawListRow(b, b.selected - b.first);
        if ((parts & CARD) && !s_wide)
            drawCard(g, false);
        if (parts & FOOTER)
            drawFooter(b.keys, b.status, b.version);
        s_circle = 0;
    }

    // ---- the info screen -----------------------------------------------------------------------

    constexpr int LINE_H = 10;
    static int infoX() { return cardX(true) + ART_W + 9; }
    static int infoTextTop() { return bodyTop() + 40; }
    int infoRows() { return (footerTop() - 2 - infoTextTop()) / LINE_H; }
    int infoWidth() { return WIDTH - s_mx - 11 - infoX(); }

    void drawInfo(const Info &info, const Game &g, uint8_t parts)
    {
        const int x0 = infoX(), x1 = WIDTH - s_mx - 5, rows = infoRows(), t = infoTextTop();
        if (parts & HEADER)
            for (s_y = 0; s_y < s_my + HEADER_H + 1; s_y++)
            {
                edgesAndBand(s_y, s_my, HEADER_H);
                rect(s_mx, s_my + HEADER_H, WIDTH - s_mx, 1, s_ink[ACCENT]);
                text(s_mx + 5, s_my + 4, WIDTH - s_mx - 5, g.title, s_ink[BAND_TEXT]);
                copyLine(0, WIDTH, Paint::OPAQUE);
            }
        if (parts & CARD)
            drawCard(g, true);
        if (parts & (LIST | CARD))
        {
            char released[32] = "";
            if (g.released && g.released[0])
                snprintf(released, sizeof(released), "Released %s", g.released);
            for (s_y = (parts & CARD) ? bodyTop() : t; s_y < footerTop(); s_y++)
            {
                fill(0, WIDTH, s_ink[BG]);
                const int top = bodyTop() + 5;
                text(x0, top, x1, g.genre, s_ink[TEXT]);
                text(x0, top + 10, x1, g.maker, s_ink[SOFT]);
                text(x0, top + 20, x1, released, s_ink[SOFT]);
                rect(x0, top + 31, x1, 1, s_ink[LINE]);
                const int r = s_y - t, i = r / LINE_H + info.top;
                if (r >= 0 && r / LINE_H < rows && i < info.lines)
                    textClip(x0, t + (r / LINE_H) * LINE_H, info.text + info.lineStart[i], info.lineLength[i],
                             s_ink[TEXT], x0, x1 - 5);
                scrollBar(x1 - 3, t, rows * LINE_H - 2, info.top, rows, info.lines, s_ink[ACCENT], s_ink[PANEL]);
                copyLine(x0 - 5, WIDTH, Paint::OPAQUE);
                copyLine(0, s_mx + 1, Paint::OPAQUE); // left of the card
            }
        }
        if (parts & FOOTER)
            drawFooter(info.keys, nullptr, nullptr);
    }

    // ---- the settings --------------------------------------------------------------------------

    constexpr int SET_ROW = 13, SET_HEAD = 25;
    constexpr int HELP_LINES = 5;

    void settingsBox(int &x0, int &y0, int &x1, int &y1)
    {
#if FRENS_DIP_SWITCHES
        x0 = 30; // an arcade port: the longest of its DIP switches fits
#else
        x0 = 40; // a 256 pixel wide game picture shows on both sides
#endif
        x1 = WIDTH - x0;
        y0 = 16;
        y1 = HEIGHT - 16;
    }

    int settingsWidth()
    {
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        return x1 - 10 - (x0 + 8);
    }

    // The bottom of the panel: the buttons, two lines of help or as many as the text takes, and
    // the keys
    static int wrapHelp(const Settings &s, uint16_t *start, uint8_t *len)
    {
        return s.help ? wrapText(s.help, settingsWidth(), start, len, HELP_LINES) : 0;
    }
    static const char *secondKeys(const Settings &s)
    {
        const char *p = s.keys ? strchr(s.keys, '\n') : nullptr;
        return p ? p + 1 : nullptr;
    }
    static int buttonsHeight(const Settings &s) { return s.button == NO_BUTTONS ? 5 : 20; }
    static int settingsFoot(const Settings &s, int helpLines)
    {
        return buttonsHeight(s) + 9 * (helpLines > 2 ? helpLines : 2) + (secondKeys(s) ? 24 : 14);
    }

    static int rowsAbove(int foot)
    {
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        return (y1 - y0 - SET_HEAD - foot) / SET_ROW;
    }

    int settingsRows(const Settings &s)
    {
        uint16_t start[HELP_LINES];
        uint8_t len[HELP_LINES];
        return rowsAbove(settingsFoot(s, wrapHelp(s, start, len)));
    }

    int scrollTo(int first, int selected, int rows, int count, bool heading)
    {
        const int top = heading ? selected - 1 : selected;
        if (first > top)
            first = top;
        if (first < selected - rows + 1)
            first = selected - rows + 1;
        if (first > count - rows)
            first = count - rows;
        return first < 0 ? 0 : first;
    }

    // A setting's value, at the right of its row
    static void drawValue(const Setting &s, int x0, int top, int x1, bool on, const frens_pixel_t *ink)
    {
        const frens_pixel_t c = on ? ink[ON_ACCENT] : ink[SOFT];
        if (s.kind == Setting::SWITCH)
        {
            const int w = 24;
            const frens_pixel_t body = s.position ? (on ? ink[ON_ACCENT] : ink[ACCENT]) : ink[LINE];
            box(x1 - w, top + 1, x1, 10, 3, body);
            const int knob = s.position ? x1 - 10 : x1 - w + 2;
            box(knob, top + 2, knob + 8, 8, 2, s.position && on ? ink[ACCENT] : ink[TEXT]);
            textRight(x0, top + 2, x1 - w - 5, s.value, c);
        }
        else if (s.kind == Setting::SLIDER)
        {
            const int w = 72, numberX = x1 - 40;
            textRight(numberX, top + 2, x1, s.value, c);
            rect(numberX - w, top + 5, numberX, 3, ink[LINE]);
            rect(numberX - w, top + 5, numberX - w + w * s.position / 100, 3, on ? ink[ON_ACCENT] : ink[ACCENT]);
            const int knob = numberX - w + (w - 6) * s.position / 100;
            box(knob, top + 2, knob + 6, 9, 1, ink[TEXT]);
        }
        else if (s.kind == Setting::CHOICE)
        {
            if (on)
                arrow(x1 - 4, top + 3, true, c);
            textRight(x0 + 6, top + 2, x1 - 7, s.value, c);
            if (on)
            {
                const int w = textWidth(s.value), room = x1 - 7 - (x0 + 6);
                arrow(x1 - 7 - (w < room ? w : room) - 6, top + 3, false, c);
            }
        }
        else if (s.kind == Setting::ACTION)
        {
            arrow(x1 - 4, top + 3, true, on ? ink[ON_ACCENT] : ink[LINE]);
            textRight(x0, top + 2, x1 - 8, s.value, c);
        }
        else if (s.kind == Setting::INFO)
            textRight(x0, top + 2, x1, s.value, c);
    }

    // A row of the panel; set nullptr: an empty one
    static void settingsRow(const Settings &s, int row, const Setting *set, Paint paint)
    {
        const frens_pixel_t *ink = paint == Paint::GLASS ? s_glassInk : s_ink;
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        const int body = y0 + SET_HEAD, top = body + row * SET_ROW, in0 = x0 + 8, in1 = x1 - 10;
        const bool on = set && s.first + row == s.selected;
        // The row a question is about: black on amber, not to be taken for the usual selection
        frens_pixel_t warnInk[INKS];
        if (on && s.warn)
        {
            memcpy(warnInk, ink, sizeof(warnInk));
            warnInk[ACCENT] = ink[STAR];
            warnInk[ON_ACCENT] = FRENS_RGB(0, 0, 0);
            ink = warnInk;
        }
        int labelX1 = in1, valueX0 = in0;
        if (set)
        {
            const int valueW = set->value && *set->value ? textWidth(set->value) + 12 : 0;
            // The label goes first, but a value keeps 60 pixels when both are long
            labelX1 -= set->kind == Setting::CHOICE && valueW > 60 ? 60 : valueW;
            const int end = in0 + textWidth(set->label);
            valueX0 = (end < labelX1 ? end : labelX1) + 6;
        }
        for (s_y = top; s_y < top + SET_ROW; s_y++)
        {
            frame(x0, y0, x1, y1 - y0, 0, ink[LINE], ink[PANEL]);
            if (on)
                box(x0 + 3, top, x1 - 6, SET_ROW - 1, 2, ink[ACCENT]);
            if (set && set->kind == Setting::GROUP)
            {
                text(in0, top + 3, in1, set->label, ink[STAR]);
                rect(valueX0, top + 6, in1, 1, ink[LINE]);
            }
            else if (set)
            {
                text(in0, top + 2, labelX1, set->label, on ? ink[ON_ACCENT] : ink[TEXT]);
                drawValue(*set, valueX0, top, in1, on, ink);
            }
            scrollBar(x1 - 5, body, s.rows * SET_ROW - 1, s.first, s.rows, s.count, ink[SOFT], ink[LINE]);
            copyLine(x0, x1, paint);
        }
    }

    void drawSetting(const Settings &s, int index, const Setting &set, Paint paint)
    {
        const int row = index - s.first;
        if (row >= 0 && row < s.rows)
            settingsRow(s, row, &set, paint);
    }

    void drawSettings(const Settings &s, Paint paint)
    {
        const frens_pixel_t *ink = paint == Paint::GLASS ? s_glassInk : s_ink;
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        uint16_t helpStart[HELP_LINES];
        uint8_t helpLen[HELP_LINES];
        const int helpLines = wrapHelp(s, helpStart, helpLen), foot = y1 - settingsFoot(s, helpLines);
        const int body = y0 + SET_HEAD, end = body + s.rows * SET_ROW, in0 = x0 + 8, in1 = x1 - 10;
        static const char *const buttons[] = {"UNDO", "DEFAULT"};
        const int w = 66, gap = (x1 - x0 - 2 * w) / 3, help = foot + buttonsHeight(s);
        const char *const second = secondKeys(s);

        for (int row = s.count - s.first; row < s.rows; row++)
            settingsRow(s, row, nullptr, paint);
        for (s_y = y0; s_y < y1; s_y++)
        {
            if (s_y == body)
                s_y = end;
            frame(x0, y0, x1, y1 - y0, 0, ink[LINE], ink[PANEL]);
            bigText(in0, y0 + 4, in1, s.title, -1, ink[TEXT]);
            textRight(in0 + 2 * textWidth(s.title) + 8, y0 + 11, in1, s.note, ink[SOFT]);
            rect(x0 + 1, body - 3, x1 - 1, 1, ink[ACCENT]);
            if (s.button == NO_BUTTONS)
                rect(in0, foot + 1, in1, 1, ink[LINE]);
            else
                for (int i = 0; i < 2; i++)
                {
                    const int bx = x0 + gap + i * (w + gap);
                    const bool on = s.selected < 0 && s.button == i;
                    frame(bx, foot + 2, bx + w, 14, 2, on ? ink[ACCENT] : ink[LINE], on ? ink[ACCENT] : ink[PANEL]);
                    textCentre(bx, foot + 5, bx + w, buttons[i], on ? ink[ON_ACCENT] : i || s.changed ? ink[TEXT] : ink[LINE]);
                }
            for (int i = 0; i < helpLines; i++)
                if (inRow(help + 9 * i, FONT_CHAR_HEIGHT))
                    textClip(in0, help + 9 * i, s.help + helpStart[i], helpLen[i], s.warn ? ink[WARN] : ink[TEXT], in0, in1);
            keyLine(in0, y1 - (second ? 21 : 11), in1, s.keys, ink[STAR], ink[paint == Paint::GLASS ? TEXT : SOFT]);
            keyLine(in0, y1 - 11, in1, second, ink[STAR], ink[paint == Paint::GLASS ? TEXT : SOFT]);
            copyLine(x0, x1, paint);
        }
    }

    // ---- messages ------------------------------------------------------------------------------

    // Its text broken into lines: which of the message's lines each belongs to, where it starts
    // and how long it is
    struct Wrapped
    {
        uint8_t line[10], len[10];
        uint16_t start[10];
        int count;
    };
    constexpr int MSG_W = 240, MSG_ROW = 11;

    static void wrapMessage(const Message &m, Wrapped &w)
    {
        w.count = 0;
        for (int i = 0; i < m.count && w.count < 10; i++)
        {
            if (!m.lines[i])
                continue;
            int n = wrapText(m.lines[i], MSG_W - 20, w.start + w.count, w.len + w.count, 10 - w.count);
            if (!n) // an empty line stays one
                n = 1, w.start[w.count] = w.len[w.count] = 0;
            for (int k = 0; k < n; k++)
                w.line[w.count++] = (uint8_t)i;
        }
    }

    static void messageBox(const Message &m, const Wrapped &w, int &x0, int &y0, int &x1, int &y1)
    {
        const int h = 12 + (m.title ? 24 : 0) + w.count * MSG_ROW + (m.entry ? 22 : 0) + (m.keys ? 18 : 0) + 8;
        x0 = (WIDTH - MSG_W) / 2;
        x1 = x0 + MSG_W;
        y0 = (HEIGHT - h) / 2;
        y1 = y0 + h;
    }

    void messageBox(const Message &m, int &x0, int &y0, int &x1, int &y1)
    {
        Wrapped w;
        wrapMessage(m, w);
        messageBox(m, w, x0, y0, x1, y1);
    }

    void drawMessage(const Message &m, Paint paint)
    {
        const frens_pixel_t *ink = paint == Paint::GLASS ? s_glassInk : s_ink;
        Wrapped w;
        int x0, y0, x1, y1;
        wrapMessage(m, w);
        messageBox(m, w, x0, y0, x1, y1);
        const int body = y0 + 12 + (m.title ? 24 : 0);
        const frens_pixel_t edge = m.warn ? ink[WARN] : ink[ACCENT];
        // As keyLine() draws it: 10 pixels between two keys, where the text has two spaces
        int keysW = 0;
        if (m.keys)
        {
            keysW = textWidth(m.keys);
            for (const char *p = m.keys; (p = strstr(p, "  ")); p += 2)
                keysW += 10 - textWidth("  ");
        }
        for (s_y = y0; s_y < y1; s_y++)
        {
            frame(x0, y0, x1, y1 - y0, 0, edge, ink[PANEL]);
            rect(x0 + 1, y0 + 1, x1 - 1, 2, edge);
            if (m.title && 2 * textWidth(m.title) <= MSG_W - 12)
                bigText(x0 + (MSG_W - 2 * textWidth(m.title)) / 2, y0 + 11, x1 - 4, m.title, -1, m.warn ? ink[WARN] : ink[TEXT]);
            else if (m.title)
                textCentre(x0 + 6, y0 + 15, x1 - 6, m.title, m.warn ? ink[WARN] : ink[TEXT]);
            for (int i = 0; i < w.count; i++)
            {
                const int top = body + i * MSG_ROW;
                if (!inRow(top, FONT_CHAR_HEIGHT))
                    continue;
                const char *s = m.lines[w.line[i]] + w.start[i];
                const int x = x0 + (MSG_W - textWidth(s, w.len[i])) / 2;
                textClip(x, top, s, w.len[i], w.line[i] || m.title ? ink[SOFT] : m.warn ? ink[WARN] : ink[TEXT], x0 + 4, x1 - 4);
            }
            const int entry = body + w.count * MSG_ROW + 3;
            if (m.entry && inRow(entry, 14))
            {
                rect(x0 + 8, entry, x1 - 8, 14, ink[ACCENT]);
                if (inRow(entry + 3, FONT_CHAR_HEIGHT))
                    textClip(x0 + 13, entry + 3, m.entry, -1, ink[ON_ACCENT], x0 + 8, x1 - 8);
            }
            keyLine(x0 + (MSG_W - keysW) / 2, y1 - 17, x1 - 4, m.keys, ink[STAR], ink[TEXT]);
            copyLine(x0, x1, paint);
        }
    }

    // ---- the controller test ----------------------------------------------------------------

    static void disc(int cx, int cy, int radius, frens_pixel_t c)
    {
        const int dy = s_y - cy;
        if (dy < -radius || dy > radius)
            return;
        int half = radius;
        while (half * half + dy * dy > radius * radius + radius)
            half--;
        fill(cx - half, cx + half + 1, c);
    }

    // One arm of the cross. dx, dy: where it points
    static void padArm(int cx, int cy, int dx, int dy, frens_pixel_t arm, frens_pixel_t arrow)
    {
        constexpr int HALF = 6, LONG = 20;
        const int row = s_y - cy, side = row < 0 ? -row : row;
        if (dx)
        {
            if (side > HALF)
                return;
            fill(dx < 0 ? cx - LONG : cx + HALF + 1, dx < 0 ? cx - HALF : cx + LONG + 1, arm);
            if (side <= 3) // the arrow, its point outwards
                fill(dx < 0 ? cx - 17 + side : cx + 13, dx < 0 ? cx - 12 : cx + 18 - side, arrow);
            return;
        }
        const int out = row * dy; // distance from the middle
        if (out <= HALF || out > LONG)
            return;
        fill(cx - HALF, cx + HALF + 1, arm);
        if (out >= 13 && out <= 17)
        {
            const int half = 17 - out < 3 ? 17 - out : 3;
            fill(cx - half, cx + half + 1, arrow);
        }
    }

    // A page in the box of the settings: its frame, title and the line under that
    static void pageHead(const char *title, const frens_pixel_t *ink)
    {
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        frame(x0, y0, x1, y1 - y0, 0, ink[LINE], ink[PANEL]);
        bigText(x0 + 8, y0 + 4, x1 - 8, title, -1, ink[TEXT]);
        rect(x0 + 1, y0 + SET_HEAD - 3, x1 - 1, 1, ink[ACCENT]);
    }

    void drawPadTest(const PadTest &t, Paint paint)
    {
        const frens_pixel_t *ink = paint == Paint::GLASS ? s_glassInk : s_ink;
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        constexpr int R = 36, FACE = 16, ROW = 11;
        const int body = y0 + SET_HEAD, in0 = x0 + 8, in1 = x1 - 8, mid = (x0 + x1) / 2;
        const int cy = body + 61, left = in0 + R, right = in1 - R - 1;      // the middle of its two halves
        const int crossX = t.eight ? in0 + 34 : left, sources = cy + R + 16; // the first row
        const int rule = y1 - 15;
        auto held = [&](int bit) { return (t.down >> bit & 1) != 0; };
        auto fillOf = [&](int bit) { return held(bit) ? ink[ACCENT] : ink[BG]; };
        auto textOf = [&](int bit) { return held(bit) ? ink[ON_ACCENT] : ink[TEXT]; };
        auto button = [&](int x, int y, int radius, int bit, const char *name) {
            disc(x, y, radius, fillOf(bit));
            textCentre(x - 16, y - 4, x + 17, name, textOf(bit));
        };

        for (s_y = y0; s_y < y1; s_y++)
        {
            pageHead("Controller Test", ink);
            text(in0, body + 2, in1, t.testing, t.active < 0 ? ink[STAR] : ink[TEXT]);

            if (t.eight)
                frame(in0, cy - R + 3, in1, 2 * R - 6, 3, ink[SOFT], ink[LINE]);
            else
            {
                for (int i = 0; i < 2; i++) // L and R, behind the pad
                {
                    const int x = i ? right : left;
                    frame(x - 26, cy - R - 10, x + 27, 24, 3, ink[SOFT], fillOf(10 + i));
                    textCentre(x - 26, cy - R - 8, x + 27, i ? "R" : "L", textOf(10 + i));
                }
                for (int edge = 0; edge < 2; edge++)
                {
                    const frens_pixel_t c = edge ? ink[LINE] : ink[SOFT];
                    disc(left, cy, R - edge, c);
                    disc(right, cy, R - edge, c);
                    rect(left, cy - 28 + edge, right + 1, 52 - 2 * edge, c);
                }
            }
            rect(crossX - 6, cy - 6, crossX + 7, 13, ink[BG]);
            padArm(crossX, cy, 0, -1, fillOf(4), textOf(4));
            padArm(crossX, cy, 0, 1, fillOf(5), textOf(5));
            padArm(crossX, cy, -1, 0, fillOf(6), textOf(6));
            padArm(crossX, cy, 1, 0, fillOf(7), textOf(7));
            for (int i = 0; i < 2; i++)
            {
                const int x = mid - 3 + (i ? 24 : -24);
                textCentre(x - 24, cy - 8, x + 25, i ? "START" : "SELECT", ink[TEXT]);
                box(x - 13, cy + 4, x + 14, 9, 3, fillOf(2 + i));
            }
            if (t.eight)
            {
                button(in1 - 48, cy + 8, 11, 1, t.face[1]);
                button(in1 - 20, cy + 8, 11, 0, t.face[0]);
            }
            else
            {
                button(right, cy + FACE, 9, 0, t.face[0]);
                button(right - FACE, cy, 9, 1, t.face[1]);
                button(right + FACE, cy, 9, 8, t.face[2]);
                button(right, cy - FACE, 9, 9, t.face[3]);
            }
            textCentre(in0, cy + R + 4, in1, t.note, ink[STAR]);

            for (int i = 0; i < t.count; i++)
            {
                const PadTest::Source &s = t.sources[i];
                const int top = sources + i * ROW;
                if (!inRow(top - 1, ROW))
                    continue;
                const frens_pixel_t c = i == t.active ? ink[TEXT] : ink[SOFT];
                disc(in0 + 3, top + 3, 3, s.down ? ink[ACCENT] : ink[LINE]);
                text(in0 + 12, top, in0 + 54, s.name, c);
                text(in0 + 56, top, s.extra ? in1 - textWidth(s.extra) - 6 : in1, s.status, c);
                textRight(in0 + 56, top, in1, s.extra, c);
            }
            rect(in0, rule, in1, 3, t.hold ? ink[SOFT] : ink[LINE]);
            rect(in0, rule, in0 + (in1 - in0) * t.hold / 100, 3, ink[ACCENT]);
            keyLine(in0, y1 - 11, in1, t.keys, ink[STAR], ink[paint == Paint::GLASS ? TEXT : SOFT]);
            copyLine(x0, x1, paint);
        }
    }

    // ---- USB drive mode, date and time ------------------------------------------------------

    void drawUsbDrive(const UsbDrive &u, Paint paint)
    {
        const frens_pixel_t *ink = paint == Paint::GLASS ? s_glassInk : s_ink;
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        const int body = y0 + SET_HEAD, in0 = x0 + 8, in1 = x1 - 8;
        const int card = in0 + 18, cardY = body + 14, cardW = 40, cardH = 52; // the SD card
        const int pc = in1 - 86, pcY = body + 14, pcW = 70, pcH = 44;         // the computer
        const int cable = cardY + 25, words = body + 88;
        const bool mounted = u.state != UsbDrive::WAITING, awake = u.state == UsbDrive::MOUNTED;
        uint16_t start[4];
        uint8_t len[4];
        const int lines = wrapText(u.text, in1 - in0, start, len, 4);

        for (s_y = y0; s_y < y1; s_y++)
        {
            pageHead("USB Drive Mode", ink);

            if (mounted)
                rect(card + cardW, cable, pc, 3, awake ? ink[ACCENT] : ink[SOFT]);
            else
                for (int i = 0; i < 4; i++)
                    disc(card + cardW + 11 + 14 * i, cable + 1, 2, i == u.step ? ink[STAR] : ink[LINE]);

            if (inRow(cardY, cardH))
            {
                const int row = s_y - cardY, cut = row < 9 ? 9 - row : 0;
                const bool rim = row == 0 || row == cardH - 1;
                fill(card, card + cardW - cut, ink[SOFT]);
                if (!rim)
                    fill(card + 1, card + cardW - cut - 1, ink[LINE]);
                if (row >= 4 && row < 13)
                    for (int i = 0; i < 5; i++)
                        fill(card + 4 + 5 * i, card + 7 + 5 * i, ink[FOLDER]);
            }
            box(card + 3, cardY + 22, card + cardW - 3, 22, 1, ink[BG]);
            bigText(card + (cardW - 2 * textWidth("SD") + 2) / 2, cardY + 25, card + cardW, "SD", -1, ink[TEXT]);

            rect(pc + pcW / 2 - 6, pcY + pcH, pc + pcW / 2 + 6, 5, ink[LINE]);
            box(pc + pcW / 2 - 18, pcY + pcH + 5, pc + pcW / 2 + 18, 3, 1, ink[SOFT]);
            frame(pc, pcY, pc + pcW, pcH, 2, ink[SOFT], ink[LINE]);
            rect(pc + 4, pcY + 4, pc + pcW - 4, pcH - 8, awake ? ink[ACCENT] : ink[BG]);
            if (awake) // a folder on its screen
            {
                const int fx = pc + pcW / 2 - 13, fy = pcY + 12;
                box(fx, fy, fx + 12, 6, 1, ink[FOLDER]);
                box(fx, fy + 3, fx + 26, 17, 1, ink[FOLDER]);
                rect(fx + 2, fy + 6, fx + 24, 1, ink[ACCENT]);
            }
            else
                textCentre(pc, pcY + 18, pc + pcW, mounted ? "z z z" : "?", ink[SOFT]);

            textCentre(in0, words, in1, u.status, awake ? ink[TEXT] : ink[STAR]);
            for (int i = 0; i < lines; i++)
                if (inRow(words + 16 + i * MSG_ROW, FONT_CHAR_HEIGHT))
                    textClip((in0 + in1 - textWidth(u.text + start[i], len[i])) / 2, words + 16 + i * MSG_ROW, u.text + start[i],
                             len[i], ink[SOFT], in0, in1);
            textCentre(in0, y1 - 32, in1, u.note, ink[STAR]);
            rect(in0, y1 - 16, in1, 1, ink[LINE]);
            keyLine(in0, y1 - 11, in1, u.keys, ink[STAR], ink[paint == Paint::GLASS ? TEXT : SOFT]);
            copyLine(x0, x1, paint);
        }
    }

    void drawDateTime(const DateTime &d, Paint paint)
    {
        static const char *const names[5] = {"Day", "Month", "Year", "Hour", "Minute"};
        static const int16_t left[5] = {-88, -34, 20, -47, 7}, width[5] = {40, 40, 68, 40, 40}; // from the middle
        const frens_pixel_t *ink = paint == Paint::GLASS ? s_glassInk : s_ink;
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        const int body = y0 + SET_HEAD, in0 = x0 + 8, in1 = x1 - 8, mid = (x0 + x1) / 2;
        const int rows[2] = {body + 21, body + 91}; // the boxes of the date and of the time
        constexpr int H = 24;
        const char *const second = strchr(d.keys, '\n');
        char figures[5][6];
        for (int i = 0; i < 5; i++)
            snprintf(figures[i], sizeof(figures[i]), i == 2 ? "%04d" : "%02d", d.value[i]);

        for (s_y = y0; s_y < y1; s_y++)
        {
            pageHead("Date & Time", ink);
            for (int i = 0; i < 5; i++)
            {
                const int top = rows[i > 2], a = mid + left[i], b = a + width[i];
                const bool on = i == d.field;
                textCentre(a - 8, top - 15, b + 8, names[i], on ? ink[TEXT] : ink[SOFT]);
                frame(a, top, b, H, 2, on ? ink[ACCENT] : ink[LINE], on ? ink[ACCENT] : ink[BG]);
                bigText(a + (width[i] - 2 * textWidth(figures[i]) + 2) / 2, top + 5, b, figures[i], -1, on ? ink[ON_ACCENT] : ink[TEXT]);
                if (i == 3)
                    bigText(b + 5, top + 5, b + 14, ":", -1, ink[SOFT]);
                if (on)
                    for (int r = 0; r < 4; r++) // UP and DOWN change it
                    {
                        rect((a + b) / 2 - r, top - 5 + r, (a + b) / 2 + r + 1, 1, ink[ACCENT]);
                        rect((a + b) / 2 - r, top + H + 4 - r, (a + b) / 2 + r + 1, 1, ink[ACCENT]);
                    }
            }
            textCentre(in0, rows[0] + H + 11, in1, d.date, ink[TEXT]);
            textCentre(in0, rows[1] + H + 13, in1, d.note, ink[STAR]);
            rect(in0, y1 - 26, in1, 1, ink[LINE]);
            keyLine(in0, y1 - 21, in1, d.keys, ink[STAR], ink[paint == Paint::GLASS ? TEXT : SOFT]);
            keyLine(in0, y1 - 11, in1, second ? second + 1 : nullptr, ink[STAR], ink[paint == Paint::GLASS ? TEXT : SOFT]);
            copyLine(x0, x1, paint);
        }
    }

    void drawSystemInfo(const SystemInfo &s, Paint paint)
    {
        const frens_pixel_t *ink = paint == Paint::GLASS ? s_glassInk : s_ink;
        const frens_pixel_t soft = ink[paint == Paint::GLASS ? TEXT : SOFT];
        int x0, y0, x1, y1;
        settingsBox(x0, y0, x1, y1);
        const int body = y0 + SET_HEAD, in0 = x0 + 8, in1 = x1 - 8;
        const int side = s.repo ? codeSide(*s.repo) : 0, left = in1 - side - 6;
        uint16_t start[3];
        uint8_t len[3];
        const int boardLines = wrapText(s.board, left - in0, start, len, 3);
        for (s_y = y0; s_y < y1; s_y++)
        {
            pageHead("System info", ink);
            const char *const lines[] = {s.name, s.version, s.chip, s.config};
            for (int i = 0; i < 4; i++)
                text(in0, body + 6 + 12 * i, left, lines[i], i ? soft : ink[TEXT]);
            for (int i = 0; i < boardLines; i++)
                textClip(in0, body + 54 + 12 * i, s.board + start[i], len[i], soft, in0, left);
            if (s.repo)
            {
                codeRow(*s.repo, in1 - side, body + 5);
                textCentre(in1 - side, body + 8 + side, in1, "GitHub", soft);
            }
            rect(in0, body + 92, in1, 1, ink[LINE]);
            for (int i = 0; i < 4; i++)
            {
                const SystemInfo::Memory &m = s.memory[i];
                const int top = body + 96 + i * 18;
                text(in0, top, in1, m.name, ink[STAR]);
                textRight(in0, top, in1, m.text, soft);
                if (m.permille < 0)
                    continue;
                frame(in0, top + 9, in1, 6, 1, ink[LINE], ink[BG]);
                const int used = (in1 - in0 - 2) * m.permille / 1000;
                rect(in0 + 1, top + 10, in0 + 1 + (used ? used : 1), 4, ink[ACCENT]);
            }
            rect(in0, y1 - 15, in1, 1, ink[LINE]);
            keyLine(in0, y1 - 11, in1, s.keys, ink[STAR], soft);
            copyLine(x0, x1, paint);
        }
    }

    // ---- writing a game into flash -------------------------------------------------------------
    void drawProgress(const Progress &p, bool all)
    {
        const frens_pixel_t *ink = s_ink;
        constexpr int x0 = (WIDTH - MSG_W) / 2, x1 = x0 + MSG_W, in0 = x0 + 12, in1 = x1 - 12, barH = 10;
        const int H = p.compact ? 93 : 132, y0 = p.compact ? 97 : (HEIGHT - H) / 2, y1 = y0 + H;
        const int bar = y0 + (p.compact ? 48 : 76), numbers = bar + barH + 5;
        const int names = p.compact ? 2 : 3, title = y0 + (p.compact ? 8 : 14), name = y0 + (p.compact ? 22 : 33);
        uint16_t start[3];
        uint8_t len[3];
        const int lines = all && p.name ? wrapText(p.name, in1 - in0, start, len, names) : 0;
        const uint32_t done = p.finished || p.done > p.total ? p.total : p.done;
        const int filled = p.finished ? in1 - in0 : p.total ? (int)((uint64_t)done * (in1 - in0) / p.total) : 0;
        char kb[28], percent[16];
        if (p.finished)
            snprintf(kb, sizeof(kb), "Done");
        else if (!p.total)
            kb[0] = 0; // nothing read yet
        else if (p.count)
            snprintf(kb, sizeof(kb), "%u of %u", (unsigned)done, (unsigned)p.total);
        else
            snprintf(kb, sizeof(kb), "%u of %u KB", (unsigned)(done / 1024), (unsigned)((p.total + 1023) / 1024));
        snprintf(percent, sizeof(percent), "%d%%", filled * 100 / (in1 - in0));
        for (s_y = all ? 0 : bar; s_y < (all ? HEIGHT : numbers + FONT_CHAR_HEIGHT); s_y++)
        {
            fill(0, WIDTH, ink[BG]);
            frame(x0, y0, x1, H, 0, ink[ACCENT], ink[PANEL]);
            rect(x0 + 1, y0 + 1, x1 - 1, 2, ink[ACCENT]);
            if (all)
            {
                textCentre(in0, title, in1, p.title, ink[SOFT]);
                for (int i = 0; i < lines; i++)
                    if (inRow(name + i * 11 + (names - lines) * 5, FONT_CHAR_HEIGHT))
                        textClip(x0 + (MSG_W - textWidth(p.name + start[i], len[i])) / 2, name + i * 11 + (names - lines) * 5,
                                 p.name + start[i], len[i], ink[TEXT], in0, in1);
                textCentre(in0, y1 - (p.compact ? 15 : 18), in1, p.note, ink[STAR]);
            }
            if (inRow(bar, barH))
            {
                const int cut = cornerCut(s_y - bar, barH, 3);
                fill(in0 + cut, in1 - cut, ink[LINE]);
                if (in0 + filled > in0 + cut)
                    fill(in0 + cut, in0 + filled < in1 - cut ? in0 + filled : in1 - cut, ink[ACCENT]);
            }
            text(in0, numbers, in1, kb, ink[SOFT]);
            textRight(in0, numbers, in1, percent, ink[TEXT]);
            copyLine(all ? 0 : x0, all ? WIDTH : x1, Paint::OPAQUE);
        }
    }

    // ---- the splash screen ---------------------------------------------------------------------

    // ---- the splash screen's animation: all of it follows from the tick, nothing is kept -----

    constexpr int SPLASH_X = 6, SPLASH_Y = 8; // the picture
    constexpr int FIREWORK_ROWS = 72, KNEE_X = 270;

    static void dot(int x, int y, int size, frens_pixel_t c)
    {
        if (inRow(y, size))
            fill(x, x + size, c);
    }

    // The path of the dot: along the line, then up
    static int pathY(int x, int y)
    {
        const int d = x - KNEE_X;
        return d <= 0 ? y : y - d * d * (y - BANG_Y) / ((BANG_X - KNEE_X) * (BANG_X - KNEE_X));
    }

    static void splashLine(int tick, int x0, int x1, int y, frens_pixel_t ink)
    {
        static const frens_pixel_t glow[] = {FRENS_RGB(255, 255, 255), FRENS_RGB(255, 240, 144), FRENS_RGB(255, 208, 64), FRENS_RGB(255, 152, 48), FRENS_RGB(240, 96, 40)};
        if (tick >= SPLASH_BURST)
        {
            // The bend burns away, the line runs on to the edge
            const int t = tick - SPLASH_BURST, to = KNEE_X + t * 3;
            rect(x0, y, to < x1 ? to : x1, 1, ink);
            for (int x = KNEE_X; x < BANG_X - 2 * t; x++)
                if (s_y <= pathY(x, y) && s_y >= pathY(x + 1, y))
                    fill(x, x + 1, ink);
            return;
        }
        const int head = x0 + (BANG_X - x0) * (tick < 0 ? 0 : tick) / SPLASH_BURST;
        for (int x = x0; x <= head; x++)
        {
            const int y0 = pathY(x, y), y1 = x < head ? pathY(x + 1, y) : y0, back = (head - x) / 6;
            if (s_y <= y0 && s_y >= y1)
                fill(x, x + 1, back < 5 ? glow[back] : ink);
        }
        const int hy = pathY(head, y);
        if (inRow(hy - 1, 3))
            fill(head - (s_y == hy ? 2 : 1), head + (s_y == hy ? 3 : 2), glow[s_y == hy ? 0 : 1]);
    }

    // Bright colours in a circle of 192 steps
    static frens_pixel_t rainbow(int at)
    {
        at = at % 192;
        const int part = at >> 5, up = 80 + (at & 31) * 175 / 31, down = 335 - up;
        const int r = part == 0 || part == 5 ? 255 : part == 1 ? down : part == 4 ? up : 80;
        const int g = part == 1 || part == 2 ? 255 : part == 3 ? down : part == 0 ? up : 80;
        const int b = part == 3 || part == 4 ? 255 : part == 5 ? down : part == 2 ? up : 80;
        return FRENS_RGB(r, g, b);
    }

    // The light of the explosion runs over the title, from the right to the left, and leaves it in
    // colours that flow on
    static void titleColours(int tick, int top, int x0, frens_pixel_t ink)
    {
        const int t = tick - SPLASH_BURST - 4;
        if (t < 0 || !inRow(top, 16))
            return;
        const int slant = (s_y - top) / 2, at = WIDTH + 8 - t * 5 - slant;
        for (int x = at < x0 ? x0 : at; x < WIDTH; x++)
            if (s_px[x] == ink)
                s_px[x] = x < at + 14 ? FRENS_RGB(255, 255, 255) : rainbow(x + slant + tick);
    }

    static void burst(int t, int life, int cx, int cy, int radius, int count, int turn, const frens_pixel_t *ink)
    {
        // The unit circle in 32 steps, times 64
        static const int8_t wave[] = {0, 12, 24, 36, 45, 53, 59, 63, 64, 63, 59, 53, 45, 36, 24, 12, 0, -12, -24, -36, -45, -53, -59, -63, -64, -63, -59, -53, -45, -36, -24, -12};
        if (t < 0 || t >= life)
            return;
        for (int tail = 2; tail >= 0; tail--)
        {
            const int age = t - tail * 3;
            if (age < 0)
                continue;
            const int u = age * 256 / life, out = u * (512 - u) >> 8; // fast, then slowing down
            const int fall = 14 * u * u >> 16, shade = u * 4 >> 8;
            for (int i = 0; i < count; i++)
            {
                const int a = (i * 32 / count + turn) & 31;
                if (u > 170 && ((age + i * 3) & 4)) // it flickers out
                    continue;
                const int reach = radius - (i & 1) * radius / 6;
                const int x = cx + (wave[(a + 8) & 31] * reach * out >> 14), y = cy + (wave[a] * reach * out >> 14) + fall;
                dot(x, y, tail || u > 150 ? 1 : 2, ink[shade + tail < 4 ? shade + tail : 4]);
            }
        }
    }

    static void firework(int tick)
    {
        static const frens_pixel_t gold[] = {FRENS_RGB(255, 255, 224), FRENS_RGB(255, 208, 64), FRENS_RGB(255, 136, 40), FRENS_RGB(208, 56, 40), FRENS_RGB(112, 32, 40)};
        static const frens_pixel_t blue[] = {FRENS_RGB(240, 255, 255), FRENS_RGB(112, 216, 255), FRENS_RGB(64, 144, 255), FRENS_RGB(56, 80, 200), FRENS_RGB(40, 40, 104)};
        static const frens_pixel_t green[] = {FRENS_RGB(240, 255, 224), FRENS_RGB(160, 255, 112), FRENS_RGB(64, 216, 96), FRENS_RGB(32, 136, 80), FRENS_RGB(24, 64, 48)};
        const int t = tick - SPLASH_BURST;
        if (t < 0)
            return;
        if (t < 7) // the flash
        {
            const int r = t < 4 ? 2 + 2 * t : 14 - 2 * t, d = s_y - BANG_Y;
            for (int x = -r; x <= r; x++)
                if (x * x + d * d <= r * r)
                    fill(BANG_X + x, BANG_X + x + 1, t < 3 ? FRENS_RGB(255, 255, 255) : gold[1]);
        }
        burst(t, 72, BANG_X, BANG_Y, 36, 16, 0, gold);
        burst(t, 60, BANG_X, BANG_Y, 19, 8, 2, blue);
        burst(t - 14, 56, BANG_X - 46, BANG_Y + 6, 24, 12, 1, green);
        burst(t - 26, 56, BANG_X - 92, BANG_Y - 2, 24, 12, 0, blue);
    }

    // A clip's frame is a row of steps through its part of the picture, left to right, top to
    // bottom. A step is a byte, the kind in the upper two bits and the number of pixels less one
    // in the others (63: a byte more to add, and again after 255):
    //   0  they stay as they are
    //   1  a palette index for each follows
    //   2  they are copied from elsewhere in the part, the distance follows in two bytes
    //   3  the same, the distance in one byte
    // Ahead (> 0) is still the frame before, behind the new one: a scrolling picture moves over.
    void drawClip(const Splash &s, ClipState &state, uint32_t us)
    {
        if (!s.clip)
            return;
        const Clip &c = *s.clip;
        const int left = SPLASH_X + c.x, top = SPLASH_Y + c.y, w = c.width, size = c.width * c.height;
        const uint32_t due = (uint32_t)((uint64_t)us * c.rate / 1000000);
        while (state.frame < due)
        {
            if (state.frame % c.frames == 0)
                state.at = c.data;
            const uint8_t *in = state.at;
            for (int i = 0; i < size;)
            {
                const uint8_t kind = *in >> 6;
                int n = *in++ & 63;
                if (n == 63)
                    do
                        n += *in;
                    while (*in++ == 255);
                n++;
                int from = 0;
                if (kind == 2)
                {
                    from = (int16_t)(in[0] | in[1] << 8);
                    in += 2;
                }
                else if (kind == 3)
                    from = (int8_t)*in++;
                while (n > 0)
                {
                    const int x = i % w, y = i / w;
                    int m = w - x < n ? w - x : n; // up to the end of the row
                    if (kind)
                    {
                        frens_pixel_t *d = s_line(top + y) + left + x;
                        if (kind == 1)
                            for (int k = 0; k < m; k++)
                                d[k] = s.picture->palette[*in++];
                        else
                        {
                            const int j = i + from, sx = j % w;
                            if (w - sx < m)
                                m = w - sx;
                            const frens_pixel_t *o = s_line(top + j / w) + left + sx;
                            for (int k = 0; k < m; k++)
                                d[k] = o[k];
                        }
                    }
                    i += m;
                    n -= m;
                }
            }
            state.at = in;
            state.frame++;
        }
    }

    void drawSplash(const Splash &s, int tick, SplashPart part)
    {
        const frens_pixel_t *ink = themes[0].ink; // the picture is dark, whatever the theme
        const Picture8 &p = *s.picture;
        const int px = SPLASH_X, py = SPLASH_Y, x0 = px + p.width + 6, x1 = WIDTH - 3;
        const int rows = part != SplashPart::MOVING ? HEIGHT : tick <= SPLASH_FRAMES ? FIREWORK_ROWS : py + 16; // the title goes on
        for (s_y = 0; s_y < rows; s_y++)
        {
            fill(0, WIDTH, ink[BG]);
            rect(px - 1, py - 1, px + p.width + 1, p.height + 2, ink[LINE]);
            if (inRow(py, p.height))
            {
                const uint8_t *src = p.pixels + (s_y - py) * p.width;
                for (int x = 0; x < p.width; x++)
                    s_px[px + x] = p.palette[src[x]];
            }
            int y = 8;
            bigText(x0, y, WIDTH, s.title, -1, ink[STAR]);
            titleColours(tick, y, x0, ink[STAR]);
            y += 20;
            text(x0, y, x1, s.subtitle, ink[SOFT]);
            y += 12;
            splashLine(tick, x0, x1, y, ink[ACCENT]);
            y += 2;
            for (int i = 0; i < s.creditCount; i++)
            {
                if (s.credits[i].what)
                {
                    y += 4;
                    text(x0, y, x1, s.credits[i].what, ink[SOFT]);
                    y += 9;
                }
                text(x0, y, x1, s.credits[i].who, ink[TEXT]);
                y += 9;
            }
            textCentre(px, py + p.height + 8, px + p.width, s.version, ink[STAR]);
            textCentre(0, HEIGHT - 12, WIDTH, s.link, ink[SOFT]);
            firework(tick);
            copyLine(part == SplashPart::PAGE ? 0 : x0 - 2, WIDTH, Paint::OPAQUE);
        }
    }

    // ---- a screen of the application's own -----------------------------------------------------

    namespace Canvas
    {
        void line(int y, Ink back)
        {
            s_y = y;
            MenuGfx::fill(0, WIDTH, s_ink[back]);
        }
        void fill(int x0, int top, int x1, int h, Ink c) { rect(x0, top, x1, h, s_ink[c]); }
        void box(int x0, int top, int x1, int h, int radius, Ink c) { MenuGfx::box(x0, top, x1, h, radius, s_ink[c]); }
        void text(int x0, int top, int x1, const char *s, Ink c) { MenuGfx::text(x0, top, x1, s, s_ink[c]); }
        void textRight(int x0, int top, int x1, const char *s, Ink c) { MenuGfx::textRight(x0, top, x1, s, s_ink[c]); }
        void textCentre(int x0, int top, int x1, const char *s, Ink c) { MenuGfx::textCentre(x0, top, x1, s, s_ink[c]); }
        void part(int x, int top, int x1, const char *s, int n, Ink c, Size size)
        {
            if (size == Size::LARGE)
                bigText(x, top, x1, s, n, s_ink[c]);
            else if (size == Size::NORMAL)
                textClip(x, top, s, n, s_ink[c], x, x1);
            else if (inRow(top, 2 * FONT_CHAR_HEIGHT))
            {
                const int y = s_y;
                s_y = top + (y - top) / 2;
                textClip(x, top, s, n, s_ink[c], x, x1);
                s_y = y;
            }
        }
        void stars(int x, int top, int rating) { MenuGfx::stars(x, top, rating, s_ink[STAR], s_ink[LINE]); }
        void scrollBar(int x, int top, int h, int first, int rows, int count)
        {
            MenuGfx::scrollBar(x, top, h, first, rows, count, s_ink[ACCENT], s_ink[PANEL]);
        }
        void code(int x, int top, const Code &code)
        {
            if (inRow(top, codeSide(code)))
                codeRow(code, x, top);
        }
        void show(int circle)
        {
            s_circle = circle;
            copyLine(0, WIDTH, Paint::OPAQUE);
            s_circle = 0;
        }
    }
}

#endif // FRENS_GFX_MENU
