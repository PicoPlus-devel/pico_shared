// The graphical menu's drawing: RP2350 only, for applications that ask for it with
// set(FRENS_GFX_MENU 1) in their CMakeLists. Everything else keeps the text menu of menu.cpp.
//
// A screen is drawn line by line: each line is put together in one 320-pixel buffer and then
// copied into the framebuffer, so nothing flickers and no second framebuffer is needed. There are
// two ways to copy it (see Paint):
//
//   OPAQUE  the line replaces what was there
//   GLASS   the menu over a picture that stays in sight. glassArea() darkens a part of the
//           picture to a quarter, which leaves the high bits of every colour channel free; the
//           menu is written into those bits only. Drawing again, or somewhere else, therefore
//           never damages the picture, and it takes no memory at all.
//
// This file and menu_gfx.cpp use nothing of the board but the line address function, so that
// tools/menusim can draw the same screens on a PC.
#ifndef MENU_GFX_H
#define MENU_GFX_H

#include "frens_pixel.h"
#include <stddef.h>
#include <stdint.h>

#ifndef FRENS_GFX_MENU
#define FRENS_GFX_MENU 0
#endif

#if FRENS_GFX_MENU

namespace MenuGfx
{
    constexpr int WIDTH = 320;
    constexpr int HEIGHT = 240;

    // ---- colours --------------------------------------------------------------------------

    enum Ink : uint8_t
    {
        BG,        // the screen
        BAND,      // the bars at the top and the bottom
        BAND_TEXT, // text on them
        BAND_SOFT, // less important text on them
        PANEL,     // a box on the screen
        LINE,      // thin lines and frames
        TEXT,
        SOFT, // less important text
        ACCENT,    // the selection
        ON_ACCENT, // text on the selection
        FOLDER,
        STAR,
        WARN, // an error, or something that cannot be undone
        INKS
    };
    struct Theme
    {
        const char *name;
        frens_pixel_t ink[INKS];
    };
    constexpr int THEMES = 3; // dark, light, NES grey
    extern const Theme themes[THEMES];

    enum class Paint : uint8_t
    {
        OPAQUE,
        GLASS
    };

    // ---- set-up ---------------------------------------------------------------------------

    typedef frens_pixel_t *(*LineFn)(int y);
    // line() gives the address of framebuffer row y. marginX, marginY: pixels to leave blank at
    // the edges (the Overscan in menu setting).
    // The first begin() takes the memory for the line that is being drawn, WIDTH pixels, from
    // Frens::f_malloc(), or uses `mem` when the caller has it; end() gives it back, so a running
    // game does not pay for it. Between end() and the next begin() nothing can be drawn.
    void begin(LineFn line, int theme, int marginX, int marginY, frens_pixel_t *mem = nullptr);
    void end();
    bool isOpen(); // between begin() and end()
    frens_pixel_t *lineAt(int y);

    // The part of the picture that is darkened for GLASS from now on. What was darkened before
    // and is not any more loses the menu and gets its brightness back, with fewer shades (3 of
    // its 5 bits, 2 of 4 with PicoDVI) until the game draws it again. The same part again: nothing
    // happens.
    void glassArea(int x0, int y0, int x1, int y1);
    void glassOff(); // the whole picture is the game's again

    // The whole screen in the background colour
    void clear();
    frens_pixel_t ink(Ink i, Paint paint);
    // For the text screens of menu.cpp: a line of WIDTH pixels to draw in, and copying it to the
    // framebuffer row that starts at fb
    frens_pixel_t *lineBuffer();
    void putLine(frens_pixel_t *fb, Paint paint);

    // ---- text -----------------------------------------------------------------------------

    // The 8x8 font with the empty columns of every character left out
    int textWidth(const char *s, int n = -1);
    // Breaks text into lines of at most width pixels: where each starts and how long it is.
    // Returns the number of lines, at most max.
    int wrapText(const char *text, int width, uint16_t *start, uint8_t *len, int max);
    // Text of the metadata files, in place: XML's &amp; and the like, accented letters and
    // typographic quotes to what the font has.
    void cleanText(char *s);

    // ---- the rom browser ------------------------------------------------------------------

    enum class Icon : uint8_t
    {
        NONE,
        FOLDER,
        ROM,
        DISK,
        MUSIC
    };
    struct ListRow
    {
        const char *name;
        Icon icon;
    };
    struct Browser
    {
        const char *path;    // top left
        const char *clock;   // top right, "" without a clock
        const char *display; // "HDMI", "DVI" or "LCD"
        const char *keys;    // the bottom line: what the buttons do
        const char *status;  // under it, small print; not drawn with an overscan margin
        const char *version; // at its right
        int count;           // entries in the folder
        int first;           // the one in the top row
        int selected;
        int scroll;          // pixels the name of the selected entry has moved to the left
        void (*row)(void *context, int index, ListRow &out);
        void *context;
        int circle;          // draw only what is inside a circle of this radius around the splash screen's
                             // firework, with a glowing edge; 0: everything
    };
    constexpr int CIRCLE_ALL = 380; // from this radius on the circle holds the whole screen

    // A QR code, made with tools/mkqr.py: size x size modules, a row in (size + 7) / 8 bytes, the
    // left module in the highest bit, 1 = dark
    struct Code
    {
        uint8_t size;
        const uint8_t *bits;
    };
    constexpr int CODE_MAX = 41; // version 6: 2 pixels a module, with the white edge of 4 modules

    // The game on the right of the browser and on the info screen
    struct Game
    {
        enum State : uint8_t
        {
            EMPTY,   // nothing selected
            FOLDER,
            MUSIC,
            WAITING, // just selected
            READING, // the rom is being read for its CRC: progress
            PLAIN,   // no metadata
            KNOWN
        } state;
        int progress; // 0-100
        const char *title;
        const char *genre;
        const char *maker;
        const char *year;    // "1990"
        const char *released; // "9-1989"
        const char *players; // "1-2"
        int rating;          // 0-10, -1: none
        int sizeKB;
        int artWidth, artHeight; // 0: no picture. Its pixels are not drawn here, see artAt().
        const Code *code;    // drawn in place of the box art: where to get the metadata pack
    };

    enum Parts : uint8_t
    {
        HEADER = 1,
        LIST = 2,
        SELECTED = 4, // only the row of the selected entry
        CARD = 8,
        FOOTER = 16,
        ALL = HEADER | LIST | CARD | FOOTER
    };
    void browserWide(bool wide); // the list over the full width, without the game beside it
    int browserRows(); // entries on a page
    int browserNameWidth();
    void drawBrowser(const Browser &b, const Game &g, uint8_t parts);

    constexpr int ART_MAX_W = 120, ART_MAX_H = 160;
    // Where the box art goes: its pixels are written there from the card, without a buffer
    void artAt(const Game &g, bool infoScreen, int &x, int &y);

    // ---- the info screen ------------------------------------------------------------------

    struct Info
    {
        const char *text; // the description
        const uint16_t *lineStart;
        const uint8_t *lineLength;
        int lines;
        int top; // the first line in sight
        const char *keys;
    };
    int infoRows(); // lines of the description in sight
    int infoWidth();
    void drawInfo(const Info &i, const Game &g, uint8_t parts); // LIST: the description

    // ---- the settings ---------------------------------------------------------------------

    struct Setting
    {
        enum Kind : uint8_t
        {
            GROUP,  // a heading
            ACTION, // opens something; it can have a value too
            INFO,   // text and a value
            SWITCH, // on or off
            CHOICE, // one of several values
            SLIDER  // a level: position 0-100 and its value as text
        } kind;
        const char *label;
        const char *value;
        int position; // SWITCH: 0 or 1, SLIDER: 0-100
    };
    struct Settings
    {
        const char *title;
        const char *note; // at the right of the title
        const char *help; // what the selected setting does, at most 5 lines
        const char *keys; // what the buttons do; a line feed starts a second line
        int count, first; // rows, headings included; the one at the top
        int rows;         // on a page: settingsRows()
        int selected;     // -1: the buttons at the bottom
        int button;       // the one selected there: SAVE, CANCEL, DEFAULT; NO_BUTTONS: a list only
        bool changed;     // there is something to save
        bool warn;        // the selected row in red: the question is about that one
    };
    constexpr int NO_BUTTONS = -1;
    int settingsRows(const Settings &s); // rows on a page; a long help text takes some
    int settingsWidth();
    void settingsBox(int &x0, int &y0, int &x1, int &y1);
    // The first row to show, so that the selected one (and the heading above it) is in sight
    int scrollTo(int first, int selected, int rows, int count, bool heading);
    void drawSettings(const Settings &s, Paint paint); // all but the rows
    void drawSetting(const Settings &s, int index, const Setting &set, Paint paint); // when on the page

    // ---- the controller test --------------------------------------------------------------

    struct PadTest // in the box of the settings
    {
        const char *testing; // under the title: which controller this is
        const char *note;    // under the pad; nullptr: none
        bool eight;          // a NES pad, which has 8 buttons
        const char *face[4]; // the names of the bottom, left, right and top button
        uint16_t down;       // held now, from bit 0 as a SNES pad sends them: bottom, left, SELECT,
                             // START, up, down, left, right, right button, top button, L, R
        int hold;            // 0-100: how long the buttons to leave with are held
        struct Source
        {
            const char *name, *status, *extra; // extra: at the right, nullptr: none
            bool down;                         // one of its buttons is held
        } sources[5];
        int count, active; // active: the one shown, -1: none yet
        const char *keys;
    };
    void drawPadTest(const PadTest &t, Paint paint);

    // ---- USB drive mode, date and time: in the box of the settings too ----------------------

    struct UsbDrive
    {
        enum State : uint8_t
        {
            WAITING, // for a computer
            MOUNTED,
            ASLEEP // mounted, the computer sleeps
        } state;
        int step; // WAITING: the dots between card and computer move with it
        const char *status, *text;
        const char *note; // nullptr: none
        const char *keys;
    };
    void drawUsbDrive(const UsbDrive &u, Paint paint);

    struct DateTime
    {
        int value[5];     // day, month, year, hour, minute
        int field;        // the one selected
        const char *date; // in words
        const char *note; // nullptr: none
        const char *keys; // two lines
    };
    void drawDateTime(const DateTime &d, Paint paint);

    struct SystemInfo
    {
        const char *name, *version, *chip;
        const char *config, *board; // the board the program was built for
        const Code *repo;           // link to its page on GitHub; nullptr: none
        struct Memory
        {
            const char *name, *text;
            int permille; // in use; below 0: no bar
        } memory[4];
        const char *keys;
    };
    void drawSystemInfo(const SystemInfo &s, Paint paint);

    // ---- messages -------------------------------------------------------------------------

    struct Message
    {
        const char *title;    // large; nullptr: none
        const char *lines[8]; // each is broken into more lines when it has to
        int count;
        bool warn;
        const char *keys;  // nullptr: none
        const char *entry; // what is being typed, under the lines; nullptr: none
    };
    void messageBox(const Message &m, int &x0, int &y0, int &x1, int &y1);
    void drawMessage(const Message &m, Paint paint);

    // ---- writing a game into flash ----------------------------------------------------------
    struct Progress
    {
        const char *title;
        const char *name; // of the game, at most 3 lines
        uint32_t done, total; // bytes
        bool finished;
        const char *note = "Do not power off"; // the bottom line; nullptr: none
        bool count = false;    // done and total are a number of things, not bytes
        bool compact = false;  // drawn in rows 97 to 189 only, the name on at most 2 lines (flashstore.cpp)
    };
    // all: the whole screen. Otherwise the bar and the numbers only, title and name are not used.
    void drawProgress(const Progress &p, bool all);

    // ---- the splash screen ----------------------------------------------------------------

    struct Picture8 // a picture of at most 256 colours, in flash
    {
        int width, height;
        const frens_pixel_t *palette;
        const uint8_t *pixels;
    };
    // Moves a part of the picture, in flash as well: every frame is stored as the change from the
    // one before and drawn over it in the frame buffer, so it needs no memory. Made by
    // tools/mkpicture8.py --clip; the last frame's change leads back to the first.
    struct Clip
    {
        uint8_t x, y, width, height; // the part of the picture
        uint8_t frames, rate;        // rate: per second
        const uint8_t *data;
    };
    struct Credit
    {
        const char *what; // nullptr: another name for the one before
        const char *who;
    };
    struct Splash
    {
        const Picture8 *picture;
        const Clip *clip; // nullptr: the picture stands still
        const char *title;
        const char *subtitle;
        const Credit *credits;
        int creditCount;
        const char *link;
        const char *version;
        const Code *metadata; // link to the metadata pack, for the rom browser; nullptr: there is no pack, so no box art either
        const Code *repo;     // link to the page on GitHub, for System info; nullptr: none. At most 29 modules
    };
    // tick: frames since the start of the tune. The line under the title is drawn from the left, turns
    // up and explodes at SPLASH_BURST, the last chord. From SPLASH_FRAMES on only the title's colours move.
    constexpr int SPLASH_BURST = 216, SPLASH_FRAMES = SPLASH_BURST + 90;
    enum class SplashPart : uint8_t
    {
        PAGE,  // everything, the picture with the clip's first frame
        TEXT,  // the page without the picture
        MOVING // what moves beside the picture
    };
    void drawSplash(const Splash &s, int tick = SPLASH_FRAMES, SplashPart part = SplashPart::PAGE);

    // How far the clip is. Zeroed when the page is drawn
    struct ClipState
    {
        uint32_t frame;    // counted on, it does not go back to 0
        const uint8_t *at; // the change to the next one
    };
    // Draws the clip on the shown page, `us` after its start
    void drawClip(const Splash &s, ClipState &state, uint32_t us);

    // ---- a screen of the application's own ------------------------------------------------
    // For a list that is not the rom browser, such as pico-neogeo's carousel. Between begin() and
    // end(), for every row: line(), what crosses that row, show().
    namespace Canvas
    {
        enum class Size : uint8_t
        {
            NORMAL,
            TALL, // twice as high, 16 rows
            LARGE // twice as high and as wide
        };
        void line(int y, Ink back);
        void fill(int x0, int top, int x1, int h, Ink c);
        void box(int x0, int top, int x1, int h, int radius, Ink c); // rounded corners, radius 0-3
        void text(int x0, int top, int x1, const char *s, Ink c);    // ends in "..." when it is too long
        void textRight(int x0, int top, int x1, const char *s, Ink c);
        void textCentre(int x0, int top, int x1, const char *s, Ink c);
        void part(int x, int top, int x1, const char *s, int n, Ink c, Size size = Size::NORMAL); // n characters
        void stars(int x, int top, int rating); // 0-10, 59 pixels wide
        void scrollBar(int x, int top, int h, int first, int rows, int count);
        void code(int x, int top, const Code &code); // 2 * size + 16 wide and high
        void show(int circle = 0); // circle: see Browser::circle
    }
}

// The application's page, next to its splash() for the text menu. The version is filled in.
void splashPage(MenuGfx::Splash &page);

#endif // FRENS_GFX_MENU
#endif
