/*
 * carousel.cpp - the game carousel of the multi-game arcade ports, see
 * carousel.h. Modelled on pico-galagino's galagino/gal_menu.c: the scroll
 * towards the selection, the pages, and attract mode's reel.
 *
 * The screen, 320x240:
 *   rows   0- 15  the header, the program name
 *   rows  16-223  the window: slots of 104 rows, a 96-row picture in each,
 *                 the selected slot in the middle (window rows 52-155)
 *   rows 224-239  the footer: the help and the countdown
 * In a slot the picture box is x 12-139, the title from x 152, 20 columns of
 * the 8x8 font drawn twice as high, centred on the picture, and the version
 * below it.
 *
 * Nothing is kept of the drawing: a changed window is drawn again in full,
 * from the pictures in flash, about 50 KB a frame while it scrolls.
 *
 * With the graphical menu (FRENS_GFX_MENU) it is drawn in the menu's theme and
 * font through MenuGfx::Canvas, a line at a time, and the port adds
 * arcade_ui.cpp as well. With "Pictures in list" off the slots are rows of
 * text, 17 on the screen: the same carousel with another slot height. Games
 * that fit all at once stand still.
 */
#ifdef CAROUSEL_HOST
#include "carousel_host.h"
static inline bool display_frame_begin(void) { return true; }
static inline void display_frame_end(void) {}
#else
#include "FrensHelpers.h"
#include "display_sync.h"
#if !PICO_RP2350
#error "carousel.cpp is for RP2350 builds only"
#endif
#endif
#include "carousel.h"
#include "FrensFonts.h"
#if FRENS_GFX_MENU
#ifndef CAROUSEL_HOST
#include "menu.h"
#include "settings.h"
#endif
#include <stdio.h>
#include "arcade_ui.h"
#endif
#include "frens_pixel.h"

#include <string.h>

#define SCR_W 320
#define WIN_Y 16
#define WIN_H 208
#define FOOT_Y 224
#define SLOT_H 104
#define PIC_X 12
#define PIC_Y 4 // in the slot
#define TEXT_X 152
#define TEXT_COLS 20
#define TITLE_LINES 3
#define TITLE_PITCH 18 // a title line: 16 rows (the font twice as high) and 2
#define SUB_GAP 6
#define SUB_PITCH 10 // a line of the version

#define REEL_MIN (8 * SLOT_H) // the reel runs at least this far
#define ROW_H 12              // without the pictures: a game's row, as in the emulators' list
#define ROWS_Y 2              // the window row of the first of 17
#define REEL_FRAMES 120       // about as long as it runs at full speed
#define REEL_TICK 6           // two games: frames a game, before it slows down
#define BLINK_FRAMES 72       // four blinks of 16 frames
#define REVEAL_US 667000      // the circle after the splash screen

// A direction held this long after its press scrolls on fast, the selection
// the game in the middle: UP/DOWN a game, LEFT/RIGHT a page of three, in
// FAST_FRAMES frames
#define HOLD_FRAMES 90 // 1.5 s
#define FAST_FRAMES 4
#define ROW_HOLD_FRAMES 30 // rows of text: sooner, 0.5 s

enum
{
    DIRTY_WINDOW = 1,
    DIRTY_FOOTER = 2,
    DIRTY_HEADER = 4,
    DIRTY_ALL = 7,
};

enum
{
    REEL_SPIN = 1,
    REEL_BLINK,
};

// 12 bytes, less than the variables of the text menus it replaces: the ports
// are short of SRAM (hold sits in what was padding)
static struct
{
    uint16_t offset;     // three games or more: the list row at window row 0
    int16_t count;       // frames without input; while the reel runs what is
                         // still to go, pixels or with two games steps: it
                         // stops on its target by this count alone
    uint32_t n : 9;      // listed sets
    uint32_t sel : 9;    // the selected one, an index into them
    uint32_t prev : 5;   // last frame's CAROUSEL_UP .. CAROUSEL_PLAY
    uint32_t reel : 2;   // REEL_SPIN, REEL_BLINK or 0
    uint32_t dirty : 3;  // DIRTY_*
    uint8_t frames : 7;  // the reel's frames; three games or more: while it
                         // spins, its full speed in pixels a frame
    uint8_t hold;        // frames a direction is held since its press (to
                         // HOLD_FRAMES), 0: none pressed
} cs;
static_assert(sizeof(cs) == 12, "the carousel's state");
#if FRENS_GFX_MENU
static uint32_t revealAt;  // when the circle began; 0: the screen is whole
static bool revealWaiting; // it begins with the next drawing
#endif
static_assert(CAROUSEL_MAX_GAMES < 512, "cs.n");
static_assert((uint32_t)CAROUSEL_MAX_GAMES * SLOT_H < 65536u, "cs.offset: the list's rows");
static_assert((WIN_H - 2 * ROWS_Y) % ROW_H == 0 && (WIN_H - ROW_H) / 2 % ROW_H == ROWS_Y, "whole rows, with one in the middle");

// The selected game shows grey: the blink's off phases
static bool blinkOff()
{
    return cs.reel == REEL_BLINK && ((cs.frames / 8) & 1);
}

// The countdown, in whole seconds
static int secsLeft(int timeout)
{
    return (timeout - cs.count + 59) / 60;
}

// --- The listed sets -----------------------------------------------------------

// The k-th listed set
static int setAt(const CarouselPort &p, int k)
{
    for (int s = 0; s < p.count; s++)
        if (p.listed(s) && k-- == 0)
            return s;
    return -1;
}

// A set as an index into the listed ones, or -1
static int indexOf(const CarouselPort &p, int set)
{
    int k = 0;
    for (int s = 0; s < p.count; s++)
        if (p.listed(s))
        {
            if (s == set)
                return k;
            k++;
        }
    return -1;
}

// --- Position ------------------------------------------------------------------

// The games as rows of text, without their pictures
static bool compact()
{
#if FRENS_GFX_MENU
    return settings.lcd.menuHideArt;
#else
    return false;
#endif
}

static int slotH()
{
    return compact() ? ROW_H : SLOT_H;
}

// The games that LEFT and RIGHT move
static int page()
{
    return compact() ? 10 : 3;
}

static int listLen()
{
    return cs.n * slotH();
}

// All games are on the screen at once: they stand still, else the list scrolls round
static bool still()
{
    return listLen() <= WIN_H;
}

// The scroll position with game k in the middle
static int offsetOf(int k)
{
    const int h = slotH(), len = listLen();
    return still() ? 0 : ((k * h - (WIN_H - h) / 2) % len + len) % len;
}

// The game on window row wy, as an index (-1: none), and its row in the slot
static int slotAt(int wy, int *r)
{
    const int h = slotH(), len = listLen();
    int pos;
    if (compact() && (wy < ROWS_Y || wy >= WIN_H - ROWS_Y)) // whole rows only
        return -1;
    if (still())
    {
        pos = wy - (compact() ? ROWS_Y : (WIN_H - len) / 2);
        if (pos < 0 || pos >= len)
            return -1;
    }
    else
    {
        pos = (wy + cs.offset) % len;
    }
    *r = pos % h;
    return pos / h;
}

// --- Input -----------------------------------------------------------------------

void carouselBegin(const CarouselPort &p, int sel)
{
    int n = 0;
    for (int s = 0; s < p.count && n < CAROUSEL_MAX_GAMES; s++)
        if (p.listed(s))
            n++;
    memset(&cs, 0, sizeof(cs));
    cs.n = n;
    const int k = indexOf(p, sel);
    cs.sel = k >= 0 && k < n ? k : 0;
    cs.offset = (uint16_t)(n ? offsetOf(cs.sel) : 0);
    cs.prev = 0x1f; // held buttons do not count until released
    cs.dirty = DIRTY_ALL;
#if FRENS_GFX_MENU
    revealWaiting = false;
    revealAt = 0;
#endif
}

void carouselRedraw()
{
    // The button that left the settings menu, often still held, is not for the list
    cs.prev = 0x1f;
    cs.hold = 0;
    cs.offset = (uint16_t)(cs.n ? offsetOf(cs.sel) : 0); // "Pictures in list" may have changed
    cs.dirty = DIRTY_ALL;
}

#if FRENS_GFX_MENU
void carouselReveal()
{
    revealWaiting = true;
}
#endif

void carouselAttract(const CarouselPort &p, int set)
{
    const int t = indexOf(p, set);
    if (cs.n == 0 || t < 0)
        return;
    cs.frames = 0;
    cs.dirty |= DIRTY_FOOTER;
    if (cs.n == 1)
    {
        cs.sel = t;
        cs.reel = REEL_BLINK;
        return;
    }
    cs.reel = REEL_SPIN;
    if (!still())
    {
        // forward only, as with DOWN, so the games run up the screen
        const int len = listLen();
        int left = ((offsetOf(t) - cs.offset) % len + len) % len;
        while (left < (compact() ? REEL_MIN / 2 : REEL_MIN))
            left += len;
        cs.count = (int16_t)left;
        // about as long whatever the distance, at most half a slot a frame
        const int speed = left / REEL_FRAMES;
        const int least = compact() ? 4 : 12;
        cs.frames = speed < least ? least : speed > SLOT_H / 2 ? SLOT_H / 2 : speed;
    }
    else
    {
        int left = (t - cs.sel + cs.n) % cs.n;
        while (left < 6)
            left += cs.n;
        cs.count = (int16_t)left;
    }
}

// A frame of the reel. Returns the set to start, or -1.
static int reelFrame(const CarouselPort &p)
{
    if (cs.reel == REEL_BLINK)
    {
        const bool was = blinkOff();
        cs.frames = cs.frames + 1;
        if (blinkOff() != was)
            cs.dirty |= DIRTY_WINDOW;
        if (cs.frames < BLINK_FRAMES)
            return -1;
        cs.reel = 0;
        return setAt(p, cs.sel);
    }

    if (!still())
    {
        // full speed, then slowing down over the last games; the game in the
        // middle of the window is the selection
        int step = cs.count / 8;
        step = step > (int)cs.frames ? (int)cs.frames : step < 2 ? 2 : step;
        if (step > cs.count)
            step = cs.count;
        cs.offset = (uint16_t)((cs.offset + step) % listLen());
        cs.count = (int16_t)(cs.count - step);
        int r;
        cs.sel = slotAt(WIN_H / 2, &r);
        cs.dirty |= DIRTY_WINDOW;
    }
    else
    {
        // the colour moves a game at a time, slower over the last three
        const int tick = REEL_TICK + (cs.count <= 3 ? (4 - cs.count) * 4 : 0);
        cs.frames = cs.frames + 1;
        if (cs.frames < tick)
            return -1;
        cs.frames = 0;
        cs.sel = (cs.sel + 1) % cs.n;
        cs.count--;
        cs.dirty |= DIRTY_WINDOW;
    }
    if (cs.count == 0)
    {
        // on the target: the distance was counted to it
        cs.reel = REEL_BLINK;
        cs.frames = 0;
    }
    return -1;
}

int carouselFrame(const CarouselPort &p, uint32_t buttons)
{
    if (cs.n == 0)
        return -1;
    const uint32_t held = buttons & 0x3f;
    const uint32_t pressed = held & ~(uint32_t)cs.prev;
    cs.prev = held & 0x1f;
#if FRENS_GFX_MENU
    // every frame: it keeps the sound output fed as well
    menuClicks(pressed & (CAROUSEL_UP | CAROUSEL_DOWN | CAROUSEL_LEFT | CAROUSEL_RIGHT), pressed & CAROUSEL_PLAY);
#endif

    if (cs.reel)
    {
        if (!held)
            return reelFrame(p);
        // Someone is at the board: the reel stops at the game in the middle,
        // which the scroll below settles on. The press does nothing else.
        cs.reel = 0;
        cs.count = 0;
        cs.dirty |= DIRTY_WINDOW | DIRTY_FOOTER;
        return -1;
    }

    const int secs = secsLeft(p.timeoutFrames);
    if (held)
        cs.count = 0;

    // held since its press: on to HOLD_FRAMES, then fast (a button held when
    // the carousel began has no press and does not count)
    const uint32_t dirs = held & (CAROUSEL_UP | CAROUSEL_DOWN | CAROUSEL_LEFT | CAROUSEL_RIGHT);
    if (pressed & dirs)
        cs.hold = 1;
    else if (!dirs)
        cs.hold = 0;
    const int holdFrames = compact() ? ROW_HOLD_FRAMES : HOLD_FRAMES;
    if (cs.hold && !(pressed & dirs) && cs.hold < holdFrames)
        cs.hold++;
    const int n = cs.n;
    uint32_t step = pressed; // the buttons that move the selection now
    if (cs.hold >= holdFrames && still())
    {
        // nothing scrolls: the selection runs on; the two pictures only change places
        if (compact())
        {
            step |= dirs & (CAROUSEL_UP | CAROUSEL_DOWN);
            cs.hold = (uint8_t)(holdFrames - FAST_FRAMES);
        }
    }
    else if (cs.hold >= holdFrames)
    {
        // the list runs on, the game in the middle selected; when the button
        // is let go the scroll below settles on it
        const int game = (slotH() + FAST_FRAMES - 1) / FAST_FRAMES; // pixels a frame
        int v = 0;
        if (dirs & CAROUSEL_DOWN)
            v += game;
        if (dirs & CAROUSEL_UP)
            v -= game;
        if (dirs & CAROUSEL_RIGHT)
            v += page() * game;
        if (dirs & CAROUSEL_LEFT)
            v -= page() * game;
        if (v)
        {
            const int len = listLen();
            cs.offset = (uint16_t)(((cs.offset + v) % len + len) % len);
            int r;
            cs.sel = slotAt(WIN_H / 2, &r);
            cs.dirty |= DIRTY_WINDOW;
            if (p.timeoutFrames > 0 && secsLeft(p.timeoutFrames) != secs)
                cs.dirty |= DIRTY_FOOTER;
            return -1;
        }
    }

    int sel = cs.sel;
    if (step & CAROUSEL_UP)
        sel--;
    if (step & CAROUSEL_DOWN)
        sel++;
    if (n > 2)
    {
        // a page: no further than the first or last game
        const int by = page();
        if (pressed & CAROUSEL_LEFT)
            sel = (sel == 0) ? n - 1 : (sel < by ? 0 : sel - by);
        if (pressed & CAROUSEL_RIGHT)
            sel = (sel == n - 1) ? 0 : (sel + by >= n ? n - 1 : sel + by);
    }
    sel = (sel + n) % n;
    if (sel != (int)cs.sel)
    {
        cs.sel = sel;
        cs.dirty |= DIRTY_WINDOW;
    }

    if (!still())
    {
        // scroll 8 pixels a frame (rows of text: 3) towards the selection, the short
        // way round, faster when it is more than a game away
        const int len = listLen(), target = offsetOf(cs.sel);
        if (cs.offset != target)
        {
            const int diff = ((target - cs.offset) % len + len) % len;
            const bool fwd = diff < len / 2;
            const int dist = fwd ? diff : len - diff;
            const int most = dist > slotH() ? (compact() ? 12 : 24) : (compact() ? 3 : 8);
            const int move = dist < most ? dist : most;
            cs.offset = (uint16_t)(fwd ? (cs.offset + move) % len : (cs.offset - move + len) % len);
            cs.dirty |= DIRTY_WINDOW;
        }
    }

    if ((pressed & CAROUSEL_PLAY) || (p.timeoutFrames > 0 && ++cs.count >= p.timeoutFrames))
    {
        cs.count = 0;
        return setAt(p, cs.sel);
    }
    if (p.timeoutFrames > 0 && secsLeft(p.timeoutFrames) != secs)
        cs.dirty |= DIRTY_FOOTER;
    return -1;
}

// --- Drawing ---------------------------------------------------------------------

static inline uint16_t pack(int r, int g, int b) // r, g and b 0-255
{
    return FRENS_RGB(r, g, b);
}

// A picture pixel of a game not selected: grey, a quarter darker
static inline uint16_t grey(uint16_t c)
{
#if HSTX
    const unsigned r = (c >> 10) & 31, g = (c >> 5) & 31, b = c & 31;
    const unsigned y = ((r * 77 + g * 150 + b * 29) * 3) >> 10;
    return (uint16_t)((y << 10) | (y << 5) | y);
#else
    const unsigned r = (c >> 8) & 15, g = (c >> 4) & 15, b = c & 15;
    const unsigned y = ((r * 77 + g * 150 + b * 29) * 3) >> 10;
    return (uint16_t)((y << 8) | (y << 4) | y);
#endif
}

#if FRENS_GFX_MENU

// --- Drawing with the graphical menu ---------------------------------------------

namespace C = MenuGfx::Canvas;
#define TEXT_X1 314
#define GFX_TEXT_X 150

// A run of window rows from one slot, or from none
struct Span
{
    int k; // index, -1: none
    int rows;
    int r0; // its first row in the slot
    const uint16_t *pic;
    const char *title, *sub;
    uint16_t start[TITLE_LINES + 1];
    uint8_t len[TITLE_LINES + 1];
    int lines;
    int textTop; // in the slot
    uint8_t subLen, subNext; // the version: its first line, and where the second starts (0: none)
    bool active, large;
};

// The title in twice the size when it takes three lines and no word is cut,
// else twice as high only
static void spanText(const CarouselPort &p, Span &s, int set)
{
    s.title = p.title ? p.title(set) : nullptr;
    s.sub = p.subtitle ? p.subtitle(set) : nullptr;
    if (s.sub && !s.sub[0])
        s.sub = nullptr;
    constexpr int W = TEXT_X1 - GFX_TEXT_X;
    s.lines = 0;
    if (s.title)
    {
        int n = MenuGfx::wrapText(s.title, W / 2, s.start, s.len, TITLE_LINES + 1);
        s.large = n <= TITLE_LINES;
        for (int i = 0; i < n && s.large; i++)
            s.large = MenuGfx::textWidth(s.title + s.start[i], s.len[i]) - 1 <= W / 2 &&
                      (i + 1 == n || s.title[s.start[i] + s.len[i]] == ' ');
        if (!s.large)
            n = MenuGfx::wrapText(s.title, W, s.start, s.len, TITLE_LINES);
        s.lines = n;
    }
    int h = s.lines ? s.lines * TITLE_PITCH - 2 : 0;
    if (s.sub)
    {
        uint16_t at[2];
        uint8_t len[2];
        const int n = MenuGfx::wrapText(s.sub, W, at, len, 2);
        s.subLen = len[0];
        s.subNext = n > 1 ? at[1] : 0;
        for (int i = s.subNext - 2; i > 0; i--) // rather after a comma: "Japan 4 Players, version 2"
            if (s.sub[i] == ',' && s.sub[i + 1] == ' ' && MenuGfx::textWidth(s.sub + i + 2) - 1 <= W)
            {
                s.subLen = i + 1;
                s.subNext = i + 2;
                break;
            }
        h += (h ? SUB_GAP : 0) + (n > 1 ? SUB_PITCH : 0) + 8;
    }
    s.textTop = PIC_Y + (CAROUSEL_PIC_H - h) / 2;
}

static int spansOf(const CarouselPort &p, Span *s)
{
    int k = 0;
    for (int wy = 0; wy < WIN_H; wy++)
    {
        int r = 0;
        const int slot = slotAt(wy, &r);
        if (k && s[k - 1].k == slot)
        {
            s[k - 1].rows++;
            continue;
        }
        Span &t = s[k++];
        memset(&t, 0, sizeof(t));
        t.k = slot;
        t.rows = 1;
        t.r0 = r;
        t.active = (slot == (int)cs.sel) && !blinkOff();
        if (slot >= 0)
        {
            const int set = setAt(p, slot);
            t.pic = p.picture ? p.picture(set) : nullptr;
            spanText(p, t, set);
        }
    }
    return k;
}

// Row r of a slot, on screen row y
static void slotRow(const Span &s, int r, int y)
{
    if (s.k < 0)
        return;
    const int top = y - r;
    if (s.pic)
    {
        const int w = s.pic[0], h = s.pic[1];
        const int x = PIC_X + (CAROUSEL_PIC_W - w) / 2, y0 = PIC_Y + (CAROUSEL_PIC_H - h) / 2, py = r - y0;
        if (s.active)
            C::box(x - 2, top + y0 - 2, x + w + 2, h + 4, 1, MenuGfx::ACCENT);
        if (py >= 0 && py < h && w <= CAROUSEL_PIC_W)
        {
            const uint16_t *src = s.pic + 2 + py * w;
            frens_pixel_t *d = MenuGfx::lineBuffer() + x;
            if (s.active)
                memcpy(d, src, w * sizeof(uint16_t));
            else
                for (int i = 0; i < w; i++)
                    d[i] = grey(src[i]);
        }
    }
    for (int i = 0; i < s.lines; i++)
        C::part(GFX_TEXT_X, top + s.textTop + i * TITLE_PITCH, TEXT_X1, s.title + s.start[i], s.len[i],
                s.active ? MenuGfx::TEXT : MenuGfx::SOFT, s.large ? C::Size::LARGE : C::Size::TALL);
    if (s.sub)
    {
        const MenuGfx::Ink ink = s.active ? MenuGfx::FOLDER : MenuGfx::SOFT;
        const int subY = top + s.textTop + (s.lines ? s.lines * TITLE_PITCH - 2 + SUB_GAP : 0);
        C::part(GFX_TEXT_X, subY, TEXT_X1, s.sub, s.subLen, ink);
        if (s.subNext)
            C::text(GFX_TEXT_X, subY + SUB_PITCH, TEXT_X1, s.sub + s.subNext, ink);
    }
}

// The window without the pictures: a game a row, the title and at the right its version. Nothing
// to keep, so also no spans: 17 of them would be too much for the stack.
static void rowsRender(const CarouselPort &p, int circle)
{
    constexpr int X0 = 3, X1 = SCR_W - 3, TITLE_X = X0 + 6, SUB_X1 = X1 - 6, GAP = 10;
    int shown = -1, titleX1 = SUB_X1;
    const char *title = nullptr, *sub = nullptr;
    for (int wy = 0; wy < WIN_H; wy++)
    {
        const int y = WIN_Y + wy;
        int r = 0;
        const int k = cs.n ? slotAt(wy, &r) : -1;
        C::line(y, MenuGfx::BG);
        if (k >= 0)
        {
            if (k != shown)
            {
                shown = k;
                const int set = setAt(p, k);
                title = p.title(set);
                sub = p.subtitle ? p.subtitle(set) : nullptr;
                // the title is the more important one: what is left is for the version
                titleX1 = SUB_X1;
                if (sub && sub[0])
                {
                    const int end = TITLE_X + MenuGfx::textWidth(title) + GAP, room = SUB_X1 - 60;
                    titleX1 = end < room ? end : room;
                }
            }
            const int top = y - r;
            const bool on = k == (int)cs.sel && !blinkOff();
            if (on)
                C::box(X0, top, X1, ROW_H, 2, MenuGfx::ACCENT);
            else if (r == 0 && k == 0 && !still())
                C::fill(X0, top, X1, 1, MenuGfx::LINE); // where the list begins again
            C::text(TITLE_X, top + 2, titleX1, title, on ? MenuGfx::ON_ACCENT : MenuGfx::TEXT);
            if (sub && sub[0])
                C::textRight(titleX1, top + 2, SUB_X1, sub, on ? MenuGfx::ON_ACCENT : MenuGfx::SOFT);
        }
        C::show(circle);
    }
}

void carouselRender(const CarouselPort &p)
{
    // The buttons as the connected controller names them: the footer again when that changes
    static char shownPlay, shownSelect;
    char play[2], back[2];
    getButtonLabels(play, back);
    const char *select = getSelectLabel();
    if (play[0] != shownPlay || select[0] != shownSelect)
    {
        shownPlay = play[0];
        shownSelect = select[0];
        cs.dirty |= DIRTY_FOOTER;
    }
    if (!cs.dirty && !revealWaiting && !revealAt)
        return;
    // An SPI LCD (FRENS_LCD) still sending the last frame: drawn next time, not torn while it
    // scrolls. Elsewhere always true.
    if (!display_frame_begin())
        return;
    {
        const ArcadeUi::Drawing drawing;
        if (drawing)
        {
            int circle = 0;
            if (revealWaiting)
            {
                revealWaiting = false;
                revealAt = time_us_32() | 1;
            }
            if (revealAt)
            {
                const uint32_t t = (time_us_32() - revealAt) / 1000;
                circle = t >= REVEAL_US / 1000 ? MenuGfx::CIRCLE_ALL
                                               : 1 + (int)(t * t * (MenuGfx::CIRCLE_ALL - 1) / ((REVEAL_US / 1000) * (REVEAL_US / 1000)));
                if (circle >= MenuGfx::CIRCLE_ALL)
                    circle = revealAt = 0;
                cs.dirty = DIRTY_ALL;
            }
            const uint8_t dirty = cs.dirty;
            cs.dirty = 0;
            char buf[20];
            if ((dirty & DIRTY_HEADER) || ((dirty & DIRTY_WINDOW) && cs.n > 1))
            {
                snprintf(buf, sizeof(buf), "%d / %d", (int)cs.sel + 1, (int)cs.n);
                ArcadeUi::header(p.header, buf, circle);
            }
            if ((dirty & DIRTY_WINDOW) && compact())
                rowsRender(p, circle);
            else if (dirty & DIRTY_WINDOW)
            {
                Span spans[4];
                const int nspans = cs.n ? spansOf(p, spans) : 0;
                int y = WIN_Y;
                for (const Span *s = spans; s < spans + nspans; s++)
                    for (int i = 0; i < s->rows; i++, y++)
                    {
                        C::line(y, MenuGfx::BG);
                        slotRow(*s, s->r0 + i, y);
                        C::show(circle);
                    }
                for (; y < FOOT_Y; y++)
                {
                    C::line(y, MenuGfx::BG);
                    C::show(circle);
                }
            }
            if (dirty & DIRTY_FOOTER)
            {
                const bool counts = !cs.reel && p.timeoutFrames > 0;
                if (counts)
                    snprintf(buf, sizeof(buf), "Starts in %d s", secsLeft(p.timeoutFrames));
                char keys[40];
                snprintf(keys, sizeof(keys), "%s Play  %s Settings", play, select);
                ArcadeUi::footer(keys, counts ? buf : nullptr, circle);
            }
        }
    }
    display_frame_end();
}

#else

// Row `gr` (0-7) of n characters at x, the background already black
static void textRow(uint16_t *dst, int x, const char *s, int n, int gr, uint16_t fg)
{
    for (int i = 0; i < n && x + 8 <= SCR_W; i++, x += 8)
    {
        char c = s[i];
        if (c < FONT_FIRST_ASCII || c >= FONT_FIRST_ASCII + FONT_N_CHARS)
            c = ' ';
        unsigned slice = (unsigned char)getcharslicefrom8x8font(c, gr);
        for (uint16_t *d = dst + x; slice; slice >>= 1, d++)
            if (slice & 1)
                *d = fg;
    }
}

// A run of window rows from one slot, or from none
struct Span
{
    int k; // index, -1: none
    int rows;
    int r0; // its first row in the slot
    const uint16_t *pic;
    const char *title, *sub;
    uint8_t start[TITLE_LINES], len[TITLE_LINES];
    int lines;
    int textTop; // in the slot
    bool active;
};

// The title as up to three lines of 20, broken at spaces
static int wrap(const char *s, uint8_t *start, uint8_t *len)
{
    const int n = (int)strlen(s);
    int lines = 0, i = 0;
    while (lines < TITLE_LINES)
    {
        while (i < n && s[i] == ' ')
            i++;
        if (i >= n)
            break;
        int end = i + TEXT_COLS;
        if (end >= n)
            end = n;
        else
        {
            int b = end;
            while (b > i && s[b] != ' ')
                b--;
            if (b > i)
                end = b; // else a word longer than the line: cut
        }
        int e = end;
        while (e > i && s[e - 1] == ' ')
            e--;
        start[lines] = (uint8_t)i;
        len[lines] = (uint8_t)(e - i);
        lines++;
        i = end;
    }
    return lines;
}

static void spanText(const CarouselPort &p, Span &s, int set)
{
    s.title = p.title ? p.title(set) : nullptr;
    s.sub = p.subtitle ? p.subtitle(set) : nullptr;
    if (s.sub && !s.sub[0])
        s.sub = nullptr;
    s.lines = s.title ? wrap(s.title, s.start, s.len) : 0;
    int h = s.lines ? s.lines * TITLE_PITCH - 2 : 0;
    if (s.sub)
        h += (h ? SUB_GAP : 0) + 8;
    s.textTop = PIC_Y + (CAROUSEL_PIC_H - h) / 2;
}

static int spansOf(const CarouselPort &p, Span *s)
{
    int k = 0;
    for (int wy = 0; wy < WIN_H; wy++)
    {
        int r = 0;
        const int slot = slotAt(wy, &r);
        if (k && s[k - 1].k == slot)
        {
            s[k - 1].rows++;
            continue;
        }
        Span &t = s[k++];
        t.k = slot;
        t.rows = 1;
        t.r0 = r;
        t.pic = nullptr;
        t.lines = 0;
        t.title = t.sub = nullptr;
        t.active = (slot == (int)cs.sel) && !blinkOff();
        if (slot >= 0)
        {
            const int set = setAt(p, slot);
            t.pic = p.picture ? p.picture(set) : nullptr;
            spanText(p, t, set);
        }
    }
    return k;
}

static void slotRow(uint16_t *dst, const Span &s, int r)
{
    memset(dst, 0, SCR_W * sizeof(uint16_t));
    if (s.k < 0)
        return;
    if (s.pic)
    {
        const int w = s.pic[0], h = s.pic[1];
        const int py = r - PIC_Y - (CAROUSEL_PIC_H - h) / 2;
        if (py >= 0 && py < h && w <= CAROUSEL_PIC_W)
        {
            const uint16_t *src = s.pic + 2 + py * w;
            uint16_t *d = dst + PIC_X + (CAROUSEL_PIC_W - w) / 2;
            if (s.active)
                memcpy(d, src, w * sizeof(uint16_t));
            else
                for (int x = 0; x < w; x++)
                    d[x] = grey(src[x]);
        }
    }
    const int ty = r - s.textTop;
    if (ty < 0)
        return;
    const int li = ty / TITLE_PITCH, gr = (ty % TITLE_PITCH) / 2;
    if (li < s.lines)
    {
        if (gr < 8)
            textRow(dst, TEXT_X, s.title + s.start[li], s.len[li],
                    gr, s.active ? pack(255, 255, 255) : pack(110, 110, 110));
        return;
    }
    if (s.sub)
    {
        const int sy = ty - (s.lines ? s.lines * TITLE_PITCH - 2 + SUB_GAP : 0);
        if (sy >= 0 && sy < 8)
        {
            // "(version)", cut to the 20 columns
            const uint16_t fg = s.active ? pack(200, 200, 200) : pack(90, 90, 90);
            int n = (int)strlen(s.sub);
            if (n > TEXT_COLS - 2)
                n = TEXT_COLS - 2;
            textRow(dst, TEXT_X, "(", 1, sy, fg);
            textRow(dst, TEXT_X + 8, s.sub, n, sy, fg);
            textRow(dst, TEXT_X + 8 + 8 * n, ")", 1, sy, fg);
        }
    }
}

// A band of 16 rows with one line of text in its middle
static void band(const CarouselPort &p, int y0, const char *left, const char *right, uint16_t fg)
{
    for (int y = y0; y < y0 + 16; y++)
    {
        uint16_t *dst = p.line(y);
        memset(dst, 0, SCR_W * sizeof(uint16_t));
        const int gr = y - y0 - 4;
        if (gr < 0 || gr >= 8)
            continue;
        if (left)
        {
            const int n = (int)strlen(left);
            textRow(dst, right ? 8 : (SCR_W - 8 * n) / 2, left, n, gr, fg);
        }
        if (right)
        {
            const int n = (int)strlen(right);
            textRow(dst, SCR_W - 8 - 8 * n, right, n, gr, fg);
        }
    }
}

void carouselRender(const CarouselPort &p)
{
    const uint8_t dirty = cs.dirty;
    if (!dirty)
        return;
    // An SPI LCD (FRENS_LCD) still sending the last frame: drawn next time, not torn while it
    // scrolls. Elsewhere always true.
    if (!display_frame_begin())
        return;
    cs.dirty = 0;

    if (dirty & DIRTY_HEADER)
        band(p, 0, p.header, nullptr, pack(255, 64, 64));

    if (dirty & DIRTY_WINDOW)
    {
        Span spans[4];
        const int nspans = cs.n ? spansOf(p, spans) : 0;
        int y = WIN_Y;
        for (const Span *s = spans; s < spans + nspans; s++)
            for (int i = 0; i < s->rows; i++, y++)
                slotRow(p.line(y), *s, s->r0 + i);
        for (; y < FOOT_Y; y++)
            memset(p.line(y), 0, SCR_W * sizeof(uint16_t));
    }

    if (dirty & DIRTY_FOOTER)
    {
        char buf[20];
        const char *right = nullptr;
        if (!cs.reel && p.timeoutFrames > 0)
        {
            // "Starts in 10 s"
            const int s = secsLeft(p.timeoutFrames);
            char *b = buf;
            for (const char *t = "Starts in "; *t;)
                *b++ = *t++;
            if (s >= 10)
                *b++ = (char)('0' + s / 10 % 10);
            *b++ = (char)('0' + s % 10);
            *b++ = ' ';
            *b++ = 's';
            *b = 0;
            right = buf;
        }
        band(p, FOOT_Y, "A or START plays", right ? right : "", pack(200, 200, 200));
    }
    display_frame_end();
}
#endif
