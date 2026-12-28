// The graphical rom browser and info screen: what to draw when, and finding the game that belongs
// to the selected file. The drawing itself is menu_gfx.cpp's, the list and the buttons menu.cpp's.
//
// The metadata pack names its files after the CRC of the rom, so the rom has to be read first.
// That starts when the selection has rested for a moment and goes a few KB per frame, so the
// buttons never wait for it. A CRC once found is kept in /Metadata/<system>/romcrc.dat.
//
// Memory: one block of about 13 KB while the browser is open (Frens::f_malloc). Box art needs no
// buffer: it goes from the card into the framebuffer, a piece per frame.
#ifndef MENU_BROWSER_H
#define MENU_BROWSER_H

#include "menu_gfx.h"

#if FRENS_GFX_MENU
#ifdef MENU_GFX_HOST
#include "browser_host.h"
#else
#include "RomLister.h"
#endif

namespace MenuBrowser
{
    // What menu.cpp knows and the browser shows; filled in every frame
    struct Look
    {
        const char *path;
        const char *display;
        char clock[8];
        char keys[64];
        char status[64];
        char version[30];
        bool wide; // the list over the full width; a game is then looked up for its info screen only
        bool music; // a WAV file is played from the card: look-ups leave it more time
    };

    // system: the name of the pack's folder. crcOffset: bytes the CRC leaves out at the start of a
    // rom. pack: there is a metadata pack on the card; without one no rom is read, and code (the
    // link to the pack, may be nullptr) is shown in place of the box art.
    void open(const char *system, int crcOffset, bool pack, const MenuGfx::Code *code = nullptr);
    void close();
    // Something else was on the screen: draw everything again in the next frame()
    void redraw();
    // After the splash screen: the browser opens as a growing circle over what is on the screen. No
    // file is read meanwhile. finish(): the whole browser at once, before something is drawn over it.
    void reveal();
    void finish();
    // The files on the card may have changed: look the selected game up again
    void forget(bool pack);
    // One frame of the browser. first and selected are indices in entries.
    void frame(const Frens::RomLister::RomEntry *entries, int count, int first, int selected, const Look &look);

    enum InfoKeys : uint8_t
    {
        INFO_UP = 1,
        INFO_DOWN = 2,
        INFO_PAGE_UP = 4,
        INFO_PAGE_DOWN = 8
    };
    // The info screen of the selected game: infoOpen(), then infoFrame() every frame. buttons: the
    // bottom line. How to scroll is added to it when there is more text than fits. redraw() ends it.
    void infoOpen();
    // The same for a game that is not in the list, of which the CRC is known (recent games)
    void infoOpen(const char *name, uint32_t crc, uint32_t size);
    void infoFrame(uint8_t keys, const char *buttons);
}

#endif // FRENS_GFX_MENU
#endif
