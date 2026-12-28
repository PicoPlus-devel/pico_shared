/*
 * arcade_ui.h - the screens of an arcade port outside its games, in the look of
 * the graphical menu (menu_gfx.h): text pages, a message, the splash screen.
 * For ports without a rom browser; RP2350 with FRENS_GFX_MENU only.
 *
 * Opt-in, as carousel.cpp: a port adds arcade_ui.cpp to its own sources. No
 * memory is kept: the line the drawing needs is taken for one call at a time.
 */
#ifndef ARCADE_UI_H
#define ARCADE_UI_H

#include "menu_gfx.h"

#if FRENS_GFX_MENU
namespace ArcadeUi
{
    // The drawing (MenuGfx::Canvas) opened in the menu's theme for as long as
    // this lives. False when it is open already or without memory for a line:
    // the screen then stays as it is.
    class Drawing
    {
        frens_pixel_t *px = nullptr;

    public:
        Drawing();
        ~Drawing();
        Drawing(const Drawing &) = delete;
        Drawing &operator=(const Drawing &) = delete;
        explicit operator bool() const { return px != nullptr; }
    };

    // The splash screen, unless the board was restarted by the program or
    // started by pico-bootLoader. True when it was shown and still stands.
    bool splash();

    // A page: the program's name at the top, a line of help at the bottom.
    void page(const char *name, const char *help = nullptr);
    // A line of text on it, row 3 (the first) to 25; col in 8 pixels, < 0:
    // centred. It takes the whole row; `right` goes to its right side.
    void text(int col, int row, const char *s, MenuGfx::Ink ink = MenuGfx::TEXT, const char *right = nullptr);
    // The two bars, for a screen that draws the rest itself; circle: see
    // MenuGfx::Canvas::show(). A Drawing is open.
    void header(const char *name, const char *right = nullptr, int circle = 0);
    void footer(const char *help, const char *right = nullptr, int circle = 0);

    // The bottom line of a page that stands: how the settings menu opens, with the name SELECT has
    // on the connected controller, then `more`. Called every frame: it draws only when that name
    // changed, or after page().
    void settingsLine(const char *more = "");

    // "Not started": the game and why. START continues; settingsLine() every frame, as on a page.
    void failed(const char *name, const char *title, const char *why);
}
#endif
#endif
