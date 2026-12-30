#include <stdio.h>
#include <string.h>
#include <memory>
#include "pico.h"
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#include "hardware/divider.h"
#include "pico/bootrom.h"
#include "tusb.h"
#include "FrensHelpers.h"
#include "FrensFonts.h"
#include "gamepad.h"
#include "gpio_gamepad.h"
#include "RomLister.h"
#include "recentgames.h"
#include "menu.h"
#include "nespad.h"
#include "wiipad.h"
#include "menu_settings.h"
#if LCD_ST7789 && FRENS_LCD_FB
#include "lcd_video_ext.h" // lcd_video_set_invert(); the RP2040 LCD has it in lcd_lines.h
#endif
#include "usb_msc.h"
#include "rtc.h"

#include "font_8x8.h"
#include "settings.h"
#include "ffwrappers.h"
#include "vumeter.h"
#include "DefaultSS.h"
#include <stdint.h>
#include "wavplayer.h"
#include "volumetune.h"
#if FRENS_GFX_MENU
#include "menu_browser.h"
#include "introtune.h"
#include "menuclick.h"
#endif
const int8_t *g_settings_visibility;
const uint8_t *g_available_screen_modes;

// FDS disk-swap hooks. Null in builds (or ROM contexts) where FDS is
// not active; the menu option is also kept hidden in those cases via
// g_settings_visibility[MOPT_FDS_DISK_SWAP].
static const MenuFdsHooks *s_fdsHooks = nullptr;
void menuSetFdsHooks(const MenuFdsHooks *hooks) { s_fdsHooks = hooks; }

// LEFT/RIGHT preview the disk choice without committing — A on the
// option commits (or triggers Reset). -1 means "not initialised yet,
// use the live current side". Set to "current side" each time the
// menu opens.
static int s_fdsPendingChoice = -1;

// Cassette-deck hooks, same contract as the FDS ones above. Null unless an emulator
// registers them; the option is hidden via g_settings_visibility[MOPT_CASSETTE] too.
static const MenuCassetteHooks *s_cassetteHooks = nullptr;
void menuSetCassetteHooks(const MenuCassetteHooks *hooks) { s_cassetteHooks = hooks; }

// Disk-drive hooks, same contract again. Null unless an emulator registers them.
static const MenuDiskHooks *s_diskHooks = nullptr;
void menuSetDiskHooks(const MenuDiskHooks *hooks) { s_diskHooks = hooks; }

// Palette list, same contract again. Null unless an emulator registers one.
static const MenuPaletteList *s_paletteList = nullptr;
void menuSetPaletteList(const MenuPaletteList *list) { s_paletteList = list; }

// The emulator's own settings (menu.h). In the settings menu they are the rows
// MOPT_COUNT + k, after the shared ones.
static const MenuEmulatorOption *s_emuOptions = nullptr;
static int s_emuOptionCount = 0;
#if FRENS_GFX_MENU
static uint32_t s_emuRestartRows = 0; // see menu.h
#endif
void menuSetEmulatorOptions(const MenuEmulatorOption *options, int count, uint32_t restartRows)
{
#if FRENS_GFX_MENU
    s_emuRestartRows = restartRows;
#else
    (void)restartRows;
#endif
    s_emuOptions = options;
    s_emuOptionCount = options ? std::min(count, MENU_MAX_EMULATOR_OPTIONS) : 0;
}

// Its value as shown: the choice's name, or OFF / ON for a two-way option without names
static const char *emuOptionValue(int k, int choice)
{
    const MenuEmulatorOption &o = s_emuOptions[k];
    if (choice < 0 || choice >= o.count)
        return "";
    if (o.choice_names)
        return o.choice_names[choice];
    return choice ? "ON" : "OFF";
}

// The choice in effect, which the settings menu starts from: get() does not
// change until SAVE hands the edited choice to set()
static int emuOptionInEffect(int k)
{
    const MenuEmulatorOption &o = s_emuOptions[k];
    return o.get ? o.get() : o.default_choice;
}

// Which drive the Disk row points at. Unlike the FDS and cassette choices this is a
// cursor rather than a pending value - LEFT/RIGHT moves it between DSK1..DSKn and A
// opens that drive's image list - so there is nothing to commit and nothing to reset.
static int s_diskDrive = 0;

// The tape modes, as the cassette hooks report and accept them.
enum { CAS_MODE_EMPTY = 0, CAS_MODE_PLAY = 1, CAS_MODE_REC_WAV = 2, CAS_MODE_REC_CAS = 3 };

// Widest list menuPickFromList() will show. Both media lists are built on the stack as
// arrays of borrowed name pointers, so this caps that array, not what the card may hold.
#define MENU_PICK_MAX_ITEMS 72

static int cassetteIsPlaying()
{
    return (s_cassetteHooks && s_cassetteHooks->get_mode &&
            s_cassetteHooks->get_mode() == CAS_MODE_PLAY);
}

// What the Cassette row shows as its value. The row is only a door to the list overlay,
// so this reports the live state of the deck rather than a choice waiting to be applied.
static const char *cassetteRowLabel(char *buf, size_t bufsize)
{
    int m = (s_cassetteHooks && s_cassetteHooks->get_mode) ? s_cassetteHooks->get_mode()
                                                           : CAS_MODE_EMPTY;
    if (m == CAS_MODE_REC_WAV || m == CAS_MODE_REC_CAS) return "Recording";
    if (m != CAS_MODE_PLAY) return "Empty";

    int sel = s_cassetteHooks->get_selected  ? s_cassetteHooks->get_selected()  : -1;
    int n   = s_cassetteHooks->get_num_tapes ? s_cassetteHooks->get_num_tapes() : 0;
    if (sel < 0 || sel >= n || !s_cassetteHooks->get_tape_name) return "Empty";

    // Drop the extension - the row has little width and the mode already says Play.
    snprintf(buf, bufsize, "%s", s_cassetteHooks->get_tape_name(sel));
    char *dot = strrchr(buf, '.');
    if (dot) *dot = 0;
    return buf;
}

#if !HSTX
#define CC(x) (((x >> 1) & 15) | (((x >> 6) & 15) << 4) | (((x >> 11) & 15) << 8))
const __UINT16_TYPE__ NesMenuPalette[64] = {
    CC(0x39ce), CC(0x1071), CC(0x0015), CC(0x2013), CC(0x440e), CC(0x5402), CC(0x5000), CC(0x3c20),
    CC(0x20a0), CC(0x0100), CC(0x0140), CC(0x00e2), CC(0x0ceb), CC(0x0000), CC(0x0000), CC(0x0000),
    CC(0x5ef7), CC(0x01dd), CC(0x10fd), CC(0x401e), CC(0x5c17), CC(0x700b), CC(0x6ca0), CC(0x6521),
    CC(0x45c0), CC(0x0240), CC(0x02a0), CC(0x0247), CC(0x0211), CC(0x0000), CC(0x0000), CC(0x0000),
    CC(0x7fff), CC(0x1eff), CC(0x2e5f), CC(0x223f), CC(0x79ff), CC(0x7dd6), CC(0x7dcc), CC(0x7e67),
    CC(0x7ae7), CC(0x4342), CC(0x2769), CC(0x2ff3), CC(0x03bb), CC(0x0000), CC(0x0000), CC(0x0000),
    CC(0x7fff), CC(0x579f), CC(0x635f), CC(0x6b3f), CC(0x7f1f), CC(0x7f1b), CC(0x7ef6), CC(0x7f75),
    CC(0x7f94), CC(0x73f4), CC(0x57d7), CC(0x5bf9), CC(0x4ffe), CC(0x0000), CC(0x0000), CC(0x0000)};

#else // TODO
#define CC(c) (((c & 0xf8) >> 3) | ((c & 0xf800) >> 6) | ((c & 0xf80000) >> 9))
const __UINT16_TYPE__ NesMenuPalette[64] = {
    CC(0x626262), CC(0x001C95), CC(0x1904AC), CC(0x42009D),
    CC(0x61006B), CC(0x6E0025), CC(0x650500), CC(0x491E00),
    CC(0x223700), CC(0x004900), CC(0x004F00), CC(0x004816),
    CC(0x00355E), CC(0x000000), CC(0x000000), CC(0x000000),

    CC(0xABABAB), CC(0x0C4EDB), CC(0x3D2EFF), CC(0x7115F3),
    CC(0x9B0BB9), CC(0xB01262), CC(0xA92704), CC(0x894600),
    CC(0x576600), CC(0x237F00), CC(0x008900), CC(0x008332),
    CC(0x006D90), CC(0x000000), CC(0x000000), CC(0x000000),

    CC(0xFFFFFF), CC(0x57A5FF), CC(0x8287FF), CC(0xB46DFF),
    CC(0xDF60FF), CC(0xF863C6), CC(0xF8746D), CC(0xDE9020),
    CC(0xB3AE00), CC(0x81C800), CC(0x56D522), CC(0x3DD36F),
    CC(0x3EC1C8), CC(0x4E4E4E), CC(0x000000), CC(0x000000),

    CC(0xFFFFFF), CC(0xBEE0FF), CC(0xCDD4FF), CC(0xE0CAFF),
    CC(0xF1C4FF), CC(0xFCC4EF), CC(0xFDCACE), CC(0xF5D4AF),
    CC(0xE6DF9C), CC(0xD3E99A), CC(0xC2EFA8), CC(0xB7EFC4),
    CC(0xB6EAE5), CC(0xB8B8B8), CC(0x000000), CC(0x000000)};
#endif
// Define the artwork directory and file formats
#define ARTWORKFILE "/metadata/%s/images/%d/%c/%s" FRENS_ASSET_EXT
#define METADDATAFILE "/metadata/%s/descr/%c/%s.txt"

int NesMenuPaletteItems = sizeof(NesMenuPalette) / sizeof(NesMenuPalette[0]);
const static char *connectedGamePadName[2];
const static char *connectedGamePadShortName[2];


#define SCREENBUFCELLS (SCREEN_ROWS * SCREEN_COLS)
charCell *screenBuffer;

// Logical grid (see menu.h) and where it sits in the physical 40x30 one. The rows or
// columns outside it are drawn in s_marginColor, the color of the last ClearScreen(),
// so the border always matches the background of the screen on display.
int8_t menuScreenCols = MAX_SCREEN_COLS;
int8_t menuScreenRows = MAX_SCREEN_ROWS;
static int8_t s_rowOffset = 0;
static int8_t s_colOffset = 0;
static int8_t s_marginColor = CBLACK;
#if FRENS_GFX_MENU
// A screen of the graphical menu (menu_gfx.h) is shown, so the character grid is not drawn. Every
// text screen starts with ClearScreen(), which takes the screen back.
static bool s_gfxShown = false;
// What is on the screen now is not of the graphical menu, or not to be seen behind a box
static bool s_gfxClear = true;
// The settings and save states of a running game: its picture stays in sight behind them, also
// behind the text screens
static bool s_overGame = false;
#endif

void menuApplyOverscan(int mode)
{
    s_rowOffset = (mode >= 1) ? 1 : 0;
    s_colOffset = (mode >= 2) ? 1 : 0;
    menuScreenRows = MAX_SCREEN_ROWS - 2 * s_rowOffset;
    menuScreenCols = MAX_SCREEN_COLS - 2 * s_colOffset;
}

#if FRENS_GFX_MENU
static inline MenuGfx::Paint gfxPaint()
{
    return s_overGame ? MenuGfx::Paint::GLASS : MenuGfx::Paint::OPAQUE;
}

// Where and in which colors the graphical menu draws. Again after the overscan setting or the
// theme has changed. The theme takes the place of the two menu colors: those go to their default,
// by which gridInks() knows what is text and what is background.
static void gfxLayout(int theme)
{
    if (!Frens::Video::fbActive())
        return;
    settings.fgcolor = DEFAULT_FGCOLOR;
    settings.bgcolor = DEFAULT_BGCOLOR;
    MenuGfx::begin([](int y) { return Frens::Video::fbLine(y); }, theme, s_colOffset * FONT_CHAR_WIDTH,
                   s_rowOffset * FONT_CHAR_HEIGHT);
}

// Makes the screen ready for a box of the graphical menu, which leaves the rest as it is: the
// game, the rom browser or the plain background.
static void gfxBox(int x0, int y0, int x1, int y1)
{
    if (s_overGame)
        MenuGfx::glassArea(x0, y0, x1, y1);
    else if (s_gfxClear)
        MenuGfx::clear();
    s_gfxClear = false;
    s_gfxShown = true;
}

static void gfxMessage(const MenuGfx::Message &m)
{
    int x0, y0, x1, y1;
    gfxLayout(settings.lcd.menuTheme);
    MenuGfx::messageBox(m, x0, y0, x1, y1);
    gfxBox(x0, y0, x1, y1);
    MenuGfx::drawMessage(m, gfxPaint());
}

// The panel of the settings, the save states and the recent games, all but its rows
static void gfxPanel(const MenuGfx::Settings &panel)
{
    int x0, y0, x1, y1;
    MenuGfx::settingsBox(x0, y0, x1, y1);
    gfxBox(x0, y0, x1, y1);
    MenuGfx::drawSettings(panel, gfxPaint());
}

// The settings and the save states of a running game: before and after
static void gfxOverGame()
{
    gfxLayout(settings.lcd.menuTheme);
    s_overGame = s_gfxShown = Frens::Video::fbActive();
}
static void gfxBackToGame()
{
    MenuGfx::glassOff();
    s_overGame = false;
    s_gfxShown = s_gfxClear = true;
}

// The colors of the text screens: their text and background follow the theme, black screens and
// boxes with a color of their own stay as they are.
static void gridInks(int f, int b, WORD &fg, WORD &bg)
{
    auto ink = [](MenuGfx::Ink i) { return MenuGfx::ink(i, gfxPaint()); };
    if (b == DEFAULT_BGCOLOR)
    {
        bg = ink(MenuGfx::BG);
        fg = f == CRED ? ink(MenuGfx::WARN) : f == CBLUE ? ink(MenuGfx::STAR) : f == DEFAULT_FGCOLOR || f == CWHITE ? ink(MenuGfx::TEXT) : fg;
    }
    else if (b == DEFAULT_FGCOLOR && f != b)
    {
        bg = ink(MenuGfx::ACCENT);
        fg = ink(MenuGfx::ON_ACCENT);
    }
}
#endif

static char *selectedRomOrFolder;
static bool errorInSavingRom = false;
static char *globalErrorMessage;
// Path picked in the recently played list, owned by menu() (heap, not stack -
// this is FF_MAX_LFN + 1 bytes). Shared with showSettingsMenu, which can open
// the same list. nullptr disables the feature rather than crashing.
static char *recentLaunchPath = nullptr;
// Set by startRom when the rom is already in flash and verified, so menu() can
// return to the emulator instead of rebooting. Only ever true when
// START_FLASHED_ROM_WITHOUT_REBOOT is enabled.
static bool skipRebootAfterMenu = false;

// static bool artworkEnabled = false;
static uint8_t crcOffset = 0; // Default offset for CRC calculation
#define LONG_PRESS_TRESHOLD (500)
#define REPEAT_DELAY (40)

static char buttonLabel1[2]; // e.g., "A", "B", "X", "O"
static char buttonLabel2[2]; // e.g., "A", "B", "
static char line[41];
static char valueBuf[16]; // separate buffer for numeric values
static bool exitMenu = false;
static bool settingsActive = false;
static WORD *WorkLineRom = nullptr;

#if PICO_RP2350
// Track current WAV playback path and state while in the menu
#if FRENS_WAV_IN_PSRAM
// Allocated while a WAV plays, as the WAV player's own state is (see wavplayer.cpp).
static char *lastWavPath = nullptr;
static void setLastWavPath(const char *path)
{
    Frens::f_free(lastWavPath);
    lastWavPath = nullptr;
    if (path)
    {
        const size_t size = strlen(path) + 1;
        lastWavPath = (char *)Frens::f_malloc(size); // panics if there is no room
        memcpy(lastWavPath, path, size);
    }
}
static bool isLastWavPath(const char *path) { return lastWavPath && strcmp(path, lastWavPath) == 0; }
#else
static char lastWavPath[FF_MAX_LFN] = {0};
static inline void setLastWavPath(const char *path)
{
    if (path)
    {
        strncpy(lastWavPath, path, FF_MAX_LFN - 1);
        lastWavPath[FF_MAX_LFN - 1] = '\0';
    }
    else
        lastWavPath[0] = '\0';
}
static inline bool isLastWavPath(const char *path) { return strcmp(path, lastWavPath) == 0; }
#endif
#endif

#if !HSTX
// static BYTE *WorkLineRom8 = nullptr;

void RomSelect_SetLineBuffer(WORD *p, WORD size)
{
    WorkLineRom = p;
}
#endif

static constexpr int LEFT = 1 << 6;
static constexpr int RIGHT = 1 << 7;
static constexpr int UP = 1 << 4;
static constexpr int DOWN = 1 << 5;
static constexpr int SELECT = 1 << 2;
static constexpr int START = 1 << 3;
static constexpr int A = 1 << 0;
static constexpr int B = 1 << 1;
static constexpr int X = 1 << 8;
static constexpr int Y = 1 << 9;

// Menu bits for one GPIO port. A NES pad shifts out its buttons in menu order
// already (bit0=A, bit1=B, bit2=Select, ...), so that word is used as-is, the
// way this port has always worked. A SNES pad puts B and Y where a NES pad has
// A and B, and its A and X two bytes further up, so its four face buttons are
// named rather than taken positionally: A chooses and B goes back, matching USB
// and Wii Classic pads instead of moving "choose" onto B.
//
// Only a SNES pad ever drives bits 8-11, so a pad that has not proven itself one
// keeps the NES order - correct for a NES pad (which announces itself every
// frame through its ID nibble) and for a SNES->NES adapter cable, which reports
// NES buttons in NES order. A real SNES pad settles it on the first A press.
static inline int nespadMenuBits(uint16_t ext, uint8_t type)
{
    if (type != NESPAD_TYPE_SNES)
    {
        return (int)(ext & 0xFF);
    }
    int v = ext & (SELECT | START | UP | DOWN | LEFT | RIGHT); // same bits on both pads
    if (ext & (1u << 8)) v |= A;
    if (ext & (1u << 0)) v |= B;
    if (ext & (1u << 9)) v |= X; // "button 3": opens the recently played list
    if (ext & (1u << 1)) v |= Y;
    return v;
}

void resetColors(int prevfgColor, int prevbgColor)
{
    for (auto i = 0; i < SCREENBUFCELLS; i++)
    {
        if (screenBuffer[i].fgcolor == prevfgColor)
        {
            screenBuffer[i].fgcolor = settings.fgcolor;
        }
        if (screenBuffer[i].bgcolor == prevbgColor)
        {
            screenBuffer[i].bgcolor = settings.bgcolor;
        }
    }
}

void getButtonLabels(char *buttonLabel1, char *buttonLabel2)
{
    const char *pad = io::getCurrentGamePadState(0).GamePadName;
    if (!pad)
        pad = ""; // a controller on the board's own ports, or none
    if (strcmp(pad, "Dual Shock 4") == 0 || strcmp(pad, "Dual Sense") == 0 || strcmp(pad, "PSClassic") == 0)
    {
        strcpy(buttonLabel1, "O");
        strcpy(buttonLabel2, "X");
    }
    else if (strcmp(pad, "XInput") == 0 || strncmp(pad, "Xbox", 4) == 0 || strncmp(pad, "Genesis", 7) == 0 || strcmp(pad, "MDArcade") == 0)
    {
        strcpy(buttonLabel1, "B");
        strcpy(buttonLabel2, "A");
    }
    else if (strcmp(pad, "Keyboard") == 0)
    {
        strcpy(buttonLabel1, "X");
        strcpy(buttonLabel2, "Z");
    }
    else
    {
        strcpy(buttonLabel1, "A");
        strcpy(buttonLabel2, "B");
    }
}

#if FRENS_GFX_MENU
// SELECT, as the pads without one call the button that does the same
const char *getSelectLabel()
{
    const char *pad = io::getCurrentGamePadState(0).GamePadName;
    return pad && (!strcmp(pad, "Genesis Mini 2") || !strcmp(pad, "MDArcade")) ? "MODE"
           : pad && !strncmp(pad, "Genesis", 7)                                ? "C"
                                                                               : "SELECT";
}
#endif

static FrensSettings::emulators s_artworkCheckedFor = FrensSettings::emulators::MULTI;
static bool isArtWorkEnabled()
{
    char PATH[FF_MAX_LFN];
    FILINFO fi;
    static bool artworkEnabled = false;
    FrensSettings::emulators currentEmulatorType = FrensSettings::getEmulatorType();
    if (s_artworkCheckedFor == currentEmulatorType)
    {
        return artworkEnabled;
    }

    PATH[0] = 0;
    const char *emulator = FrensSettings::getEmulatorTypeString();

    switch (currentEmulatorType)
    {
    case FrensSettings::emulators::NES:

        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160/D/D0E96F6B.444", emulator);
        break;
    case FrensSettings::emulators::SMS:
        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160/6/6A5A1E39.444", emulator);
        break;
    case FrensSettings::emulators::GENESIS:
        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160/5/56976261.444", emulator);
        break;
    case FrensSettings::emulators::GAMEBOY:
        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160/0/00A9001E.444", emulator);
        break;
    case FrensSettings::emulators::PCE:
        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160/5/599EAD9B.444", emulator);
        break;
    case FrensSettings::emulators::O2EM:
        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160/0/084EE035.444", emulator);
        break;
     case FrensSettings::emulators::SNES:
        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160/0/00FAD8FD.444", emulator);
        break;
    case FrensSettings::emulators::TI99:
        // The other emulators probe for one known title's artwork file. There is no
        // published TI-99/4A metadata pack to pick a CRC from yet, so probe the image
        // directory itself - present only when a pack has been installed.
        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160", emulator);
        break;
    case FrensSettings::emulators::NGP:
        // As for the TI-99/4A: the image directory itself, present only with a pack installed.
        snprintf(PATH, sizeof(PATH), "/Metadata/%s/Images/160", emulator);
        break;
    default:
        return false;
    }
    s_artworkCheckedFor = FrensSettings::getEmulatorType();
    if (PATH[0])
    {
        printf("Checking for artwork at: %s\n", PATH);
        FRESULT res = f_stat(PATH, &fi);
        artworkEnabled = (res == FR_OK);
        // printf("Artwork %s for %s\n", exists ? "enabled" : "not found", emulator);
    }
    return artworkEnabled;
}

#if FRENS_GFX_MENU
static void gfxPumpClicks();
static void gfxClick(int buttons);
#endif
int Menu_LoadFrame()
{
    //Frens::waitForVSync();
    Frens::PaceFrames60fps(false, true, true);
#if NES_PIN_CLK != -1
    nespad_read_start();
#endif

    auto count = Frens::Video::frameCount();
    Frens::pollHeadPhoneJack();
    auto onOff = hw_divider_s32_quotient_inlined(count, 60) & 1;
    Frens::blinkLed(onOff);
#if NES_PIN_CLK != -1
    nespad_read_finish(); // Sets global nespad_state var
#endif
    tuh_task();
#if !HSTX && 0
    if (Frens::isFrameBufferUsed())
    {
        Frens::markFrameReadyForReendering(true);
    }
#endif
    // https://github.com/fhoedemakers/pico-genesisPlus/issues/10
    // Initialize the Wii Pad here if delayed start is enabled, after the DAC has been initialized.
#if WIIPAD_DELAYED_START and WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
    // check only every 60 frames.
    if (!wiipad_is_connected() && onOff)
    {
        wiipad_begin();
    }
#endif
    // play audio stream if active and not paused
    if (wavplayer::isPlaying())
        wavplayer::pump(Frens::soundFrameSamples(wavplayer::sample_rate() / 60,
                                                 settings.flags.useExtAudio || Frens::isHeadPhoneJackConnected()));
    volumetune::pump(); // the Volume tune, while the settings menu has Volume selected
#if FRENS_GFX_MENU
    gfxPumpClicks();
#endif
    return count;
}

bool resetScreenSaver = false;
void RomSelect_PadState(DWORD *pdwPad1, bool ignorepushed = false)
{
    static uint32_t longpressTreshold = 0;
    static uint32_t previousTime = Frens::time_ms();
    uint32_t currentTime = Frens::time_ms();
    uint32_t delta;
    int prevBgColor = settings.bgcolor;
    int prevFgColor = settings.fgcolor;
    static DWORD prevButtons{};
    auto &gp = io::getCurrentGamePadState(0);
    auto &gp2 = io::getCurrentGamePadState(1);
    uint32_t combinedButtons = gp.buttons | gp2.buttons | io::readGpioGamePad();
    connectedGamePadName[0] = gp.GamePadName;
    connectedGamePadName[1] = gp2.GamePadName;
    connectedGamePadShortName[0] = gp.GamePadShortName;
    connectedGamePadShortName[1] = gp2.GamePadShortName;

    int v = (combinedButtons & io::GamePadState::Button::LEFT ? LEFT : 0) |
            (combinedButtons & io::GamePadState::Button::RIGHT ? RIGHT : 0) |
            (combinedButtons & io::GamePadState::Button::UP ? UP : 0) |
            (combinedButtons & io::GamePadState::Button::DOWN ? DOWN : 0) |
            (combinedButtons & io::GamePadState::Button::A ? A : 0) |
            (combinedButtons & io::GamePadState::Button::B ? B : 0) |
            (combinedButtons & io::GamePadState::Button::SELECT ? SELECT : 0) |
            (combinedButtons & io::GamePadState::Button::START ? START : 0) |
            // Genesis pads report their C button as Button::C, not Button::X.
            // Both are "button 3" as far as the menu is concerned (X on SNES,
            // Y on XInput, Triangle on PlayStation, C on Genesis), so either
            // one opens the recently played list. On the original 3-button
            // Genesis Mini pad C doubles as SELECT (hid_app.cpp), and the
            // browser tests SELECT first, so there it still opens the settings
            // menu - unchanged, and never both at once.
            (combinedButtons & (io::GamePadState::Button::X | io::GamePadState::Button::C) ? X : 0) |
            (combinedButtons & io::GamePadState::Button::Y ? Y : 0) |
            0;

    // A USB keyboard: Enter selects (A: opens a folder, starts a game, chooses an option)
    // and Esc goes back (B), whatever abSwapped makes of its Z and X. Here rather than in
    // hid_app.cpp's keyboard pad, so the two keys press no buttons in a game.
    const io::KeyboardState &kb = io::getCurrentKeyboardState();
    if (kb.connected)
    {
        for (int k = 0; k < 6; k++)
        {
            if (kb.keycode[k] == HID_KEY_ENTER || kb.keycode[k] == HID_KEY_KEYPAD_ENTER)
                v |= A;
            else if (kb.keycode[k] == HID_KEY_ESCAPE)
                v |= B;
        }
    }

#if NES_PIN_CLK != -1
    v |= nespadMenuBits(nespad_states_ext[0], nespad_padtype[0]);
#endif
#if NES_PIN_CLK_1 != -1
    v |= nespadMenuBits(nespad_states_ext[1], nespad_padtype[1]);
#endif
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
    v |= wiipad_read();
#endif
    delta = currentTime - previousTime;
    previousTime = currentTime;
    if (v & (UP | DOWN | LEFT | RIGHT))
    {
        longpressTreshold += delta;
    }
    else
    {
        longpressTreshold = 0;
    }

    *pdwPad1 = 0;

    unsigned long pushed;
    auto p1 = v;
    if (ignorepushed == false)
    {
        pushed = v & ~prevButtons;
    }
    else
    {
        pushed = v;
    }
    // SELECT no longer changes colors directly; it opens the options menu in the main loop.
    if ( p1 & SELECT )
    {
#if FRENS_HDMI // SELECT + A puts the HDMI output in DVI mode; nothing to switch on an LCD
       //printf("SELECT pressed, opening options menu\n");
       if (pushed & A){
           
            v = p1 =pushed = 0; // Clear all inputs to prevent accidental menu navigation after resetting to DVI mode           
            if (!settings.flags.useDVIModeForHDMI) {
                 printf("SELECT + A detected, defaulting to DVI\n");
                settings.flags.useDVIModeForHDMI = 1; // Force DVI 
                FrensSettings::savesettings();
                exitMenu = true; // Signal to exit menu after saving settings
            }
        
           
       }
#endif
    }
    if (pushed || longpressTreshold > LONG_PRESS_TRESHOLD)
    {
        if (!pushed)
        {
            if (longpressTreshold > LONG_PRESS_TRESHOLD)
            {
                longpressTreshold = LONG_PRESS_TRESHOLD - REPEAT_DELAY;
            }
        }
        *pdwPad1 = v;
        if (v != 0)
        {
            resetScreenSaver = true;
        }
#if FRENS_GFX_MENU
        // A caller that ignores `pushed` gets a held button every frame: one click for that
        if (const int fresh = v & ~prevButtons; fresh || (v && !pushed))
            gfxClick(fresh ? fresh : v);
#endif
    }
    prevButtons = p1;
}
void RomSelect_DrawLine(int line, int selectedRow, int pixelsToSkip = 0)
{
    WORD fgcolor, bgcolor;

    // The text keeps to the same columns next to an image as below it. The image can end inside
    // a column: that cell is drawn from there on.
    pixelsToSkip %= SCREENWIDTH;
    auto pixelRow = WorkLineRom + pixelsToSkip;
    int firstBit = pixelsToSkip % FONT_CHAR_WIDTH;
#if FRENS_GFX_MENU
    const bool themed = Frens::Video::fbActive();
    WORD marginColor = NesMenuPalette[s_marginColor];
    if (themed)
        gridInks(s_marginColor, s_marginColor, fgcolor, marginColor);
#else
    const WORD marginColor = NesMenuPalette[s_marginColor];
#endif
    // Row of the logical grid; out of range on the blank overscan rows.
    int row = line / FONT_CHAR_HEIGHT - s_rowOffset;
    bool rowInGrid = row >= 0 && row < SCREEN_ROWS;

    // calculate first char column index from pixelstoskip
    auto firstCharColumnIndex = pixelsToSkip / FONT_CHAR_WIDTH;
    for (auto i = firstCharColumnIndex; i < MAX_SCREEN_COLS; ++i, firstBit = 0)
    {
        int col = i - s_colOffset;
        if (!rowInGrid || col < 0 || col >= SCREEN_COLS)
        {
            for (auto bit = firstBit; bit < 8; bit++)
            {
                *pixelRow++ = marginColor;
            }
            continue;
        }
        int charIndex = row * SCREEN_COLS + col;
        uint c = screenBuffer[charIndex].charvalue;
        if (row == selectedRow)
        {

            fgcolor = settingsActive ? NesMenuPalette[CWHITE] : NesMenuPalette[settings.bgcolor];
            bgcolor = settingsActive ? NesMenuPalette[CBLACK] : NesMenuPalette[settings.fgcolor];
        }
        else
        {

            fgcolor = NesMenuPalette[screenBuffer[charIndex].fgcolor];
            bgcolor = NesMenuPalette[screenBuffer[charIndex].bgcolor];
        }
#if FRENS_GFX_MENU
        if (themed && row == selectedRow)
            gridInks(DEFAULT_BGCOLOR, DEFAULT_FGCOLOR, fgcolor, bgcolor);
        else if (themed)
            gridInks(screenBuffer[charIndex].fgcolor, screenBuffer[charIndex].bgcolor, fgcolor, bgcolor);
#endif

        int rowInChar = line % FONT_CHAR_HEIGHT;
        char fontSlice = getcharslicefrom8x8font(c, rowInChar); // font_8x8[(c - FONT_FIRST_ASCII) + (rowInChar)*FONT_N_CHARS];
        fontSlice >>= firstBit;
        for (auto bit = firstBit; bit < 8; bit++)
        {
            if (fontSlice & 1)
            {
                *pixelRow = fgcolor;
            }
            else
            {
                *pixelRow = bgcolor;
            }
            fontSlice >>= 1;
            pixelRow++;
        }
    }
    return;
}

/// @brief Renders a single 320-pixel scanline into the active video line buffer.
///        Optionally blends (actually overwrites) an image row before drawing text.
///        Text glyphs are only drawn when not in screensaver (image moving) mode.
/// @param scanline Absolute scanline index (0..SCREENHEIGHT-1).
/// @param selectedRow Menu row index that is currently selected (for inverted colors); pass -1 for no selection.
/// @param w Image width in pixels (0 disables image drawing). Must be 1..SCREENWIDTH if imagebuffer != nullptr.
/// @param h Image height in pixels. Must be 1..SCREENHEIGHT if imagebuffer != nullptr.
/// @param imagebuffer Pointer to packed 16-bit pixel data (layout: row-major, RGB444/555 depending on build).
/// @param imagex Horizontal start position (column) where the image is placed (0-based).
/// @param imagey Vertical start position (scanline) where the top of the image is placed.
///               When imagex or imagey are non‑zero the function treats this as screensaver mode and
///               suppresses menu text drawing for lines overlapped or reserved by the image.
/// Algorithm:
///   1 Acquire destination line buffer (framebuffer or DVI line buffer).
///   2 If an image is active:
///        - Clear the line (only when image is moving: imagex || imagey) to prevent artifacts.
///        - If current scanline is within image vertical bounds, memcpy the corresponding image row.
///        - Reserve horizontal offset (offset = w) so text starts after image when image at top area (<120px).
///   3 If not in screensaver mode (imagex==0 && imagey==0) draw text glyphs via RomSelect_DrawLine(),
///        passing offset so text can start after embedded image when used for metadata screens.
///   4 Submit the populated line buffer back to the video subsystem when not using full framebuffer.
/// Notes:
///   - Safety checks ensure w/h are within screen bounds before treating imagebuffer as valid.
///   - Color mapping differs when useFrameBuffer is true (raw palette indices) versus false (lookup table).
///   - Clearing only moving-image lines reduces flicker on first static metadata image display.
///   - offset logic prevents garbled text when small images (<120px high) occupy left side.
/// Performance:
///   - memcpy used for image row copy (w * sizeof(uint16_t) bytes).
///   - Glyph rendering loops over SCREEN_COLS (character cells) * 8 pixels horizontally.
/// Edge cases:
///   - Invalid image dimensions: image ignored; only text drawn.
///   - scanline outside imagey..imagey+h: only text (unless reserved offset for early lines).
void drawline(int scanline, int selectedRow, int w = 0, int h = 0, uint16_t *imagebuffer = nullptr, int imagex = 0, int imagey = 0)
{
    Frens::Video::Line ln;
    Frens::Video::lineBegin(ln, scanline);
    WorkLineRom = ln.px;

#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
    {
        s_gfxClear = true;
        if (!imagebuffer && !imagex && !imagey)
        {
            if (s_overGame)
                MenuGfx::glassArea(0, 0, MenuGfx::WIDTH, MenuGfx::HEIGHT);
            WorkLineRom = MenuGfx::lineBuffer();
            RomSelect_DrawLine(scanline, selectedRow);
            MenuGfx::putLine(ln.px, gfxPaint());
            Frens::Video::lineEnd(ln, scanline);
            return;
        }
    }
#endif
    auto offset = 0;
    bool validImage = (imagebuffer != nullptr) && (w > 0 && w <= SCREENWIDTH && h > 0 && h <= SCREENHEIGHT);
    if (validImage)
    {
        bool moving = imagex || imagey;
        // A still image (metadata screen) moves in with the text when the overscan
        // setting leaves the screen edges blank. The screensaver uses the whole screen.
        int ix = moving ? imagex : s_colOffset * FONT_CHAR_WIDTH;
        int iy = moving ? imagey : s_rowOffset * FONT_CHAR_HEIGHT;
        int copyw = (ix + w > SCREENWIDTH) ? SCREENWIDTH - ix : w;
        // avoid flicker on first line in metadata screen
        // clear line only when image is moving (screensaver)
        if (moving)
        {
            memset(WorkLineRom, 0, SCREENWIDTH * sizeof(WORD));
        }
        bool imageRow = scanline >= iy && scanline < iy + h;
        if (imageRow)
        {
            // printf("Drawing image at scanline %d, imagey %d, h %d imagey + h %d\n", scanline, imagey, h, imagey + h);
            //  copy image row into worklinerom
            auto rowOffset = (scanline - iy) * w;
            memcpy(WorkLineRom + ix, imagebuffer + rowOffset, copyw * sizeof(uint16_t));
            offset = ix + copyw;
        }
        else
        {
            // avoid garbeled text when image is smaller than 120 pixels high
            if (scanline < 120)
            {
                offset = ix + copyw;
            }
        }
        if (!moving)
        {
            // Nothing else draws left of the text: the blank border beside the image,
            // or the whole width of it above and below.
            int end = imageRow ? ix : offset;
            for (int x = 0; x < end; x++)
            {
                WorkLineRom[x] = NesMenuPalette[s_marginColor];
            }
        }
    }
    // Only show text when not in screensaver mode (imagex and imagey are 0)
    if (imagex == 0 && imagey == 0 && offset < SCREENWIDTH)
    {
        RomSelect_DrawLine(scanline, selectedRow, offset);
    }

    Frens::Video::lineEnd(ln, scanline);
}

// RP2040 with PicoDVI: core1 draws the text menu (menu_line.h)
#define MENU_STREAM (FRENS_VIDEO_PICODVI && !FRENS_VIDEO_FB_RUNTIME)
#if MENU_STREAM
#include "menu_line.h"

static Frens::LineStreamFillFn gameStream = nullptr; // of the game the settings were opened in

// Hands the characters and the image to core1, right after the last line of a frame.
static void __attribute__((noinline)) menuShow(int selectedRow, int w = 0, int h = 0, const uint16_t *image = nullptr, int imagex = 0, int imagey = 0, void (*whileWaiting)() = nullptr)
{
    MenuPicture *m = menuPicture;
    if (m)
    {
        const uint32_t frame = m->frames;
        while (m->frames == frame)
            if (whileWaiting)
                whileWaiting();
    }
    else
    {
        m = (MenuPicture *)Frens::f_malloc(sizeof(MenuPicture));
        memset(m, 0, sizeof(*m));
        for (int row = 0; row < FONT_CHAR_HEIGHT; row++)
            for (int c = 0; c < FONT_N_CHARS; c++)
                m->font[row * FONT_N_CHARS + c] = getcharslicefrom8x8font(FONT_FIRST_ASCII + c, row);
        memcpy(m->palette, NesMenuPalette, sizeof(m->palette));
    }
    memcpy(m->cells, screenBuffer, SCREEN_ROWS * SCREEN_COLS * sizeof(charCell));
    m->rows = SCREEN_ROWS;
    m->cols = SCREEN_COLS;
    m->rowOffset = s_rowOffset;
    m->colOffset = s_colOffset;
    m->marginColor = s_marginColor;
    m->selectedRow = selectedRow;
    m->selectedFg = m->palette[settingsActive ? CWHITE : settings.bgcolor];
    m->selectedBg = m->palette[settingsActive ? CBLACK : settings.fgcolor];
    m->moving = imagex || imagey;
    m->image = w > 0 && w <= SCREENWIDTH && h > 0 && h <= SCREENHEIGHT ? image : nullptr;
    m->imageW = w;
    m->imageH = h;
    m->imageX = m->moving ? imagex : s_colOffset * FONT_CHAR_WIDTH;
    m->imageY = m->moving ? imagey : s_rowOffset * FONT_CHAR_HEIGHT;
    if (!menuPicture)
    {
        menuPicture = m;
        // An emulator that has its own picture goes on showing it until here
        gameStream = Frens::getLineStreamFill();
        if (gameStream)
        {
            Frens::replaceLineStreamFill(menuStreamLine);
            return;
        }
        Frens::setLineStreamFill(menuStreamLine);
        // Core1 waits for a line in the queue: give it one to see the change
        Frens::Video::Line ln;
        Frens::Video::lineBegin(ln, SCREENHEIGHT - 1);
        memset(ln.px, 0, SCREENWIDTH * sizeof(WORD));
        Frens::Video::lineEnd(ln, SCREENHEIGHT - 1);
    }
}

// Before an image is freed: core1 would go on showing that memory
static void menuHideImage()
{
    if (menuPicture)
        menuPicture->image = nullptr;
}

// Back to the picture of the game, or to the queue of lines
static void __attribute__((noinline)) menuStreamEnd()
{
    if (!menuPicture)
        return;
    if (gameStream)
        Frens::replaceLineStreamFill(gameStream);
    else
    {
        Frens::setLineStreamFill(nullptr);
        while (Frens::lineStreamActive())
            tight_loop_contents();
    }
    gameStream = nullptr;
    Frens::f_free(menuPicture);
    menuPicture = nullptr;
}
#else
static inline void menuHideImage() {}
static inline void menuStreamEnd() {}
#endif

void putText(int x, int y, const char *text, int fgcolor, int bgcolor, bool wraplines, int offset)
{

    if (text != nullptr)
    {
        int cur_x = x;
        int cur_y = y;
        auto index = cur_y * SCREEN_COLS + cur_x;
        auto maxLen = strlen(text);
        bool lastWasSpace = false;
        while (index < SCREENBUFCELLS && *text && maxLen > 0)
        {
            if (wraplines && !isspace(*text))
            {
                // Word wrapping: find length of next word
                const char *word_start = text;
                int word_len = 0;
                while (word_start[word_len] && !isspace(word_start[word_len]))
                {
                    word_len++;
                }
                // If word doesn't fit, move to next line
                if (cur_x + word_len > SCREEN_COLS && cur_x != 0)
                {
                    cur_x = offset;
                    cur_y++;
                    index = cur_y * SCREEN_COLS + cur_x;
                    if (index >= SCREENBUFCELLS)
                        break;
                }
                // Write the word
                for (int i = 0; i < word_len && index < SCREENBUFCELLS && maxLen > 0; i++)
                {
                    char ch = *text++;
                    if ((unsigned char)ch < 32 || (unsigned char)ch > 126)
                        ch = ' ';
                    screenBuffer[index].charvalue = (ch == '_' ? ' ' : ch);
                    screenBuffer[index].fgcolor = fgcolor;
                    screenBuffer[index].bgcolor = bgcolor;
                    cur_x++;
                    maxLen--;
                    lastWasSpace = false;
                    index = cur_y * SCREEN_COLS + cur_x;
                }
                // Write any following spaces (collapse consecutive)
                while (*text && isspace(*text) && index < SCREENBUFCELLS && maxLen > 0)
                {
                    if (!lastWasSpace)
                    {
                        char ch = *text;
                        if ((unsigned char)ch < 32 || (unsigned char)ch > 126)
                            ch = ' ';
                        screenBuffer[index].charvalue = (ch == '_' ? ' ' : ch);
                        screenBuffer[index].fgcolor = fgcolor;
                        screenBuffer[index].bgcolor = bgcolor;
                        cur_x++;
                        maxLen--;
                        lastWasSpace = true;
                        if (cur_x >= SCREEN_COLS)
                        {
                            cur_x = offset;
                            cur_y++;
                        }
                        index = cur_y * SCREEN_COLS + cur_x;
                    }
                    text++;
                }
            }
            else
            {
                char ch = *text++;
                if ((unsigned char)ch < 32 || (unsigned char)ch > 126)
                    ch = ' ';
                if (isspace(ch))
                {
                    if (lastWasSpace)
                        continue;
                    lastWasSpace = true;
                }
                else
                {
                    lastWasSpace = false;
                }
                screenBuffer[index].charvalue = (ch == '_' ? ' ' : ch);
                screenBuffer[index].fgcolor = fgcolor;
                screenBuffer[index].bgcolor = bgcolor;
                cur_x++;
                maxLen--;
                if (cur_x >= SCREEN_COLS)
                {
                    if (wraplines)
                    {
                        cur_x = offset;
                        cur_y++;
                    }
                    else
                    {
                        break; // Stop writing if wraplines is false
                    }
                }
                index = cur_y * SCREEN_COLS + cur_x;
            }
        }
    }
}

void DrawScreen(int selectedRow, int w = 0, int h = 0, uint16_t *imagebuffer = nullptr, int imagex = 0, int imagey = 0)
{
    const char *spaces = "                   ";
    char tmpstr[24];
    char s[MAX_SCREEN_COLS + 1];
    char buttonLabel1[2];
    char buttonLabel2[2];
#if FRENS_GFX_MENU
    if (s_gfxShown)
        return;
#endif
    getButtonLabels(buttonLabel1, buttonLabel2);
    if (selectedRow != -1)
    {
        if (EXT_AUDIO_DACERROR())
        {
            putText(1, ENDROW + 3, "Dac Initialization Failed", CRED, CWHITE);
        }
        else
        {
            // The board's real-time clock, when it has one that is set (rtc.h): bottom
            // left, under A:Open, in the 15 columns before SELECT:Settings. Redrawn every
            // frame from the system clock, so it ticks; no I2C.
            time_t now = frens_rtc_now();
            if (now)
            {
                struct tm t;
                frens_rtc_to_tm(now, &t);
                snprintf(s, sizeof(s), "%s %02d/%02d %02d:%02d", frens_rtc_wday_name(t.tm_wday),
                         t.tm_mday, t.tm_mon + 1, t.tm_hour, t.tm_min);
                putText(1, ENDROW + 3, s, settings.fgcolor, settings.bgcolor);
            }
        }
        putText(SCREEN_COLS / 2 - strlen(spaces) / 2, SCREEN_ROWS - 1, spaces, settings.bgcolor, settings.bgcolor);
        if ( connectedGamePadShortName[0] != nullptr && connectedGamePadShortName[1] != nullptr)
        {
            snprintf(tmpstr, sizeof(tmpstr), "%s/%s", connectedGamePadShortName[0], connectedGamePadShortName[1]);
        }
        else
        {
            if (connectedGamePadName[0] != nullptr)
            {
                snprintf(tmpstr, sizeof(tmpstr), "%s", connectedGamePadName[0]);
            }
            else
            {
                if (connectedGamePadName[1] != nullptr)
                {
                    snprintf(tmpstr, sizeof(tmpstr), "%s", connectedGamePadName[1]);
                }
                else {
                    snprintf(tmpstr, sizeof(tmpstr), "No USB GamePad");
                }
            }
        }
        putText(SCREEN_COLS / 2 - strlen(tmpstr) / 2, SCREEN_ROWS - 1, tmpstr, CBLUE, CWHITE);
        snprintf(s, sizeof(s), "%c%dK %c%c",
                 Frens::isPsramEnabled() ? 'P' : 'F',
                 maxRomSize / 1024,
                 WIIPAD_IS_CONNECTED() ? 'W' : ' ',
                 EXT_AUDIO_IS_ENABLED ? (USE_PICO_EXTRAS_I2S ? 'E' : 'L') : ' ');
        putText(1, SCREEN_ROWS - 1, s, settings.fgcolor, settings.bgcolor);
        snprintf(s, sizeof(s), "%s:Open %s:Back", buttonLabel1, buttonLabel2);

        putText(1, ENDROW + 2, s, settings.fgcolor, settings.bgcolor);
        bool artworkEnabled = isArtWorkEnabled();
        if (artworkEnabled)
        {
            strcpy(s, "START:Info");
            putText(17, ENDROW + 2, s, settings.fgcolor, settings.bgcolor);
        }
        int optionsRow = artworkEnabled ? ENDROW + 3 : ENDROW + 2;

        if (strcmp(connectedGamePadName[0], "Genesis Mini 2") == 0 || strcmp(connectedGamePadName[0], "MDArcade") == 0)
        {
            strcpy(s, "Mode:Settings");
        }
        else
        {
            if (strncmp(connectedGamePadName[0] , "Genesis", 7) == 0)
            {
                strcpy(s, "C:Settings");
            }
            else
            {
                strcpy(s, "SELECT:Settings" );
            }
        }
        putText(17, optionsRow, s, settings.fgcolor, settings.bgcolor);
    }

#if MENU_STREAM
    menuShow(selectedRow, w, h, imagebuffer, imagex, imagey);
#else
    for (auto line = 0; line < 240; line++)
    {
        drawline(line, selectedRow, w, h, imagebuffer, imagex, imagey);
    }
#endif
}

void ClearScreen(int color)
{
    s_marginColor = color;
#if FRENS_GFX_MENU
    s_gfxShown = false;
#endif
    for (auto i = 0; i < SCREENBUFCELLS; i++)
    {
        screenBuffer[i].bgcolor = color;
        screenBuffer[i].fgcolor = color;
        screenBuffer[i].charvalue = ' ';
    }
}

inline void showhdmilabel()
{
    short fgcolor = settingsActive ? CBLACK : settings.fgcolor;
    short bgcolor = settingsActive ? CWHITE : settings.bgcolor;
#if FRENS_LCD
    putText(SCREEN_COLS - 4, 0, "LCD", fgcolor, bgcolor);
#elif HSTX
    if (video_output_get_dvi_mode())
    {
        putText(SCREEN_COLS - 4, 0, "DVI", fgcolor, bgcolor);
    }
    else
    {
        putText(SCREEN_COLS - 5, 0, "HDMI", fgcolor, bgcolor);
    }
#else
    putText(SCREEN_COLS - 5, 0, "HDMI", fgcolor, bgcolor);
#endif
}

char *menutitle = nullptr;

// Returns SWVERSION, or build date/time as "DD/MM[/YY] HH:MM" when SWVERSION is "VX.X".
static const char *getVersionString(char *buf, size_t bufsize, bool showYear = false)
{
    if (strcmp(SWVERSION, "VX.X") == 0) {
        const char *months = "JanFebMarAprMayJunJulAugSepOctNovDec";
        const char *d = __DATE__;
        const char *t = __TIME__;
        int day = (d[4] == ' ' ? 0 : (d[4] - '0') * 10) + (d[5] - '0');
        int m = 0;
        for (int i = 0; i < 12; i++) {
            if (months[i * 3] == d[0] && months[i * 3 + 1] == d[1] && months[i * 3 + 2] == d[2]) {
                m = i + 1;
                break;
            }
        }
        if (showYear)
            snprintf(buf, bufsize, "%02d/%02d/%.2s %.5s", day, m, d + 9, t);
        else
            snprintf(buf, bufsize, "%02d/%02d %.5s", day, m, t);
    } else {
        snprintf(buf, bufsize, "%s", SWVERSION);
    }
    return buf;
}

void displayRoms(Frens::RomLister &romlister, int startIndex)
{
    char buffer[ROMLISTER_MAXPATH + 4];
    char s[MAX_SCREEN_COLS + 1];
    auto y = STARTROW;
    auto entries = romlister.GetEntries();
    ClearScreen(settings.bgcolor);
    snprintf(s, sizeof(s), "- %s -", menutitle);
    putText(SCREEN_COLS / 2 - strlen(s) / 2, 0, s, settings.fgcolor, settings.bgcolor);
    snprintf(buffer, sizeof(buffer), "%uMHZ", clock_get_hz(clk_sys) / 1000000);
    showhdmilabel();
    putText(1, 0, buffer, settings.fgcolor, settings.bgcolor);
    strcpy(s, "Choose a rom to play:");
    putText(SCREEN_COLS / 2 - strlen(s) / 2, 1, s, settings.fgcolor, settings.bgcolor);
    // strcpy(s, "---------------------");
    // putText(SCREEN_COLS / 2 - strlen(s) / 2, 1, s, fgcolor, bgcolor);

    for (int i = 1; i < SCREEN_COLS - 1; i++)
    {
        putText(i, STARTROW - 1, "-", settings.fgcolor, settings.bgcolor);
    }
    for (int i = 1; i < SCREEN_COLS - 1; i++)
    {
        putText(i, ENDROW + 1, "-", settings.fgcolor, settings.bgcolor);
    }

    // strcpy(s, "A Select, B Back");
    // putText(1, ENDROW + 2, s, settings.fgcolor, settings.bgcolor);
    putText(SCREEN_COLS - strlen(PICOHWNAME_) - 1, ENDROW + 2, PICOHWNAME_, settings.fgcolor, settings.bgcolor);
    {
        char versionStr[30];
        getVersionString(versionStr, sizeof(versionStr));
        putText(SCREEN_COLS - strlen(versionStr) - 1, SCREEN_ROWS - 1, versionStr, settings.fgcolor, settings.bgcolor);
    }

    // putText(SCREEN_COLS / 2 - strlen(picoType()) / 2, SCREEN_ROWS - 2, picoType(), fgcolor, bgcolor);

    for (auto index = startIndex; index < romlister.Count(); index++)
    {
        if (y <= ENDROW)
        {
            auto info = entries[index];
            if (info.IsDirectory)
            {
                // snprintf(buffer, sizeof(buffer), "D %s", info.Path);
                snprintf(buffer, SCREEN_COLS - 1, "D %s", info.Path);
            }
            else
            {
                // snprintf(buffer, sizeof(buffer), "R %s", info.Path);
                snprintf(buffer, SCREEN_COLS - 1, "R %s", info.Path);
            }

            putText(1, y, buffer, settings.fgcolor, settings.bgcolor);
            y++;
        }
    }
}

static inline void drawAllLines(int selected)
{
#if FRENS_GFX_MENU
    if (s_gfxShown)
        return;
#endif
#if MENU_STREAM
    menuShow(selected);
#else
    for (int lineNr = 0; lineNr < 240; ++lineNr)
    {
        drawline(lineNr, selected);
    }
#endif
}
void waitForNoButtonPress()
{
    DWORD PAD1_Latch;
    while (true)
    {
        DrawScreen(-1);
        Menu_LoadFrame();
        RomSelect_PadState(&PAD1_Latch);
        if (PAD1_Latch == 0)
        {
            return;
        }
    }
}
void menuPumpBlankFrames(int count)
{
#if FRENS_LCD
    // The callers wait for an HDMI monitor to show the new signal (about 3 s). An LCD shows
    // every frame at once: only a few black frames, for the sound to start cleanly.
    if (count > 10)
        count = 10;
#endif
    menuStreamEnd();
    int margintop = 0, marginbottom = 0;
    Frens::Video::marginsSuspend(margintop, marginbottom);
#if FRENS_VIDEO_PICODVI
    scaleMode8_7_ = Frens::applyScreenMode(ScreenMode::NOSCANLINE_1_1);
#endif
    for (int i = 0; i < count; i++)
    {
#if HSTX
        memset(hstx_getframebuffer(), 0, SCREENWIDTH * SCREENHEIGHT * sizeof(WORD));
#else
#if FRAMEBUFFERISPOSSIBLE
        if (Frens::isFrameBufferUsed())
        {
            memset(Frens::framebuffer, 0, SCREENWIDTH * SCREENHEIGHT * sizeof(WORD));
        }
        else
        {
#endif

            for (int line = 0; line < SCREENHEIGHT; line++)
            {
#if FRENS_LCD_LINES
                Frens::Video::Line l;
                Frens::Video::lineBegin(l, line);
                memset(l.px, 0, SCREENWIDTH * sizeof(uint16_t));
                Frens::Video::lineEnd(l, line);
#else
                auto b = dvi_->getLineBuffer();
                memset(b->data(), 0, SCREENWIDTH * sizeof(uint16_t));
                dvi_->setLineBuffer(line, b);
#endif
            }
#if FRAMEBUFFERISPOSSIBLE
        }
#endif
#endif
        Menu_LoadFrame();
    }
#if FRENS_VIDEO_PICODVI
    scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode); // back to the original screen mode
#endif
    Frens::Video::marginsRestore(margintop, marginbottom);
}

static inline int centerColClamped(int textLen)
{
    int col = (SCREEN_COLS - textLen) / 2;
    return col < 0 ? 0 : col;
}
static void showMessageBox(const char *message1, unsigned short fgcolor, const char *message2, const char *message3)
{

#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
        gfxMessage({nullptr, {message1, message2, message3}, 3, fgcolor == CRED, nullptr});
    else
#endif
    ClearScreen(settings.bgcolor);
    waitForNoButtonPress();
    int row = SCREEN_ROWS / 2 - 1;
    putText(centerColClamped(strlen(message1)), row, message1, fgcolor, settings.bgcolor);
    if (message2)
    {
        row += 2;
        putText(centerColClamped(strlen(message2)), row, message2, settings.fgcolor, settings.bgcolor);
    }
    if (message3)
    {
        row += 2;
        putText(centerColClamped(strlen(message3)), row, message3, settings.fgcolor, settings.bgcolor);
    }
    DWORD waitPad;
    do
    {
        drawAllLines(-1);
        RomSelect_PadState(&waitPad);
        Menu_LoadFrame();
    } while (!waitPad);
}

static void showMessageBox(const char *message1, unsigned short fgcolor)
{
    const char *defaultMessage = "Press any button to continue.";
    showMessageBox(message1, fgcolor, defaultMessage, nullptr);
}

static void showMessageBox(const char *message1, int fgcolor, const char *message2)
{
    const char *defaultMessage = "Press any button to continue.";
    showMessageBox(message1, fgcolor, message2, defaultMessage);
}

static bool showDialogYesNo(const char *message)
{
    char tmpMsg[10];
    ClearScreen(settings.bgcolor);
    int row = SCREEN_ROWS / 2 - 1;
    putText(centerColClamped(strlen(message)), row, message, settings.fgcolor, settings.bgcolor);

    getButtonLabels(buttonLabel1, buttonLabel2);
    snprintf(tmpMsg, sizeof(tmpMsg), "%s:Yes", buttonLabel1);
    const char *optionNo = buttonLabel2;
    row += 2;
    putText(centerColClamped(strlen(tmpMsg)), row, tmpMsg, settings.fgcolor, settings.bgcolor);
    row += 1;
    snprintf(tmpMsg, sizeof(tmpMsg), "%s:No_", buttonLabel2);
    putText(centerColClamped(strlen(tmpMsg)), row, tmpMsg, settings.fgcolor, settings.bgcolor);
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
    {
        char keys[16];
        snprintf(keys, sizeof(keys), "%s Yes  %s No", buttonLabel1, buttonLabel2);
        gfxMessage({nullptr, {message}, 1, false, keys});
    }
#endif
    waitForNoButtonPress();
    DWORD waitPad;
    while (true)
    {
        drawAllLines(-1);
        RomSelect_PadState(&waitPad);
        Menu_LoadFrame();
        if (waitPad & A)
        {
            return true;
        }
        else if (waitPad & B)
        {
            return false;
        }
    }
}

// =====================================================================================
// Single-line text entry, typed on the USB keyboard.
//
// Deliberately does NOT poll RomSelect_PadState. hid_app.cpp maps the same keyboard
// report onto a gamepad slot as well - A becomes SELECT, S becomes START, Z and X become
// A and B - so a loop that read pad state here would treat typing as menu navigation and
// typing a name like "SAM" would walk out of the dialog. ENTER and ESC are the only way
// out, which is why callers must check that a keyboard is actually attached.
// =====================================================================================
static char hidKeyToAscii(uint8_t hid, bool shift)
{
    if (hid >= HID_KEY_A && hid <= HID_KEY_Z) return (char)('A' + (hid - HID_KEY_A));
    if (hid >= HID_KEY_1 && hid <= HID_KEY_9) return (char)('1' + (hid - HID_KEY_1));
    if (hid == HID_KEY_0) return '0';
    if (hid == HID_KEY_MINUS) return shift ? '_' : '-';
    if (hid == HID_KEY_SPACE) return '-';       // spaces would be eaten by putText
    return 0;
}

bool showTextEntry(const char *prompt, char *buf, size_t bufsize)
{
    // putText renders '_' as a space and collapses runs of real spaces, so the field is
    // drawn with '.' for the empty cells rather than blanks.
    const size_t maxLen = (bufsize > 25) ? 24 : bufsize - 1;
    size_t len = strnlen(buf, maxLen);
    buf[len] = 0;

    // Seed the "already seen" set from whatever is held right now. Getting here means the
    // user pressed the menu's A button, and on a keyboard that is the Z key - without
    // this, opening the dialog types a Z into the field.
    uint8_t prevKeys[6];
    memcpy(prevKeys, io::getCurrentKeyboardState().keycode, sizeof(prevKeys));

    uint32_t heldFrames = 0;
    uint8_t heldKey = 0;

    while (true)
    {
        char field[40];
        size_t i = 0;
        for (; i < len && i < sizeof(field) - 2; i++) field[i] = buf[i];
        field[i++] = '['; // caret
        field[i] = 0;

#if FRENS_GFX_MENU
        if (Frens::Video::fbActive())
        {
            field[i - 1] = '_';
            gfxMessage({nullptr, {prompt}, 1, false, "ENTER Save  ESC Cancel", field});
        }
        else
#endif
        {
            ClearScreen(settings.bgcolor);
            int row = SCREEN_ROWS / 2 - 2;
            putText(centerColClamped(strlen(prompt)), row, prompt, settings.fgcolor, settings.bgcolor);
            row += 2;
            putText(centerColClamped(strlen(field)), row, field, settings.bgcolor, settings.fgcolor);
            row += 2;
            putText(centerColClamped(24), row, "ENTER:Save__ESC:Cancel_", settings.fgcolor, settings.bgcolor);
        }

        drawAllLines(-1);
        Menu_LoadFrame();

        const io::KeyboardState &kb = io::getCurrentKeyboardState();
        bool shift = (kb.modifier & (KEYBOARD_MODIFIER_LEFTSHIFT | KEYBOARD_MODIFIER_RIGHTSHIFT)) != 0;

        // Auto-repeat, only for Backspace - holding a letter down to fill the field is
        // never what anyone wants.
        bool repeat = false;
        if (heldKey == HID_KEY_BACKSPACE)
        {
            bool stillDown = false;
            for (int k = 0; k < 6; k++) if (kb.keycode[k] == heldKey) stillDown = true;
            if (stillDown)
            {
                heldFrames++;
                if (heldFrames > (LONG_PRESS_TRESHOLD / 16) && (heldFrames % 3) == 0) repeat = true;
            }
            else { heldKey = 0; heldFrames = 0; }
        }

        for (int k = 0; k < 6; k++)
        {
            uint8_t code = kb.keycode[k];
            if (!code) continue;

            bool isNew = true;
            for (int p = 0; p < 6; p++) if (prevKeys[p] == code) isNew = false;
            if (!isNew) continue;

            if (code == HID_KEY_ENTER || code == HID_KEY_KEYPAD_ENTER)
            {
                if (len == 0) continue;         // an empty name is not a name
                return true;
            }
            if (code == HID_KEY_ESCAPE) return false;
            if (code == HID_KEY_BACKSPACE)
            {
                if (len) buf[--len] = 0;
                heldKey = code;
                heldFrames = 0;
                continue;
            }
            char c = hidKeyToAscii(code, shift);
            if (c && len < maxLen) buf[len++] = c, buf[len] = 0;
        }

        if (repeat && len) buf[--len] = 0;

        memcpy(prevKeys, kb.keycode, sizeof(prevKeys));
    }
}

// Warn before committing an overclock whose target clock exceeds this (kHz):
// the default overclock of FlashParams.cpp, which needs no warning.
static constexpr uint32_t OVERCLOCK_WARN_KHZ = 384000;

// Format a vreg_voltage enum as "X.XX V". The enum values are contiguous from
// VREG_VOLTAGE_0_85 upward, so index a millivolt table by the offset.
static void formatVregVoltage(vreg_voltage v, char *buf, size_t n)
{
    static const uint16_t mv[] = {
        850, 900, 950, 1000, 1050, 1100, 1150, 1200, 1250, 1300,   // 0.85 .. 1.30
        1350, 1400, 1500, 1600, 1650, 1700, 1800, 1900, 2000,      // 1.35 .. 2.00
        2350, 2500, 2650, 2800, 3000, 3150, 3300};                 // 2.35 .. 3.30
    int idx = (int)v - (int)VREG_VOLTAGE_0_85;
    if (idx >= 0 && idx < (int)(sizeof(mv) / sizeof(mv[0])))
    {
        unsigned m = mv[idx];
        snprintf(buf, n, "%u.%02u V", m / 1000, (m % 1000) / 10);
    }
    else
    {
        snprintf(buf, n, "?.?? V");
    }
}

// Fill a rectangular block of the character grid with a solid color (spaces).
static void fillRect(int x, int y, int w, int h, int color)
{
    for (int r = 0; r < h; r++)
    {
        for (int c = 0; c < w; c++)
        {
            int col = x + c;
            int rowIdx = y + r;
            if (col < 0 || col >= SCREEN_COLS || rowIdx < 0 || rowIdx >= SCREEN_ROWS)
                continue;
            int idx = rowIdx * SCREEN_COLS + col;
            screenBuffer[idx].charvalue = ' ';
            screenBuffer[idx].fgcolor = color;
            screenBuffer[idx].bgcolor = color;
        }
    }
}

// Full-screen warning shown before enabling a setting that needs it. The lines sit
// inside a red box below the title; an empty string leaves a blank line. Returns
// true if the user confirms (A: Continue), false to back out (B: Undo). Modeled on
// showDialogYesNo.
static bool showWarningDialog(const char *title, const char *const lines[], int lineCount)
{
    char msg[MAX_SCREEN_COLS + 1];

    ClearScreen(settings.bgcolor);

    // Red alert box with white text: title, blank line, lines, blank line.
    const int boxW = 33;
    const int boxH = lineCount + 4;
    const int boxX = centerColClamped(boxW);
    const int boxY = SCREEN_ROWS / 2 - boxH / 2 - 2;
    fillRect(boxX, boxY, boxW, boxH, CRED);

    int row = boxY + 1;
    putText(centerColClamped(strlen(title)), row, title, CWHITE, CRED);
    row += 2;
    for (int i = 0; i < lineCount; i++, row++)
    {
        putText(centerColClamped(strlen(lines[i])), row, lines[i], CWHITE, CRED);
    }

    // Button prompts below the box, in the normal menu colors.
    getButtonLabels(buttonLabel1, buttonLabel2);
    row = boxY + boxH + 1;
    snprintf(msg, sizeof(msg), "%s:Continue", buttonLabel1);
    putText(centerColClamped(strlen(msg)), row, msg, settings.fgcolor, settings.bgcolor);
    row += 1;
    snprintf(msg, sizeof(msg), "%s:Undo", buttonLabel2);
    putText(centerColClamped(strlen(msg)), row, msg, settings.fgcolor, settings.bgcolor);
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
    {
        MenuGfx::Message m = {title, {}, std::min(lineCount, 8), true, msg};
        std::copy(lines, lines + m.count, m.lines);
        snprintf(msg, sizeof(msg), "%s Continue  %s Undo", buttonLabel1, buttonLabel2);
        gfxMessage(m);
    }
#endif

    waitForNoButtonPress();
    DWORD waitPad;
    while (true)
    {
        drawAllLines(-1);
        RomSelect_PadState(&waitPad);
        Menu_LoadFrame();
        if (waitPad & A)
        {
            return true;
        }
        else if (waitPad & B)
        {
            return false;
        }
    }
}

// Disable PSRAM (testing aid): lives in FlashParams only, see initPsram(). Saving
// it reboots, so it follows the rule for Overclock: a visibility of 1 offers it in
// the rom browser, 2 in-game as well. When set it is always offered, whatever the
// visibility, because it could not be turned off again otherwise.
static bool isPsramOptionOffered(bool calledFromGame)
{
#if PICO_RP2350 && PSRAM_CS_PIN && HW_CONFIG != 7 && HW_CONFIG != 16
    if (Frens::isPsramDisabledBySetting())
    {
        return true;
    }
    return Frens::isPsramEnabled() && g_settings_visibility[MOPT_DISABLE_PSRAM] >= (calledFromGame ? 2 : 1);
#else
    return false;
#endif
}

// Shown before enabling an overclock that boots the CPU above the safe default
// clock, with the target clock and voltage.
static bool showOverclockWarning(uint32_t targetMHz, vreg_voltage targetVoltage)
{
    char msg[MAX_SCREEN_COLS + 1];
    char voltStr[10];
    formatVregVoltage(targetVoltage, voltStr, sizeof(voltStr));
    snprintf(msg, sizeof(msg), "Runs at %u MHz / %s.", (unsigned)targetMHz, voltStr);
    const char *const lines[] = {
        msg,
        "This can cause serious wear",
        "and overheating of the board.",
        "",
        "Enable it at your own risk.",
    };
    return showWarningDialog("!! OVERCLOCK WARNING !!", lines, sizeof(lines) / sizeof(lines[0]));
}

#if FRENS_GFX_MENU
// Leaving the settings with a change that restarts the board, or only the game
static bool showRestartQuestion(bool inGame, bool board)
{
    const char *const lines[] = {board ? "This change restarts the board." : "This change restarts the game.",
                                 inGame ? "Progress in the game is lost." : ""};
    return showWarningDialog("Restart now?", lines, inGame ? 2 : 1);
}
#endif

// --- Controller Test screen (Settings > Controller Test) -------------------
// Shows a SNES-pad graphic that follows whichever input source was last
// active, plus a status list of all sources. Reads the raw per-source globals
// instead of RomSelect_PadState: the menu mask merges all sources, drops L/R,
// and its HSTX SELECT+A branch switches to DVI mode - unacceptable while a
// tester is mashing buttons. Canonical button order is the SNES serial layout
// of nespad_states_ext[]:
// bit0=B 1=Y 2=Select 3=Start 4=Up 5=Down 6=Left 7=Right 8=A 9=X 10=L 11=R
// A NES pad - including a SNES->NES adapter, which emulates one - shifts out
// the same first 8 bits with different meanings: bit0=A, bit1=B, and it has no
// A/X/L/R at all. So the two low buttons are named from nespad_padtype[]. Only
// a SNES pad can prove itself (by A/X/L/R appearing on the wire); a NES pad
// proves itself through the ID nibble, but an 8-bit adapter that idles the data
// line high looks like an idle SNES pad, so an unproven port is named as a NES
// pad - the common case on this port - while A/X/L/R stay on screen so pressing
// one switches to SNES names.

enum CtSource
{
    CT_SRC_GPIO1,
    CT_SRC_GPIO2,
    CT_SRC_USB1,
    CT_SRC_USB2,
    CT_SRC_WII,
#if FRENS_GPIO_GAMEPAD
    CT_SRC_BOARD, // the buttons of the board itself (PicoPocket)
#endif
    CT_SRC_COUNT
};
static const char *const ctSrcNames[CT_SRC_COUNT] = {"GPIO1", "GPIO2", "USB1", "USB2", "Wii",
#if FRENS_GPIO_GAMEPAD
                                                     "Board"
#endif
};

// io::GamePadState::Button -> canonical SNES serial order
static uint16_t ctFromUsb(uint32_t b)
{
    using B = io::GamePadState::Button;
    uint16_t v = 0;
    if (b & B::B) v |= 1u << 0;
    if (b & B::Y) v |= 1u << 1;
    if (b & B::SELECT) v |= 1u << 2;
    if (b & B::START) v |= 1u << 3;
    if (b & B::UP) v |= 1u << 4;
    if (b & B::DOWN) v |= 1u << 5;
    if (b & B::LEFT) v |= 1u << 6;
    if (b & B::RIGHT) v |= 1u << 7;
    if (b & B::A) v |= 1u << 8;
    if (b & B::X) v |= 1u << 9;
    if (b & B::L) v |= 1u << 10;
    if (b & B::R) v |= 1u << 11;
    return v;
}

#if FRENS_GPIO_GAMEPAD
// The board's own buttons, as a NES pad has them: A where a SNES pad has B, and B where it has Y
static uint16_t ctFromBoard(uint32_t b)
{
    using B = io::GamePadState::Button;
    const uint16_t ab = (b & B::A ? 1u << 0 : 0) | (b & B::B ? 1u << 1 : 0);
    return ctFromUsb(b & ~(uint32_t)(B::A | B::B)) | ab;
}
#endif

#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
// wiipad_read() layout (bit0=A 1=B ... 8=X 9=Y) -> canonical: swap A/B and
// X/Y bit positions; Select/Start/dpad/L/R already line up.
static uint16_t ctFromWii(uint16_t w)
{
    uint16_t v = w & 0x0CFC; // Select, Start, dpad, L, R unchanged
    if (w & (1u << 0)) v |= 1u << 8;  // A
    if (w & (1u << 1)) v |= 1u << 0;  // B
    if (w & (1u << 8)) v |= 1u << 9;  // X
    if (w & (1u << 9)) v |= 1u << 1;  // Y
    return v;
}
#endif

// Sample every compiled-in source into cur[] (canonical order) and return the
// OR of all of them. Relies on the caller having pumped Menu_LoadFrame(),
// which refreshes nespad_states_ext[] and the USB gamepad state.
static uint16_t ctSampleSources(uint16_t cur[CT_SRC_COUNT])
{
#if NES_PIN_CLK != -1
    cur[CT_SRC_GPIO1] = nespad_states_ext[0];
#endif
#if NES_PIN_CLK_1 != -1
    cur[CT_SRC_GPIO2] = nespad_states_ext[1];
#endif
    cur[CT_SRC_USB1] = ctFromUsb(io::getCurrentGamePadState(0).buttons);
    cur[CT_SRC_USB2] = ctFromUsb(io::getCurrentGamePadState(1).buttons);
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
    cur[CT_SRC_WII] = ctFromWii(wiipad_read());
#endif
#if FRENS_GPIO_GAMEPAD
    cur[CT_SRC_BOARD] = ctFromBoard(io::readGpioGamePad());
#endif
    uint16_t merged = 0;
    for (int i = 0; i < CT_SRC_COUNT; i++)
    {
        merged |= cur[i];
    }
    return merged;
}

static const char *ctUsbStatus(int idx)
{
    auto &gp = io::getCurrentGamePadState(idx);
    if (!gp.isConnected())
    {
        return "not connected";
    }
    return gp.GamePadName ? gp.GamePadName : "connected";
}

#if FRENS_GPIO_GAMEPAD
static const char ctBoardButtons[] = "built-in buttons";
#endif

struct CtButton
{
    const char *label;    // SNES name (canonical order)
    const char *nesLabel; // name on a NES pad; nullptr = the pad lacks this button
    uint8_t col;
    uint8_t row;
    uint16_t mask;
};
static const CtButton ctButtons[12] = {
    {"[ L ]", nullptr, 3, 4, 1u << 10}, {"[ R ]", nullptr, 32, 4, 1u << 11},
    {"( ^ )", "( ^ )", 5, 6, 1u << 4},  {"( X )", nullptr, 29, 6, 1u << 9},
    {"( < )", "( < )", 2, 7, 1u << 6},  {"( > )", "( > )", 8, 7, 1u << 7},
    {"[SEL]", "[SEL]", 14, 7, 1u << 2}, {"[STA]", "[STA]", 20, 7, 1u << 3},
    {"( Y )", "( B )", 26, 7, 1u << 1}, {"( A )", nullptr, 32, 7, 1u << 8},
    {"( v )", "( v )", 5, 8, 1u << 5},  {"( B )", "( A )", 29, 8, 1u << 0},
};

// Name to print in a button cell. nullptr = the pad does not have that button.
static const char *ctLabel(const CtButton &b, uint8_t type)
{
    if (type == NESPAD_TYPE_SNES)
    {
        return b.label;
    }
    if (type == NESPAD_TYPE_NES)
    {
        return b.nesLabel; // nullptr for A/X/L/R: a NES pad has none of them
    }
    // Not proven either way: NES names for the two shared buttons, but keep
    // A/X/L/R on screen so pressing one identifies a SNES pad.
    return b.nesLabel ? b.nesLabel : b.label;
}
// USB and Wii states are converted to canonical (SNES) order before they get
// here, so only the two GPIO ports can be talking to something else.
static uint8_t ctSourceType(int src)
{
    switch (src)
    {
#if NES_PIN_CLK != -1
    case CT_SRC_GPIO1:
        return nespad_padtype[0];
#endif
#if NES_PIN_CLK_1 != -1
    case CT_SRC_GPIO2:
        return nespad_padtype[1];
#endif
#if FRENS_GPIO_GAMEPAD
    case CT_SRC_BOARD:
        return NESPAD_TYPE_NES;
#endif
    default:
        return NESPAD_TYPE_SNES;
    }
}

static const char *ctPadTypeName(uint8_t type)
{
    switch (type)
    {
    case NESPAD_TYPE_NES:
        return "NES pad, 8 buttons";
    case NESPAD_TYPE_SNES:
        return "SNES pad, 12 buttons";
    case NESPAD_TYPE_MOUSE:
        return "SNES Mouse";
    default:
        return "NES or SNES pad";
    }
}

static const char *const ctPadTop = ".------------------------------------.";
// putText collapses runs of real spaces; '_' is drawn as a space and is not collapsed.
static const char *const ctPadMid = "|____________________________________|";
static const char *const ctPadBot = "'------------------------------------'";

static void ctDrawSourceRow(int row, int src, int active, const char *status)
{
    char line[MAX_SCREEN_COLS + 1];
    snprintf(line, sizeof(line), "%c %-5s %s", (src == active) ? '>' : ' ', ctSrcNames[src], status);
    line[SCREEN_COLS - 1] = '\0'; // drawn at col 1; putText does not clip at end of row
    // Keep the padding: the names line up only if the blank marker and the %-5s
    // spaces survive putText, which collapses runs of real spaces.
    for (char *c = line; *c; c++)
    {
        if (*c == ' ')
        {
            *c = '_';
        }
    }
    putText(1, row, line, (src == active) ? CGREEN : settings.fgcolor, settings.bgcolor);
}

#if FRENS_GFX_MENU
// The controller test as a drawn pad, in the panel of the settings and like those over a running
// game. In a function of its own, so its texts are not on the stack below the settings menu.
static void __attribute__((noinline)) gfxControllerTest(const uint16_t cur[CT_SRC_COUNT], const bool seen[CT_SRC_COUNT],
                                                        int active, uint8_t padType, int hold, int32_t mousePos[2][2])
{
    MenuGfx::PadTest t = {};
    char testing[48], extra[2][24];
    t.testing = "Press any button on a controller";
    t.active = -1;
    auto add = [&](int src, const char *status) {
        if (src == active)
            t.active = t.count;
        t.sources[t.count++] = {ctSrcNames[src], status, nullptr, cur[src] != 0};
    };
    // A port of the board: what is on it, and at the right the 16 bits as they came off the data
    // line (see below) or what a mouse does
    auto addPort = [&](int port) {
        const bool mouse = nespad_padtype[port] == NESPAD_TYPE_MOUSE;
        extra[port][0] = 0;
        add(CT_SRC_GPIO1 + port, mouse ? "Mouse" : seen[CT_SRC_GPIO1 + port] ? "input seen" : "no input");
#if NESPAD_SNES_MOUSE && NES_PIN_CLK != -1
        if (mouse)
        {
            mousePos[port][0] += nespad_mouse[port].dx;
            mousePos[port][1] += nespad_mouse[port].dy;
            nespad_mouse[port].dx = nespad_mouse[port].dy = 0;
            snprintf(extra[port], sizeof(extra[port]), "%c %c  X%+05d Y%+05d", (nespad_mouse[port].buttons & 1) ? 'L' : '-',
                     (nespad_mouse[port].buttons & 2) ? 'R' : '-', (int)mousePos[port][0], (int)mousePos[port][1]);
        }
        else
            mousePos[port][0] = mousePos[port][1] = 0;
#endif
        if (!mouse && active == CT_SRC_GPIO1 + port)
            snprintf(extra[port], sizeof(extra[port]), "sent %04X hex", nespad_raw_ext[port]);
        t.sources[t.count - 1].extra = extra[port];
    };
#if NES_PIN_CLK != -1
    addPort(0);
#endif
#if NES_PIN_CLK_1 != -1
    addPort(1);
#endif
    add(CT_SRC_USB1, ctUsbStatus(0));
    add(CT_SRC_USB2, ctUsbStatus(1));
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
    add(CT_SRC_WII, wiipad_is_connected() ? "connected" : "not detected");
#endif
#if FRENS_GPIO_GAMEPAD
    add(CT_SRC_BOARD, ctBoardButtons);
#endif
    if (active >= 0)
    {
        const bool port = active == CT_SRC_GPIO1 || active == CT_SRC_GPIO2;
        snprintf(testing, sizeof(testing), "%s: %s", ctSrcNames[active],
                 port ? ctPadTypeName(padType)
#if FRENS_GPIO_GAMEPAD
                 : active == CT_SRC_BOARD ? ctBoardButtons
#endif
                 : active == CT_SRC_WII ? "Wii Classic" : ctUsbStatus(active - CT_SRC_USB1));
        t.testing = testing;
        t.down = cur[active];
        if (port && padType == NESPAD_TYPE_UNKNOWN)
            t.note = "Press A,X,L,R to detect a SNES pad"; // see showControllerTestScreen()
    }
    // As ctLabel(): the two buttons that every pad has go by their NES names until it is a SNES pad
    const bool snes = active < 0 || padType == NESPAD_TYPE_SNES;
    t.eight = active >= 0 && padType == NESPAD_TYPE_NES;
    t.face[0] = snes ? "B" : "A";
    t.face[1] = snes ? "Y" : "B";
    t.face[2] = "A";
    t.face[3] = "X";
    t.hold = hold;
    t.keys = "SELECT+UP Hold 2 seconds to exit";
    int x0, y0, x1, y1;
    MenuGfx::settingsBox(x0, y0, x1, y1);
    gfxBox(x0, y0, x1, y1);
    MenuGfx::drawPadTest(t, gfxPaint());
}
#endif

static void showControllerTestScreen()
{
    constexpr int exitHoldFrames = 120; // 2 s at 60 fps
    // Not SELECT+START: some 8BitDo wireless pads claim that combo for themselves.
    constexpr uint16_t selectUp = (1u << 2) | (1u << 4);
    uint16_t cur[CT_SRC_COUNT] = {0};
    uint16_t prev[CT_SRC_COUNT] = {0};
    bool seen[CT_SRC_COUNT] = {false};
#if NESPAD_SNES_MOUSE && NES_PIN_CLK != -1
    int32_t mousePos[2][2] = {}; // running sum of each GPIO mouse's motion, x then y
#endif
    int active = -1;
    int holdFrames = 0;
    char line[MAX_SCREEN_COLS + 1];

    waitForNoButtonPress(); // absorb the A press that opened the screen
    while (true)
    {
        memcpy(prev, cur, sizeof(prev));
        uint16_t merged = ctSampleSources(cur);
        for (int i = 0; i < CT_SRC_COUNT; i++)
        {
            if (cur[i] & ~prev[i]) // newest 0->1 edge wins; held pads don't flap
            {
                active = i;
            }
            if (cur[i])
            {
                seen[i] = true;
            }
        }
        if ((merged & selectUp) == selectUp)
        {
            if (++holdFrames >= exitHoldFrames)
            {
                break;
            }
        }
        else
        {
            holdFrames = 0;
        }

        uint8_t padType = (active >= 0) ? ctSourceType(active) : NESPAD_TYPE_UNKNOWN;

#if FRENS_GFX_MENU
        if (Frens::Video::fbActive())
        {
#if NESPAD_SNES_MOUSE && NES_PIN_CLK != -1
            gfxControllerTest(cur, seen, active, padType, holdFrames * 100 / exitHoldFrames, mousePos);
#else
            gfxControllerTest(cur, seen, active, padType, holdFrames * 100 / exitHoldFrames, nullptr);
#endif
            drawAllLines(-1);
            Menu_LoadFrame();
            continue;
        }
#endif
        ClearScreen(settings.bgcolor);
        const char *title = "-- Controller Test --";
        putText(centerColClamped(strlen(title)), 0, title, settings.fgcolor, settings.bgcolor);
        if (active < 0)
        {
            const char *prompt = "Press any button on a controller";
            putText(centerColClamped(strlen(prompt)), 2, prompt, settings.fgcolor, settings.bgcolor);
        }
        else
        {
            switch (active)
            {
            case CT_SRC_GPIO1:
            case CT_SRC_GPIO2:
                snprintf(line, sizeof(line), "Testing: %s (%s)", ctSrcNames[active], ctPadTypeName(padType));
                break;
            case CT_SRC_USB1:
            case CT_SRC_USB2:
                snprintf(line, sizeof(line), "Testing: %s %s", ctSrcNames[active], ctUsbStatus(active - CT_SRC_USB1));
                break;
#if FRENS_GPIO_GAMEPAD
            case CT_SRC_BOARD:
                snprintf(line, sizeof(line), "Testing: %s", ctBoardButtons);
                break;
#endif
            default:
                snprintf(line, sizeof(line), "Testing: Wii Classic");
                break;
            }
            line[SCREEN_COLS - 1] = '\0'; // drawn at col 1; putText does not clip at end of row
            putText(1, 2, line, settings.fgcolor, settings.bgcolor);
        }

        // The pad is 38 wide: column 1 on the full screen, column 0 when the overscan
        // setting takes a column off each side. ctButtons columns assume column 1.
        const int padCol = centerColClamped(strlen(ctPadTop));
        putText(padCol, 5, ctPadTop, settings.fgcolor, settings.bgcolor);
        putText(padCol, 6, ctPadMid, settings.fgcolor, settings.bgcolor);
        putText(padCol, 7, ctPadMid, settings.fgcolor, settings.bgcolor);
        putText(padCol, 8, ctPadMid, settings.fgcolor, settings.bgcolor);
        putText(padCol, 9, ctPadBot, settings.fgcolor, settings.bgcolor);
        uint16_t shown = (active >= 0) ? cur[active] : 0;
        for (const auto &b : ctButtons)
        {
            const char *label = ctLabel(b, padType);
            if (label == nullptr)
            {
                putText(b.col + padCol - 1, b.row, "__-__", settings.fgcolor, settings.bgcolor); // not on a NES pad
                continue;
            }
            bool on = (shown & b.mask) != 0;
            putText(b.col + padCol - 1, b.row, label, on ? CWHITE : settings.fgcolor, on ? CGREEN : settings.bgcolor);
        }
        if (padType == NESPAD_TYPE_UNKNOWN && (active == CT_SRC_GPIO1 || active == CT_SRC_GPIO2))
        {
            // Names shown are the NES ones; a SNES pad renames B/Y and lights
            // A/X/L/R as soon as one of those four is pressed.
            const char *note = "Press A,X,L,R to detect a SNES pad";
            putText(centerColClamped(strlen(note)), 10, note, settings.fgcolor, settings.bgcolor);
        }

        putText(1, 11, "Sources:", settings.fgcolor, settings.bgcolor);
        int row = 12;
#if NES_PIN_CLK != -1
        ctDrawSourceRow(row++, CT_SRC_GPIO1, active,
                        nespad_padtype[0] == NESPAD_TYPE_MOUSE ? ctPadTypeName(NESPAD_TYPE_MOUSE)
                        : seen[CT_SRC_GPIO1]                   ? "input seen"
                                                               : "no input");
#endif
#if NES_PIN_CLK_1 != -1
        ctDrawSourceRow(row++, CT_SRC_GPIO2, active,
                        nespad_padtype[1] == NESPAD_TYPE_MOUSE ? ctPadTypeName(NESPAD_TYPE_MOUSE)
                        : seen[CT_SRC_GPIO2]                   ? "input seen"
                                                               : "no input");
#endif
        ctDrawSourceRow(row++, CT_SRC_USB1, active, ctUsbStatus(0));
        ctDrawSourceRow(row++, CT_SRC_USB2, active, ctUsbStatus(1));
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
        ctDrawSourceRow(row++, CT_SRC_WII, active, wiipad_is_connected() ? "connected" : "not detected");
#endif
#if FRENS_GPIO_GAMEPAD
        ctDrawSourceRow(row++, CT_SRC_BOARD, active, ctBoardButtons);
#endif

        if (active == CT_SRC_GPIO1 || active == CT_SRC_GPIO2)
        {
            // The 16 bits as they came off the data line: what the pad sent us,
            // before any interpretation. Tells a NES pad (top digit F) from a
            // SNES pad, and shows whether a button reaches us at all.
            snprintf(line, sizeof(line), "Sent by pad: %04X hex (1 = pressed)",
                     nespad_raw_ext[active - CT_SRC_GPIO1]);
            putText(1, 18, line, settings.fgcolor, settings.bgcolor);
        }
#if NESPAD_SNES_MOUSE && NES_PIN_CLK != -1
        // A SNES Mouse is not a pad, so it never becomes the tested source.
        // Show its buttons and where its motion has added up to instead:
        // moving right and down counts up.
        for (int i = 0; i < 2; i++)
        {
            if (nespad_padtype[i] != NESPAD_TYPE_MOUSE)
            {
                mousePos[i][0] = mousePos[i][1] = 0;
                continue;
            }
            mousePos[i][0] += nespad_mouse[i].dx;
            mousePos[i][1] += nespad_mouse[i].dy;
            nespad_mouse[i].dx = nespad_mouse[i].dy = 0;
            snprintf(line, sizeof(line), "GPIO%d mouse: %c %c X:%+05d Y:%+05d", i + 1,
                     (nespad_mouse[i].buttons & 1) ? 'L' : '-', (nespad_mouse[i].buttons & 2) ? 'R' : '-',
                     (int)mousePos[i][0], (int)mousePos[i][1]);
            line[SCREEN_COLS - 1] = '\0'; // drawn at col 1; putText does not clip at end of row
            putText(1, 20 + i, line, settings.fgcolor, settings.bgcolor);
        }
#endif

        const char *hint = "Hold SELECT+UP 2 sec to exit";
        putText(centerColClamped(strlen(hint)), 26, hint, settings.fgcolor, settings.bgcolor);
        if (holdFrames > 0)
        {
            int filled = holdFrames / (exitHoldFrames / 20); // bar has 20 cells
            line[0] = '[';
            memset(line + 1, '-', 20);
            line[21] = ']';
            line[22] = '\0';
            putText(9, 27, line, settings.fgcolor, settings.bgcolor);
            if (filled > 0)
            {
                memset(line, '#', filled);
                line[filled] = '\0';
                putText(10, 27, line, CWHITE, CGREEN);
            }
        }

        drawAllLines(-1);
        Menu_LoadFrame();
    }
    // Wait for every source to read released before returning, so the held
    // SELECT cannot edge-trigger the settings menu's jump-to-SAVE shortcut.
    uint16_t merged;
    do
    {
        drawAllLines(-1);
        Menu_LoadFrame();
        merged = ctSampleSources(cur);
    } while (merged != 0);
}

#if FRENS_USB_MSC
static void showLoadingScreen(const char *message, int framesToWait); // defined below

#if FRENS_GFX_MENU
static void __attribute__((noinline)) gfxUsbDrive(bool mounted, bool asleep, int step, const char *button)
{
    using U = MenuGfx::UsbDrive;
    char keys[24];
    snprintf(keys, sizeof(keys), "%s Exit", button);
    U u = {mounted ? asleep ? U::ASLEEP : U::MOUNTED : U::WAITING, step, nullptr, nullptr, nullptr, keys};
    u.status = asleep ? "The computer is asleep" : mounted ? "The SD card is on your computer" : "Waiting for the computer...";
    u.text = mounted ? "Copy or delete files, then eject the drive on your computer." : "Connect the USB port to a PC.";
#if !CFG_TUH_RPI_PIO_USB
    u.note = "USB controllers are off for now";
#endif
    int x0, y0, x1, y1;
    MenuGfx::settingsBox(x0, y0, x1, y1);
    gfxBox(x0, y0, x1, y1);
    MenuGfx::drawUsbDrive(u, gfxPaint());
}
#endif

// USB drive mode: hand the SD card to a PC as a mass storage device and sit
// here until the host lets go or the user presses B. Rom browser only - the
// settings menu never offers this entry when it was opened from a game.
//
// Nothing in this loop may touch FatFs: Frens::usbMscBegin() unmounted the
// volume and the host owns the filesystem until Frens::usbMscEnd() puts it
// back. Returns true when the host wrote to the card, so the caller can make
// the browser re-read the directory.
static bool showUsbDriveScreen()
{
    // Long enough for a PC to notice and enumerate a new device, short enough
    // that a board with no other input is never stuck here. Needed because on
    // boards without PIO USB the host stack is down while we are mounted, and
    // HW_CONFIG 10 has no NES port either, so B is not always reachable.
    constexpr uint32_t noHostTimeoutMs = 20000;
    char buttonLabel1[10], buttonLabel2[10];
    char line[MAX_SCREEN_COLS + 1];
    DWORD pad;

    waitForNoButtonPress(); // absorb the A press that opened the screen
    // Before any screen is drawn: the warning below prints these, and an
    // uninitialised buffer there showed a bare ": continue : back".
    getButtonLabels(buttonLabel1, buttonLabel2);

#if FRENS_GFX_MENU
    const bool gfx = Frens::Video::fbActive(); // a panel, with the rom browser around it
    int shown = -1;
#else
    constexpr bool gfx = false;
#endif
    if (!gfx)
    {
        ClearScreen(settings.bgcolor);
        drawAllLines(-1);
        Menu_LoadFrame();
    }

#if FRENS_VIDEO_PICODVI
    // Line-buffer DVI (no framebuffer, i.e. RP2040): core0 has to hand the DVI
    // driver a scanline every 63.5us and only five line buffers of slack, about
    // 317us. A single 512-byte SD read costs roughly 205us and the host reads
    // in bursts, so the picture collapses into TMDS error symbols - a red field
    // with the image rolling through it - for as long as the PC is busy. There
    // is no way to serve both from one core, so offer to switch the display off
    // instead of showing a broken one.
    const bool blackout = !Frens::isFrameBufferUsed();
    if (blackout)
    {
        ClearScreen(settings.bgcolor);
        const char *w0 = "-- USB Drive Mode --";
        const char *w1 = "This board cannot drive the screen";
        const char *w2 = "while the card is on your computer.";
        const char *w3 = "The screen goes black until you finish.";
        putText(centerColClamped(strlen(w0)), 0, w0, settings.fgcolor, settings.bgcolor);
        putText(centerColClamped(strlen(w1)), 5, w1, settings.fgcolor, settings.bgcolor);
        putText(centerColClamped(strlen(w2)), 6, w2, settings.fgcolor, settings.bgcolor);
        putText(centerColClamped(strlen(w3)), 8, w3, settings.fgcolor, settings.bgcolor);
        // How to get out, shown here because once the screen is black this is
        // the only instruction the user will have had.
        const char *w4 = "When you are done, eject the drive";
        putText(centerColClamped(strlen(w4)), 12, w4, settings.fgcolor, settings.bgcolor);
        snprintf(line, sizeof(line), "on your computer, or press %s.", buttonLabel2);
        putText(centerColClamped(strlen(line)), 13, line, settings.fgcolor, settings.bgcolor);
        const char *w5 = "The console then restarts.";
        putText(centerColClamped(strlen(w5)), 15, w5, settings.fgcolor, settings.bgcolor);
        snprintf(line, sizeof(line), "%s: continue    %s: back", buttonLabel1, buttonLabel2);
        putText(centerColClamped(strlen(line)), 19, line, settings.fgcolor, settings.bgcolor);

        while (true)
        {
            drawAllLines(-1);
            Menu_LoadFrame();
            RomSelect_PadState(&pad);
            if (pad & B)
            {
                return false; // cancelled, nothing touched yet
            }
            if (pad & A)
            {
                break;
            }
        }
        waitForNoButtonPress();
        // Stop the serialisers and idle core1. One-way - we reboot on the way
        // out - so nothing has to put the display back together afterwards.
        Frens::parkDisplayCore1();
    }
#else
    const bool blackout = false;
#endif

    if (!Frens::usbMscBegin())
    {
        if (!blackout)
        {
            showMessageBox("Cannot read SD card", CRED, "USB drive mode unavailable");
        }
        return false;
    }

    uint32_t started = Frens::time_ms();
    bool done = false;

    while (!done)
    {
        if (blackout)
        {
            // Display is off and core1 is idle, so there is nothing to draw and
            // nothing to starve: pump USB flat out and only glance at the pad.
            // The GPIO controller port still works (it is PIO on core0); USB
            // pads do not, the host stack having given the port to the device.
            for (int i = 0; i < 256; ++i)
            {
                Frens::usbMscTask();
            }
#if NES_PIN_CLK != -1
            nespad_read_start();
            nespad_read_finish();
#endif
            RomSelect_PadState(&pad);
            if (pad & B)
            {
                done = true;
            }
            else if (Frens::usbMscEverConnected())
            {
                done = !Frens::usbMscHostConnected();
            }
            else if (Frens::time_ms() - started > noHostTimeoutMs)
            {
                done = true;
            }
            continue;
        }

        bool mounted = Frens::usbMscHostConnected();

#if FRENS_GFX_MENU
        if (gfx)
        {
            // Drawn when it changes only: the time goes to USB
            const int step = mounted ? 0 : (Frens::time_ms() - started) / 400 % 4;
            const int now = mounted ? 4 + Frens::usbMscHostSuspended() : step;
            if (now != shown)
                gfxUsbDrive(mounted, now == 5, step, buttonLabel2);
            shown = now;
        }
        else
#endif
        {
            ClearScreen(settings.bgcolor);
            const char *title = "-- USB Drive Mode --";
            putText(centerColClamped(strlen(title)), 0, title, settings.fgcolor, settings.bgcolor);

            if (mounted)
            {
                const char *l1 = Frens::usbMscHostSuspended()
                                     ? "SD card is mounted (computer asleep)."
                                     : "SD card is mounted on your computer.";
                const char *l2 = "Copy or delete files, then eject the";
                const char *l3 = "drive on your computer.";
                putText(centerColClamped(strlen(l1)), 8, l1, settings.fgcolor, settings.bgcolor);
                putText(centerColClamped(strlen(l2)), 10, l2, settings.fgcolor, settings.bgcolor);
                putText(centerColClamped(strlen(l3)), 11, l3, settings.fgcolor, settings.bgcolor);
            }
            else
            {
                const char *l1 = "Connect the USB port to a computer.";
                const char *l2 = "Waiting for the computer...";
                putText(centerColClamped(strlen(l1)), 8, l1, settings.fgcolor, settings.bgcolor);
                putText(centerColClamped(strlen(l2)), 10, l2, settings.fgcolor, settings.bgcolor);
            }

            snprintf(line, sizeof(line), "Eject on the computer, or press %s.", buttonLabel2);
            putText(centerColClamped(strlen(line)), 15, line, settings.fgcolor, settings.bgcolor);
#if !CFG_TUH_RPI_PIO_USB
            const char *warn = "USB controllers are off until you exit.";
            putText(centerColClamped(strlen(warn)), 17, warn, settings.fgcolor, settings.bgcolor);
#endif

            // Repaint with the device stack pumped between scanlines. On the
            // line-buffer video path drawline() blocks waiting for a free buffer,
            // so that loop is where the frame's idle time actually is; pumping
            // here keeps transfers moving without disturbing frame pacing.
#if MENU_STREAM
            menuShow(-1, 0, 0, nullptr, 0, 0, Frens::usbMscTask);
#else
            for (int lineNr = 0; lineNr < 240; ++lineNr)
            {
                drawline(lineNr, -1);
                Frens::usbMscTask();
            }
#endif
        }
        // On the framebuffer paths drawing is nearly free and the wait sits in
        // Menu_LoadFrame() instead, which would cap tud_task() at 60 calls a
        // second and throttle the transfer to a crawl. Spend that time on USB.
        absolute_time_t until = make_timeout_time_ms(gfx ? 12 : 8); // without the lines above there is more of it
        while (!time_reached(until))
        {
            Frens::usbMscTask();
        }
        // Safe with the host torn down: tuh_task() returns at once when the
        // host stack is not initialised.
        Menu_LoadFrame();

        RomSelect_PadState(&pad);
        if (pad & B)
        {
            done = true;
        }
        else if (Frens::usbMscEverConnected())
        {
            // A computer had the drive; leave the moment it lets go. A bus
            // suspend does not count as letting go, so a sleeping host does
            // not drop us out mid-copy.
            done = !Frens::usbMscHostConnected();
        }
        else if (Frens::time_ms() - started > noHostTimeoutMs)
        {
            done = true; // no computer on the other end
        }
    }

    bool wrote = Frens::usbMscMediaDirty();
    Frens::usbMscEnd();

    if (Frens::usbMscNeedsRebootOnExit())
    {
        // Boards without PIO USB cannot leave USB drive mode cleanly: handing
        // rhport 0 back to the USB host forces a tud_deinit() that leaks two
        // hardware spinlocks TinyUSB never frees, and only eight are claimable
        // in total. Rebooting costs a couple of seconds, rebuilds the USB host
        // and the FatFs mount from scratch, and re-reads the card the PC just
        // wrote to - which is what we would be doing on the way out anyway.
        showLoadingScreen("Restarting", 60);
        Frens::resetWifi();
        // watchdog_reboot(), not watchdog_enable(): watchdog_enable() stamps
        // scratch[4] with the SDK magic that watchdog_enable_caused_reboot()
        // looks for, which is how menu() tells the emulator "a rom was picked,
        // flash it and start it" (FrensHelpers.cpp initAll). Rebooting that
        // way out of USB drive mode made the next boot call flashrom() on a
        // stale path and report "Not a NES rom file". watchdog_reboot(0,0,0)
        // clears that magic, so this comes back up in the rom browser - the
        // same thing rebootToBootloader() relies on.
        watchdog_reboot(0, 0, 0);
        while (1)
        {
            tight_loop_contents();
        }
    }

    if (!gfx)
    {
        ClearScreen(settings.bgcolor);
        drawAllLines(-1);
        Menu_LoadFrame();
    }
    waitForNoButtonPress(); // do not let the exit press fall through to the menu
    return wrote;
}
#endif // FRENS_USB_MSC

void DisplayFatalError(char *error)
{
    while (true)
    {
        showMessageBox("Fatal error:", CRED, error, "Please correct and restart.");
    }
}

#if FRENS_GFX_MENU
static menuclick::Click s_click;
static bool s_splashSound = false; // the splash screen hands over the sound itself
static int8_t s_clicksPreview = -1; // the settings menu: the choice before it is saved, or -1

// What HDMI gets as silence: noise of at most 2 of 32768, which cannot be heard. Speakers behind
// a TV (optical) can mute themselves on pure zeros, and wake up too late for a click of 6 ms.
static inline __attribute__((always_inline)) int gfxQuiet()
{
    static uint16_t lfsr = 1;
    lfsr = lfsr >> 1 ^ (-(lfsr & 1) & 0xB400);
    return lfsr % 5 - 2;
}

// The tune goes where a game's sound goes. Without a tune: a click, or silence
static void gfxPlayTune(introtune::Tune *tune)
{
    const auto next = [tune]() __attribute__((always_inline)) -> int16_t { return tune ? tune->nextSample() : s_click.nextSample(); };
    if (!settings.flags.audioEnabled)
        return;
#if EXT_AUDIO_IS_ENABLED
    if (settings.flags.useExtAudio || Frens::isHeadPhoneJackConnected())
    {
#if USE_SPI_AUDIO
        int n = volumetune::RATE / 60;
#else
        int n = EXT_AUDIO_GET_FREE();
#endif
        for (n = n < 2048 ? n : 2048; n > 0; n--)
        {
            const int16_t s = next();
            EXT_AUDIO_ENQUEUE_SAMPLE(s, s);
        }
        return;
    }
#endif
#if FRENS_LCD && !EXT_AUDIO_IS_ENABLED && PWM_AUDIO_IS_ENABLED
#if PWM_AUDIO_PIN_R < 0
    // A click by itself, at once: the speaker gets no duty cycle between the clicks. Silence would
    // hold it at half, which hums softly.
    if (!tune)
    {
        while (!s_click.done())
            pwm_audio_push_level(s_click.nextLevel());
        pwm_audio_play_levels();
        return;
    }
#endif
    // The PWM speaker is the only output (PicoPocket) and audioFreeSamples() does not know its
    // ring: it would hand over more than is played, and pwm_audio_push() drops the rest. Filled
    // to just below the level where that starts, as volumetune.cpp does.
    for (int n = (int)(PWM_AUDIO_RING_FRAMES * 3 / 4 - 32) - (int)pwm_audio_queued_frames(); n > 0; n--)
    {
        const int16_t s = next();
        pwm_audio_push(s, s);
    }
    return;
#endif
    Frens::Video::audioWrite(Frens::Video::audioFreeSamples(),
                             [&](int &l, int &r) __attribute__((always_inline)) { l = r = tune || !s_click.done() ? next() : gfxQuiet(); });
}

static bool gfxClicksOn()
{
    return (s_clicksPreview < 0 ? settings.lcd.menuClicks : s_clicksPreview) && !s_splashSound && !wavplayer::isPlaying() && !volumetune::active();
}

// Once per menu frame (Menu_LoadFrame). Silence between the clicks, as real samples: a TV can
// miss the start of a sound that comes out of nothing.
static void gfxPumpClicks()
{
    if (gfxClicksOn())
        gfxPlayTune(nullptr);
}

static void gfxClick(int buttons)
{
    if (!gfxClicksOn())
        return;
    const bool direction = buttons & (UP | DOWN | LEFT | RIGHT);
    s_click.start(direction);
#if !USE_SPI_AUDIO // which takes a fixed number of samples per frame
    // The other buttons can open a folder or start a game, which keeps the next frame waiting:
    // the click is handed over first, as the output plays what it holds. 6 ms, or no output.
    const absolute_time_t until = make_timeout_time_ms(10);
    while (!direction && !s_click.done() && !time_reached(until))
    {
        gfxPlayTune(nullptr);
        sleep_us(500);
    }
#endif
}

void menuClicks(bool direction, bool button)
{
    if (direction || button)
        gfxClick(button ? A : UP);
    gfxPumpClicks();
}

// A game goes on with an empty sound buffer, as it left it: what the menu put in it is played
// first, at most 35 ms. Otherwise the game would run with a full one and lose samples.
struct GfxSoundDrain
{
    const bool inGame;
    ~GfxSoundDrain()
    {
        const bool fed = gfxClicksOn();
        s_clicksPreview = -1;
        s_click = {};
        if (inGame && fed)
            sleep_ms(40);
    }
};

// TinyUSB waits with this when it finds a controller, up to 450 ms at a time and from tuh_task(),
// so nothing else runs. The sound output holds a few hundredths of a second: without the tune
// being fed here it dropped out on an LCD, where it plays while the controllers are being found.
static introtune::Tune *s_tuneNow = nullptr; // the one playing
extern "C" void tusb_time_delay_ms_api(uint32_t ms) // weak in tusb.c, where it only sleeps
{
    const absolute_time_t until = make_timeout_time_ms(ms);
#if !USE_SPI_AUDIO // which takes a fixed number of samples per frame
    while (s_tuneNow && !time_reached(until))
    {
        gfxPlayTune(s_tuneNow);
        sleep_ms(1);
    }
#endif
    sleep_until(until);
}

// A monitor needs a few seconds before it shows the picture, and is silent until then. It does
// not tell when it is ready; 4 s was chosen by ear on HW_CONFIG 2 (3.5 s was a little early). An LCD is there at once.
#if FRENS_HDMI || FRENS_VIDEO_PICODVI
static constexpr uint64_t INTRO_TUNE_US = 4000 * 1000;
#else
static constexpr uint64_t INTRO_TUNE_US = 0;
#endif

static void gfxSplashScreen()
{
    char version[30];
    MenuGfx::Splash page = {};
    splashPage(page);
    page.version = getVersionString(version, sizeof(version), true);
    MenuGfx::drawSplash(page, 0);
    const uint64_t shown = time_us_64();
    MenuGfx::ClipState clip = {};
    s_gfxClear = true;
    introtune::Tune tune;
    const bool tuneOn = !settings.lcd.menuNoTune;
    s_splashSound = tuneOn;
    bool playing = false;
    uint64_t start = 0; // of the tune and the animation
    int drawn = 0;      // the last tick
    DWORD pad = 0;
    for (int frames = 0; frames < 1000 && !pad; frames++)
    {
        Menu_LoadFrame();
        MenuGfx::drawClip(page, clip, (uint32_t)(time_us_64() - shown));
        if (!start && Frens::videoRunningUs() >= INTRO_TUNE_US)
            start = time_us_64();
        if (start)
        {
            // All of the text once when the firework is over: a controller that connects can take
            // some frames, and the last sparks would stay
            const int tick = (int)((time_us_64() - start) * 60 / 1000000);
            MenuGfx::drawSplash(page, tick, drawn <= MenuGfx::SPLASH_FRAMES && tick > MenuGfx::SPLASH_FRAMES ? MenuGfx::SplashPart::TEXT : MenuGfx::SplashPart::MOVING);
            drawn = tick;
        }
        playing = tuneOn && start;
        s_tuneNow = playing ? &tune : nullptr;
        // Silence until then, as real samples: the silence the HSTX driver sends by itself has no
        // channel status, and a strict TV may keep its sound off until it gets that.
        if (tuneOn)
            gfxPlayTune(playing ? &tune : nullptr);
        RomSelect_PadState(&pad);
    }
    // Cut short by a button: a quick fade, before the rom list keeps the CPU busy
    tune.release();
    for (int frames = 0; frames < 6 && playing && !tune.done(); frames++)
    {
        Menu_LoadFrame();
        gfxPlayTune(&tune);
    }
    s_tuneNow = nullptr;
    s_splashSound = false;
}
#endif

void showSplashScreen()
{
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
    {
        // Not open yet in an application without a rom browser
        const bool open = MenuGfx::isOpen();
        if (!open)
            gfxLayout(settings.lcd.menuTheme);
        gfxSplashScreen();
        if (!open)
            MenuGfx::end();
        return;
    }
#endif
    DWORD PAD1_Latch;
    // Every emulator lays its splash out for all 30 rows. Its text already stays off the
    // edges; only the colored border is drawn there.
    menuApplyOverscan(0);
    splash();
    {
        char versionStr[30];
        getVersionString(versionStr, sizeof(versionStr), true);
        putText(SCREEN_COLS - strlen(versionStr) - 2, SCREEN_ROWS - 2, versionStr, DEFAULT_FGCOLOR, DEFAULT_BGCOLOR);
    }
    int startFrame = -1;
    while (true)
    {
        DrawScreen(-1);
        auto frameCount = Menu_LoadFrame();
        if (startFrame == -1)
        {
            startFrame = frameCount;
        }
        RomSelect_PadState(&PAD1_Latch);
        if (PAD1_Latch > 0 || (frameCount - startFrame) > 1000)
        {
            menuApplyOverscan(settings.flags.menuOverscan);
            return;
        }
        if ((frameCount % 30) == 0)
        {
            for (auto i = 0; i < SCREEN_COLS; i++)
            {
                auto col = rand() % 63;
                putText(i, 0, " ", col, col);
                col = rand() % 63;
                putText(i, SCREEN_ROWS - 1, " ", col, col);
            }
            for (auto i = 1; i < SCREEN_ROWS - 1; i++)
            {
                auto col = rand() % 63;
                putText(0, i, " ", col, col);
                col = rand() % 63;
                putText(SCREEN_COLS - 1, i, " ", col, col);
            }
        }
    }
}

void screenSaverWithBlocks()
{
    DWORD PAD1_Latch;
    WORD frameCount;
    while (true)
    {
        frameCount = Menu_LoadFrame();
        DrawScreen(-1);
        RomSelect_PadState(&PAD1_Latch);
        if (PAD1_Latch > 0)
        {
            return;
        }
        if ((frameCount % 3) == 0)
        {
            auto color = rand() % 63;
            auto row = rand() % SCREEN_ROWS;
            auto column = rand() % SCREEN_COLS;
            putText(column, row, " ", color, color);
        }
    }
}

void screenSaverWithArt(bool showdefault = false)
{
    DWORD PAD1_Latch;
    WORD frameCount = 0;

    char fld;
    char *PATH = nullptr;
    char *CHOSEN = nullptr;
    FIL fil;
    FRESULT fr;
    uint8_t *buffer = nullptr;
    bool first = true;
    int16_t width = 0, height = 0;
    uint16_t *imagebuffer = nullptr;
    int imagex = 0;
    int imagey = 0;
    PATH = (char *)Frens::f_malloc(FF_MAX_LFN + 1);
    CHOSEN = (char *)Frens::f_malloc(FF_MAX_LFN + 1);
    // set speed
    int dx = 1; // (rand() % 2) + 1;
    int dy = 1; // (rand() % 2) + 1;
    // set direction
    if (rand() % 2)
        dx = -dx;
    if (rand() % 2)
        dy = -dy;

    while (true)
    {

        // choose new file every 60 * 20 frames
        if (first || (frameCount % (60 * 20)) == 0)
        {
            if (buffer)
            {
                menuHideImage();
                Frens::f_free(buffer);
                buffer = nullptr;
            }
            ClearScreen(settings.bgcolor);
            fr = FR_DENIED;
            // A picture that does not fit in the memory is skipped for another one
            for (int tries = 0; !showdefault && tries < 8; tries++)
            {
                fld = (char)(rand() % 16);
                snprintf(PATH, (FF_MAX_LFN + 1) * sizeof(char), "/metadata/%s/images/160/%X", FrensSettings::getEmulatorTypeString(), fld);
                printf("Scanning random folder: %s\n", PATH);
                fr = Frens::pick_random_file_fullpath(PATH, CHOSEN, (FF_MAX_LFN + 1) * sizeof(char));
                if (fr != FR_OK)
                    break;
                fr = f_open(&fil, CHOSEN, FA_READ);
                if (fr != FR_OK)
                {
                    printf("Error opening %s: %d\n", CHOSEN, fr);
                    printf("Loading built-in screensaver image\n");
                    break;
                }
                if (Frens::fitsInMemory(f_size(&fil)))
                    break;
                printf("Skipping %s: %u bytes do not fit in the memory\n", CHOSEN, (unsigned)f_size(&fil));
                f_close(&fil);
                fr = FR_DENIED;
            }
            if (fr == FR_OK)
            {
                const FSIZE_t fsize = f_size(&fil);
                buffer = (uint8_t *)Frens::f_malloc(fsize);
                size_t r;
                fr = f_read(&fil, buffer, fsize, &r);
                if (fr != FR_OK || r != fsize)
                {
                    printf("Error reading %s: %d, read %u bytes, expected %u bytes\n", CHOSEN, fr, (unsigned)r, (unsigned)fsize);
                    menuHideImage();
                    Frens::f_free(buffer);
                    buffer = nullptr;
                }
                f_close(&fil);
            }
            if (fr != FR_OK || buffer == nullptr)
            {
                buffer = (uint8_t *)Frens::f_malloc(DEFAULT_SS_LEN);
                memcpy(buffer, DEFAULT_SS, DEFAULT_SS_LEN);
            }
            // first two bytes of buffer is width
            width = buffer ? *((uint16_t *)buffer) : 0;
            // next two bytes is height
            height = buffer ? *((uint16_t *)(buffer + 2)) : 0;
            if (width <= 0 || width > SCREENWIDTH || height <= 0 || height > SCREENHEIGHT)
            {
                printf("Invalid image size: %d x %d pixels\n", width, height);
                menuHideImage();
                Frens::f_free(buffer);
                buffer = nullptr;
                Frens::f_free(PATH);
                PATH = nullptr;
                Frens::f_free(CHOSEN);
                CHOSEN = nullptr;
                return; // avoid endless loop of invalid images
            }
            imagebuffer = buffer ? (uint16_t *)(buffer + 4) : nullptr;
            if (first)
            {
                // if first time, set imagex and imagey to random position
                imagex = rand() % (SCREENWIDTH - width + 1);
                imagey = rand() % (SCREENHEIGHT - height + 1);
            }
            first = false;
        }
        Menu_LoadFrame();
        frameCount++;
        DrawScreen(-1, width, height, imagebuffer, imagex, imagey);
        RomSelect_PadState(&PAD1_Latch);
        if (PAD1_Latch > 0)
        {
            if (buffer)
            {
                menuHideImage();
                Frens::f_free(buffer);
                buffer = nullptr;
                Frens::f_free(PATH);
                PATH = nullptr;
                Frens::f_free(CHOSEN);
                CHOSEN = nullptr;
            }
            srand(get_rand_32()); // Seed the random number generator for screensaver
            return;
        }
        if (frameCount % 2 == 0)
        {
            imagex += dx;
            imagey += dy;

            if (imagex <= 0)
            {
                imagex = 0;
                dx = -dx; // reverse direction
            }
            else if (imagex >= SCREENWIDTH - width)
            {
                imagex = SCREENWIDTH - width;
                dx = -dx; // reverse direction
            }

            if (imagey <= 0)
            {
                imagey = 0;
                dy = -dy; // reverse direction
            }
            else if (imagey >= SCREENHEIGHT - height)
            {
                imagey = SCREENHEIGHT - height;
                dy = -dy; // reverse direction
            }
        }
    }
}

void screenSaver()
{
#if 0
    if (artworkEnabled)
    {
        screenSaverWithArt();
    }
    else
    {
        screenSaverWithBlocks();
    }
#endif
#if PICO_RP2350
    if (!wavplayer::isPlaying())
    {
#endif
        screenSaverWithArt(!isArtWorkEnabled());
#if PICO_RP2350
    }
#endif
}

// #define ARTFILE "/ART/output_RGB555.raw"
// #define ARTFILERGB "/ART/output_RGB555.rgb"

#define DESC_SIZE 1024
// The first word of text that putText(), which wraps it at cols, does not get into this many
// rows, or nullptr when all of it fits.
static char *firstWordCut(char *text, int cols, int rows)
{
    int x = 0, y = 0;
    while (*text)
    {
        int len = 0;
        while (text[len] && !isspace(text[len]))
            len++;
        if (x && x + len > cols)
        {
            x = 0;
            y++;
        }
        if (y >= rows || (y == rows - 1 && x + len > cols))
            return text;
        text += len;
        x += len;
        if (*text)
        {
            while (isspace(*text))
                text++;
            if (++x >= cols)
            {
                x = 0;
                y++;
            }
        }
    }
    return nullptr;
}

// Shortens text to this many rows, with three dots at its end
static void shortenText(char *text, int cols, int rows)
{
    char *end;
    while ((end = firstWordCut(text, cols, rows)) != nullptr && end > text)
    {
        // The dots replace the word before the first one that does not fit, unless they fit behind it
        while (end > text && isspace(end[-1]))
            end--;
        char *word = end;
        while (word > text && !isspace(word[-1]))
            word--;
        strcpy(end, "...");
        if (firstWordCut(text, cols, rows) == nullptr || word == text)
            return;
        while (word > text && isspace(word[-1]))
            word--;
        strcpy(word, "...");
    }
}

/// @brief Show artwork for a given game
/// @param crc The CRC32 checksum of the game
/// @return 0: Do nothing, 1: start game, 2: start screensaver
int showartwork(uint32_t crc, FSIZE_t romsize)
{
    char info[MAX_SCREEN_COLS + 1];
    char gamename[64];
    char releaseDate[16]; // 19900212T000000
    char developer[64];   // Nintendo
    char genre[64];       // Platform-Platform / Run & Jump
    char rating[4];       // 0.0 0.1 0.2 - 1.0
    char players[4];      // 1-2 players
    char CRC[9];
    char *desc = (char *)Frens::f_malloc(DESC_SIZE); // preserve stack
    char *PATH = (char *)Frens::f_malloc(FF_MAX_LFN + 1);
    int stars = -1;
    int startGame = 0;
    char buttonLabel1[2];
    char buttonLabel2[2];

    getButtonLabels(buttonLabel1, buttonLabel2);

    // bool startscreensaver = false;
    FIL fil;
    FRESULT fr;
    uint8_t *buffer = nullptr;
    char *metadatabuffer = nullptr;
    snprintf(CRC, sizeof(CRC), "%08X", crc);
    // open the file with metadata info
    snprintf(PATH, (FF_MAX_LFN + 1) * sizeof(char), METADDATAFILE, FrensSettings::getEmulatorTypeString(), CRC[0], CRC);
    fr = f_open(&fil, PATH, FA_READ);
    if (fr == FR_OK)
    {
        auto fsize = f_size(&fil);
        printf("Reading %s, size: %u bytes\n", PATH, (unsigned)fsize);
        metadatabuffer = (char *)Frens::f_malloc(fsize + 1);
        size_t r;
        fr = f_read(&fil, metadatabuffer, fsize, &r);
        if (fr != FR_OK || r != fsize)
        {
            printf("Error reading %s: %d, read %d bytes\n", PATH, fr, r);
            Frens::f_free(metadatabuffer);
            metadatabuffer = nullptr;
        }
        else
            metadatabuffer[fsize] = '\0';
        f_close(&fil);
    }
    else
    {
        printf("Error opening %s: %d\n", PATH, fr);
        metadatabuffer = nullptr;
    }

    // open the image, after the texts: it is skipped when it does not fit beside them
    snprintf(PATH, (FF_MAX_LFN + 1) * sizeof(char), ARTWORKFILE, FrensSettings::getEmulatorTypeString(), 160, CRC[0], CRC);
    fr = f_open(&fil, PATH, FA_READ);
    FSIZE_t fsize;
    if (fr == FR_OK)
    {
        fsize = f_size(&fil);
        // printf("Reading %s, size: %u bytes\n", PATH, (unsigned)fsize);
        if (Frens::fitsInMemory(fsize + DESC_SIZE + 4)) // the start of the description follows
        {
            buffer = (uint8_t *)Frens::f_malloc(fsize);
            size_t r;
            fr = f_read(&fil, buffer, fsize, &r);
            if (fr != FR_OK || r != fsize)
            {
                printf("Error reading %s: %d, read %d bytes\n", PATH, fr, r);
                menuHideImage();
                Frens::f_free(buffer);
                buffer = nullptr;
            }
        }
        else // the texts are shown without the picture
            printf("Skipping %s: %u bytes do not fit in the memory\n", PATH, (unsigned)fsize);

        f_close(&fil);
    }
    else
    {
        printf("Error opening %s: %d\n", PATH, fr);
    }
    // first two bytes of buffer is width
    int16_t width = buffer ? *((uint16_t *)buffer) : 0;
    // next two bytes is height
    int16_t height = buffer ? *((uint16_t *)(buffer + 2)) : 0;
    uint16_t *imagebuffer = buffer ? (uint16_t *)(buffer + 4) : nullptr;
    printf("Image size: %d x %d pixels\n", width, height);
    if (!metadatabuffer && !buffer)
    {
        // no metadata and no image, nothing to show
        printf("No metadata or image found for CRC: %s\n", CRC);
        Frens::f_free(PATH);
        Frens::f_free(desc);
        if (buffer)
        {
            menuHideImage();
            Frens::f_free(buffer);
            buffer = nullptr;
        }
        return false;
    }
    gamename[0] = desc[0] = releaseDate[0] = developer[0] = genre[0] = rating[0] = players[0] = '\0';
    // extract the tags:
    if (metadatabuffer)
    {
        Frens::get_tag_text(metadatabuffer, "name", gamename, sizeof(gamename));
        Frens::get_tag_text(metadatabuffer, "releasedate", releaseDate, sizeof(releaseDate));
        Frens::get_tag_text(metadatabuffer, "developer", developer, sizeof(developer));
        Frens::get_tag_text(metadatabuffer, "genre", genre, sizeof(genre));
        Frens::get_tag_text(metadatabuffer, "desc", desc, DESC_SIZE * sizeof(char));
        Frens::get_tag_text(metadatabuffer, "rating", rating, sizeof(rating));
        Frens::get_tag_text(metadatabuffer, "players", players, sizeof(players));
#if 0
        printf("Game name: %s\n", gamename);
        printf("Release date: %s\n", releaseDate);
        printf("Developer: %s\n", developer);
        printf("Genre: %s\n", genre);
        printf("Rating: %s\n", rating);
        printf("Players: %s\n", players);
        printf("Description: %s\n", desc);
#endif
        stars = (int)(rating[0] - '0') * 10 + (int)(rating[2] - '0'); // convert first character to int
        if (stars < 0 || stars > 10)
        {
            stars = -1; // invalid rating
        }
    }
    DWORD PAD1_Latch;
    ClearScreen(settings.bgcolor);
    DrawScreen(-1);
    Menu_LoadFrame();
    // convert releasedate which is in the form of 19851117T000000
    // to a string MM-YYYY, If firstdigit of month is zero replace with space
    if (strlen(releaseDate) >= 8)
    {
        snprintf(info, sizeof(info), "%c%c-%c%c%c%c", releaseDate[4], releaseDate[5], releaseDate[0], releaseDate[1], releaseDate[2], releaseDate[3]);
    }
    else
    {
        info[0] = '\0';
    }
    // printf("Release date: %s\n", releaseDate);
    // The start of the description; SELECT shows all of it
    const int descRow = 20; // below the picture and the texts beside it
    char *start = (char *)Frens::f_malloc(DESC_SIZE + 4);
    strcpy(start, desc);
    shortenText(start, SCREEN_COLS, SCREEN_ROWS - descRow);
    putText(0, descRow, start, settings.fgcolor, settings.bgcolor, true);
    Frens::f_free(start);
    auto firstCharColumnIndex = ((width % SCREENWIDTH) / FONT_CHAR_WIDTH) + 1;
    putText(firstCharColumnIndex, 0, gamename, settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    putText(firstCharColumnIndex, 3, "Genre:", settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    putText(firstCharColumnIndex + 7, 3, genre, settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex + 7);
    putText(firstCharColumnIndex, 6, "By:", settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    putText(firstCharColumnIndex + 4, 6, developer, settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex + 4);
    putText(firstCharColumnIndex, 8, "Released:", settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    putText(firstCharColumnIndex + 10, 8, info, settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    putText(firstCharColumnIndex, 10, "Player(s):", settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    putText(firstCharColumnIndex + 11, 10, players, settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex + 11);
    if (stars >= 0)
    {
        putText(firstCharColumnIndex, 12, "Rating:", settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
        for (int i = 0; i < (stars >> 1); i++)
        {
            putText(firstCharColumnIndex + 8 + i, 12, "*", settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex + 7 + i);
        }
    }
    int sizeInKB = (int)(romsize / 1024);
    snprintf(info, sizeof(info), "%d KB", sizeInKB);
    putText(firstCharColumnIndex, 14, "Size:", settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    putText(firstCharColumnIndex + 6, 14, info, settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex + 6);
    putText(firstCharColumnIndex, 16, "SELECT: Full description", settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    snprintf(info, sizeof(info), "START or %s: Start game", buttonLabel1);
    putText(firstCharColumnIndex, 17, info, settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    snprintf(info, sizeof(info), "%s: Back to rom list", buttonLabel2);
    putText(firstCharColumnIndex, 18, info, settings.fgcolor, settings.bgcolor, true, firstCharColumnIndex);
    bool skipImage = false;
    int startFrames = -1;
    while (true)
    {
        auto frameCount = Menu_LoadFrame();
        if (startFrames == -1)
        {
            startFrames = frameCount;
        }
        DrawScreen(-1, width, height, (skipImage ? nullptr : imagebuffer));
        RomSelect_PadState(&PAD1_Latch);
        if (PAD1_Latch > 0)
        {
            if ((PAD1_Latch & SELECT) == SELECT)
            {
                // show entire description
                ClearScreen(settings.bgcolor);
                putText(0, 0, desc, settings.fgcolor, settings.bgcolor, true);
                skipImage = true;
                startFrames = frameCount; // reset totalframes to current frame count
                continue;
            }
            if ((PAD1_Latch & START) == START || (PAD1_Latch & A) == A)
            {
                printf("Starting game with CRC: %s\n", CRC);
                startGame = 1;
            }
            break;
        }
        if (frameCount - startFrames > 3600)
        {
            // if no input for 3600 frames, start screensaver
            startGame = 2;
            break;
        }
    }
    if (buffer)
    {
        menuHideImage();
        Frens::f_free(buffer);
    }
    if (metadatabuffer)
    {
        Frens::f_free(metadatabuffer);
    }
    if (desc)
    {
        Frens::f_free(desc);
    }
    if (PATH)
    {
        Frens::f_free(PATH);
    }

    // occupies too much stack and crashes, return from call and let the caller
    // start the screensaver.
    // if (startscreensaver) {
    //     screenSaver();
    // }
    return startGame;
}
static void showLoadingScreen(const char *message = nullptr, int framesToWait = 0)
{
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
    {
        gfxMessage({nullptr, {message ? message : "Loading..."}, 1, false, nullptr});
        do
            Menu_LoadFrame();
        while (framesToWait-- > 0);
        return;
    }
#endif
#if !HSTX
    if (Frens::isFrameBufferUsed())
    {
#else
#if 0
    // try to read .rgb file first
    // RGB colors are stored in 32 bit ARGB format, little endian.
    // If ARGB = 0xFF112233 (fully opaque 0xFF, red=0x11, green=0x22, blue=0x33):
    // Little endian storage (in memory): 33 22 11 FF
    // Note the A-byte is unused, so it is always 0xFF.
    // Resolution must be 320x240 pixels,
    // so the total size of the file must be 307200 bytes (320 * 240 * 4 bytes per pixel).
    FIL fil;
    FRESULT fr;
    int LINES2READ = Frens::isPsramEnabled() ? 240 : 4; // read the entire framebuffer in one go if PSRAM is enabled, otherwise read 4 lines at a time
    int bufferSize = 320 * LINES2READ * sizeof(uint32_t);
    fr = f_open(&fil, ARTFILERGB, FA_READ);
    if (fr == FR_OK)
    {
        if (f_size(&fil) == 307200)
        {
            printf("Reading %s, size: %u bytes\n", ARTFILERGB, (unsigned)f_size(&fil));
            uint32_t *buffer = (uint32_t *)Frens::f_malloc(bufferSize);
            uint16_t *line = hstx_getlineFromFramebuffer(0);
            size_t r;
            for (int j = 0; j < (240 / LINES2READ); j++)
            {
                fr = f_read(&fil, buffer, bufferSize, &r);
                for (int i = 0; i < (int)(bufferSize / sizeof(buffer[0])); i++)
                {
                    *line++ = CC(buffer[i]);
                }
            }
            menuHideImage();
            Frens::f_free(buffer);
            f_close(&fil);
            // sleep_ms(1500);
            return;
        }
        else
        {
            printf("Error: %s is not 320x240 pixels, size: %d bytes\n", ARTFILERGB, f_size(&fil));
            f_close(&fil);
        }
    }
    else
    {
        printf("Error opening %s: %d\n", ARTFILERGB, fr);
    }
    // try to read .raw file which uses 16 bit RGB555 colors. Colrs are stored in little endian.
    // Resolution must be 320x240 pixels,
    // so the total size of the file must be 153600 bytes (320 * 240 * 2 bytes per pixel).
    // If the file is not found, it will  display a text - loading screen.
    fr = f_open(&fil, ARTFILE, FA_READ);
    if (fr == FR_OK)
    {
        if (f_size(&fil) == 153600)
        {
            size_t r;
            fr = f_read(&fil, HSTX_GETFRAMEBUFFER(), 153600, &r);
            f_close(&fil);
            printf("Read %d bytes from %s\n", r, ARTFILE);
            // sleep_ms(1000);
        }
        else
        {
            printf("Error: %s is not 320x240 pixels, size: %d bytes\n", ARTFILE, f_size(&fil));
            f_close(&fil);
        }
        return;
    }
    else
    {
        printf("Error opening %s: %d\n", ARTFILE, fr);
    }
#endif // 0
#endif // HSTX
        ClearScreen(settings.bgcolor);
        if (message)
        {
            putText(SCREEN_COLS / 2 - strlen(message) / 2, SCREEN_ROWS / 2, message, settings.fgcolor, settings.bgcolor);
        }
        else
        {
            putText(SCREEN_COLS / 2 - 5, SCREEN_ROWS / 2, "Loading...", settings.fgcolor, settings.bgcolor);
        }
        while (framesToWait-- > 0)
        {
            Menu_LoadFrame();
            DrawScreen(-1);
        }
        DrawScreen(-1);
        Menu_LoadFrame();
#if !HSTX
    } // Frens::isFrameBufferUsed()
#endif
}

uint32_t GetCRCOfRomFile(char *curdir, char *selectedRomOrFolder, char *rompath, FSIZE_t &romsize)
{
    char fullPath[FF_MAX_LFN];
    uint32_t crc = 0;
    // concatenate the current directory and the selected rom or folder
    // and save it to the global variable selectedRomOrFolder
    if (strlen(curdir) + strlen(selectedRomOrFolder) + 2 > FF_MAX_LFN)
    {
        printf("Path too long: %s/%s\n", curdir, selectedRomOrFolder);
        return 0;
    }
    else
    {
        snprintf(fullPath, FF_MAX_LFN, "%s/%s", curdir, selectedRomOrFolder);
        printf("Full path: %s\n", fullPath);
    }
    crc = compute_crc32(fullPath, crcOffset, romsize);
    if (crc != 0)
    {
        printf("CRC32 Checksum: 0x%08X\n", crc);
    }
    else
    {
        printf("Error computing CRC32 for %s\n", fullPath);
    }
    return crc;
}
uint32_t loadRomInPsRam(char *curdir, char *selectedRomOrFolder, char *rompath, bool &errorInSavingRom)
{
#if PICO_RP2350
    uint32_t crc = 0;
    errorInSavingRom = false;
    // If PSRAM is enabled, we need to copy the rom to PSRAM
    char fullPath[FF_MAX_LFN];
    // concatenate the current directory and the selected rom or folder
    // and save it to the global variable selectedRomOrFolder
    if (strlen(curdir) + strlen(selectedRomOrFolder) + 2 > FF_MAX_LFN)
    {
        snprintf(globalErrorMessage, 40, "Path too long: %s/%s", curdir, selectedRomOrFolder);
        printf("%s\n", globalErrorMessage);
        errorInSavingRom = true;
    }
    else
    {
        snprintf(fullPath, FF_MAX_LFN, "%s/%s", curdir, selectedRomOrFolder);
        printf("Full path: %s\n", fullPath);
        // If there is already a rom loaded in PSRAM, free it
        Frens::f_free((void *)ROM_FILE_ADDR);
        // and load the new rom to PSRAM
        printf("Loading rom to PSRAM: %s\n", fullPath);
        strcpy(rompath, fullPath);

        ROM_FILE_ADDR = (uintptr_t)Frens::flashromtoPsram(fullPath, Frens::romIsByteSwapped(), crc, crcOffset);
    }
    return crc;
#else
    return 0;
#endif
}

// Writes ROMINFOFILE with exactly "<dir>/<name>" - no newline, no terminating
// NUL - which is byte for byte what the previous f_putc loop produced, so an
// older firmware flashed back onto the same card still reads it. flashrom()
// picks it up after the reboot. FIL comes off the heap: the menu call chain
// runs close to PICO_STACK_SIZE.
static bool writeRomInfoFile(const char *dir, const char *name)
{
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    char *path = (char *)Frens::f_malloc(RECENTGAMES_MAXPATH);
    if (!fil || !path)
    {
        snprintf(globalErrorMessage, 40, "Out of memory starting game");
        Frens::f_free(fil);
        Frens::f_free(path);
        return false;
    }
    int len = snprintf(path, RECENTGAMES_MAXPATH, "%s/%s", dir, name);
    bool ok = false;
    printf("Creating %s: %s\n", ROMINFOFILE, path);
    FRESULT fr = f_open(fil, ROMINFOFILE, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr == FR_OK)
    {
        UINT bw = 0;
        ok = (f_write(fil, path, len, &bw) == FR_OK && bw == (UINT)len);
        if (!ok)
        {
            snprintf(globalErrorMessage, 40, "Error writing file %d", fr);
            printf("%s\n", globalErrorMessage);
        }
        f_close(fil);
    }
    else
    {
        printf("Cannot create %s:%d\n", ROMINFOFILE, fr);
        snprintf(globalErrorMessage, 40, "Cannot create %s:%d", ROMINFOFILE, fr);
    }
    Frens::f_free(fil);
    Frens::f_free(path);
    return ok;
}

// Loads the selected rom the way this board needs it: straight into PSRAM, or
// via ROMINFOFILE plus a reboot into flashrom(). dir has no trailing slash,
// name is the bare file name. Returns true when the caller should leave the
// browser loop.
// Extensions the emulator reads from the card itself (menuSetStreamedExtensions)
static const char *s_streamedExtensions = nullptr;
void menuSetStreamedExtensions(const char *extensions) { s_streamedExtensions = extensions; }

static bool isStreamed(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!s_streamedExtensions || !dot)
        return false;
    size_t n = strlen(dot);
    for (const char *p = s_streamedExtensions; *p;)
    {
        while (*p == ' ')
            p++;
        const char *end = p;
        while (*end && *end != ' ')
            end++;
        if ((size_t)(end - p) == n && strncasecmp(p, dot, n) == 0)
            return true;
        p = end;
    }
    return false;
}

static bool startRom(char *dir, char *name, char *rompath)
{
    errorInSavingRom = false;
    skipRebootAfterMenu = false;
    if (isStreamed(name))
    {
        // The emulator opens it from the card: nothing to load, no reboot into flashrom()
        FSIZE_t size = 0;
        uint32_t crc = GetCRCOfRomFile(dir, name, rompath, size);
        snprintf(rompath, FF_MAX_LFN, "%s/%s", dir, name);
        Frens::Recent::add(rompath, FrensSettings::getEmulatorTypeString(), crc, (uint32_t)size);
        skipRebootAfterMenu = true;
        return true;
    }
    if (Frens::isPsramEnabled())
    {
        ErrorMessage[0] = 0;
        loadRomInPsRam(dir, name, rompath, errorInSavingRom);
        // ROM_FILE_ADDR stays 0 both when loading failed and when the file was
        // too large to preload - which for a .cue/.chd disc image is a normal,
        // successful launch that streams from the card. Only the error message
        // tells the two apart: flashromtoPsram sets it on every failure path
        // and leaves it alone for the streamed case.
        if (!errorInSavingRom && ErrorMessage[0] == 0)
        {
            FILINFO *fno = (FILINFO *)Frens::f_malloc(sizeof(FILINFO));
            uint32_t size = 0;
            if (fno && f_stat(rompath, fno) == FR_OK)
            {
                size = (uint32_t)fno->fsize;
            }
            Frens::f_free(fno);
            Frens::Recent::add(rompath, FrensSettings::getEmulatorTypeString(),
                               Frens::getCrcOfLoadedRom(), size);
        }
    }
    else
    {
        // No PSRAM: record the choice and reboot. flashrom() reads the file and
        // either programs the rom into flash or, when the image already there
        // is the one asked for, skips straight to running it. It also adds the
        // game to the recently played list, because the crc it needs is only
        // available while it reads the rom.
        if (!writeRomInfoFile(dir, name))
        {
            printf("startRom: writing %s failed\n", ROMINFOFILE);
            errorInSavingRom = true;
        }
#if START_FLASHED_ROM_WITHOUT_REBOOT
        // Testing shortcut: the rom is already in flash and verified, so there
        // is nothing to program and nothing the reboot has to set up that the
        // PSRAM boards do not already do by returning here. ROMINFOFILE was
        // written above regardless, so a later reset still comes back to this
        // same game. Off by default - see START_FLASHED_ROM_WITHOUT_REBOOT.
        else
        {
            char *fullPath = (char *)Frens::f_malloc(RECENTGAMES_MAXPATH);
            if (fullPath)
            {
                snprintf(fullPath, RECENTGAMES_MAXPATH, "%s/%s", dir, name);
                uint32_t size = 0;
                // romIsByteSwapped() is the best the menu has; flashrom() was
                // handed initAll()'s flag. If a build ever disagrees the check
                // simply fails and we take the normal reboot, never the wrong
                // image.
                if (Frens::isRomAlreadyInFlash(fullPath, Frens::romIsByteSwapped(), &size))
                {
                    printf("Starting %s from flash without rebooting\n", fullPath);
                    strncpy(rompath, fullPath, FF_MAX_LFN - 1);
                    rompath[FF_MAX_LFN - 1] = 0;
                    Frens::Recent::add(fullPath, FrensSettings::getEmulatorTypeString(),
                                       Frens::getCrcOfLoadedRom(), size);
                    skipRebootAfterMenu = true;
                }
            }
            Frens::f_free(fullPath);
        }
#endif
    }
    return !errorInSavingRom;
}

// On Fruit Jam: SNES classic/Pro controller can cause audio DAC initialization to fail
// Show instructions to the user on how to fix this.
void DisplayDacError()
{
    ClearScreen(settings.bgcolor);
    putText(0, 0, "Audio DAC Initialization Error", settings.fgcolor, settings.bgcolor);
    putText(0, 3, "Sound hardware failed to start.", settings.fgcolor, settings.bgcolor);
    putText(0, 4, "Probable cause: SNES Classic/Pro", settings.fgcolor, settings.bgcolor);
    putText(0, 6, "Fix steps:", settings.fgcolor, settings.bgcolor);
    putText(0, 7, "1 Unplug SNES Classic/Pro pad", settings.fgcolor, settings.bgcolor);
    putText(0, 8, "2 Press Reset; wait for menu", settings.fgcolor, settings.bgcolor);
    putText(0, 9, "3 Reconnect the controller", settings.fgcolor, settings.bgcolor);
    putText(0, ENDROW - 1, "To reset:", settings.fgcolor, settings.bgcolor);
    putText(0, ENDROW, "Press Reset on Fruit Jam board", settings.fgcolor, settings.bgcolor);
    while (true)
    {
        auto frameCount = Menu_LoadFrame();
        DrawScreen(-1);
    }
}

void getQuickSavePath(char *path, size_t pathsize)
{
    snprintf(path, pathsize, QUICKSAVEFILEFORMAT, FrensSettings::getEmulatorTypeString(), Frens::getCrcOfLoadedRom(), MAXSAVESTATESLOTS - 1);
}

void getAutoSaveIsConfiguredPath(char *path, size_t pathsize)
{
    snprintf(path, pathsize, AUTOSAVEFILEISCONFIGUREDFORMAT, FrensSettings::getEmulatorTypeString(), Frens::getCrcOfLoadedRom());
}

void getAutoSaveStatePath(char *path, size_t pathsize)
{
    snprintf(path, pathsize, AUTOSAVEFILEFORMAT, FrensSettings::getEmulatorTypeString(), Frens::getCrcOfLoadedRom());
}

void getSaveStatePath(char *path, size_t pathsize, int slot)
{
    snprintf(path, pathsize, SLOTFORMAT, FrensSettings::getEmulatorTypeString(), Frens::getCrcOfLoadedRom(), slot);
}

bool isAutoSaveStateConfigured()
{
    char path[FF_MAX_LFN];
    getAutoSaveIsConfiguredPath(path, sizeof(path));
    return Frens::fileExists(path);
}

// Helper: ensure the directory structure for save states exists.
// Returns true on success, false on failure (and shows a message box).
static bool ensureSaveStateDirectories(uint32_t crc)
{
    FRESULT fr;
    char tmppath[40];

    // /SAVESTATES
    snprintf(tmppath, sizeof(tmppath), "%s", SAVESTATEDIR);
    fr = f_mkdir(tmppath);
    if (fr != FR_OK && fr != FR_EXIST)
    {
        printf("Error creating save state directory: %s (fr=%d)\n", tmppath, fr);
        showMessageBox("Save failed, cannot create folder.", CRED, tmppath);
        return false;
    }
    if (fr == FR_OK)
    {
        printf("Save state base directory created: %s\n", tmppath);
    }
    // /SAVESTATES/<emulator>
    snprintf(tmppath, sizeof(tmppath), "%s/%s", SAVESTATEDIR, FrensSettings::getEmulatorTypeString());

    fr = f_mkdir(tmppath);
    if (fr != FR_OK && fr != FR_EXIST)
    {
        printf("Error creating save state directory: %s (fr=%d)\n", tmppath, fr);
        showMessageBox("Save failed, cannot create folder.", CRED, tmppath);
        return false;
    }
    if (fr == FR_OK)
    {
        printf("Save state emulator directory created: %s\n", tmppath);
    }
    // /SAVESTATES/<emulator>/<CRC>
    snprintf(tmppath, sizeof(tmppath), "%s/%s/%08X", SAVESTATEDIR, FrensSettings::getEmulatorTypeString(), crc);
    fr = f_mkdir(tmppath);
    if (fr != FR_OK && fr != FR_EXIST)
    {
        printf("Error creating save state directory: %s (fr=%d)\n", tmppath, fr);
        showMessageBox("Save failed, cannot create folder.", CRED, tmppath);
        return false;
    }
    if (fr == FR_OK)
    {
        printf("Save state CRC directory created: %s\n", tmppath);
    }

    return true;
}

/// @brief Shows the save state menu
/// @param savestatefunc The function to call to save a state
/// @param loadstatefunc The function to call to load a state
/// @param extraMessage Extra message to display at the bottom of the menu
/// @return false when a save state failed to load. True otherwise.
#if FRENS_GFX_MENU
static const char *gfxDisplayName()
{
#if FRENS_LCD
    return "LCD";
#elif HSTX
    return video_output_get_dvi_mode() ? "DVI" : "HDMI";
#else
    return "HDMI";
#endif
}

// The save states on the panel of the settings. confirm: 1 = overwrite the selected one? 2 =
// delete it?
static void __attribute__((noinline)) gfxSaveStates(const uint8_t *slots, bool autoUsed, bool autoOn, int selected, bool saved, int confirm, const char *extra)
{
    using S = MenuGfx::Setting;
    char name[24], keys[64], open[2], back[2];
    const int autoRow = MAXSAVESTATESLOTS, quickRow = MAXSAVESTATESLOTS - 1;
    const bool used = selected == autoRow ? autoUsed : slots[selected];
    MenuGfx::Settings panel = {};

    getButtonLabels(open, back);
    if (confirm)
        snprintf(keys, sizeof(keys), "%s %s  %s Cancel", open, confirm == 1 ? "Overwrite" : "Delete", back);
    else if (used)
        snprintf(keys, sizeof(keys), "%s Save  %s Back\nSTART Load  %s Delete", open, back, getSelectLabel());
    else
        snprintf(keys, sizeof(keys), "%s Save  %s Back\n", open, back);
    panel.title = "Save states";
    panel.help = confirm == 1            ? "Overwrite this save state?"
                 : confirm == 2          ? "Delete this save state?"
                 : selected == autoRow   ? "LEFT/RIGHT: on or off. Saves when you quit, loads at the next start"
                 : selected == quickRow  ? "In the game: START + DOWN saves it, START + UP loads it"
                                         : extra;
    panel.keys = keys;
    panel.count = autoRow + 1;
    panel.selected = selected;
    panel.button = MenuGfx::NO_BUTTONS;
    panel.warn = confirm != 0;
    panel.rows = MenuGfx::settingsRows(panel);
    gfxPanel(panel);
    for (int i = 0; i <= autoRow; i++)
    {
        const char *state = i == selected && saved ? "Saved" : (i == autoRow ? autoUsed : slots[i]) ? "Used" : "Empty";
        if (i == autoRow)
        {
            snprintf(name, sizeof(name), "Auto save  (%s)", state);
            MenuGfx::drawSetting(panel, i, {S::SWITCH, name, autoOn ? "ON" : "OFF", autoOn}, gfxPaint());
            continue;
        }
        snprintf(name, sizeof(name), i == quickRow ? "Quick save" : "Slot %d", i);
        MenuGfx::drawSetting(panel, i, {S::INFO, name, state, 0}, gfxPaint());
    }
}
#endif

bool showSaveStateMenu(int (*savestatefunc)(const char *path), int (*loadstatefunc)(const char *path), const char *extraMessage, SaveStateTypes quickSave)
{
    bool saveStateLoadedOK = true;
    uint8_t saveslots[MAXSAVESTATESLOTS]{};
    char tmppath[40]; // /SAVESTATES/NES/XXXXXXXX/slot1.sta
#if FRENS_GFX_MENU
    GfxSoundDrain soundDrain{true};
#endif
    int margintop = 0;
    int marginbottom = 0;
#if ENABLE_VU_METER
    turnOffAllLeds();
#endif

    screenBuffer = (charCell *)Frens::f_malloc(screenbufferSize);
    menuApplyOverscan(settings.flags.menuOverscan);
    auto crc = Frens::getCrcOfLoadedRom();
    Frens::Video::marginsSuspend(margintop, marginbottom);
    scaleMode8_7_ = Frens::applyScreenMode(ScreenMode::NOSCANLINE_1_1);
#if FRENS_GFX_MENU
    gfxOverGame();
#endif
    getAutoSaveStatePath(tmppath, sizeof(tmppath));
    bool autosaveFileExists = Frens::fileExists(tmppath);
    // Handle quicksave and quick load
    if (quickSave == SaveStateTypes::LOAD || quickSave == SaveStateTypes::SAVE || quickSave == SaveStateTypes::LOAD_AND_START || quickSave == SaveStateTypes::SAVE_AND_EXIT)
    {

        if (quickSave == SaveStateTypes::LOAD)
        {
            getQuickSavePath(tmppath, sizeof(tmppath));
            // do nothing if file does not exist
            if (Frens::fileExists(tmppath))
            {
                bool ok = true;
                ok = showDialogYesNo("Load quick save state?");
                if (ok)
                {
                    printf("Loading quick save from %s\n", tmppath);
                    if (loadstatefunc(tmppath) == 0)
                    {
                        printf("Quick load successful\n");
                        // showMessageBox("State loaded successfully.", settings.fgcolor);
                    }
                    else
                    {
                        printf("Quick load failed\n");
                        showMessageBox("State load failed. Returning to menu.", CRED);
                        saveStateLoadedOK = false;
                    }
                }
            }
            else
            {
                showMessageBox("Quick save file does not exist.", CRED);
                printf("Quick save file does not exist\n");
            }
        }
        else if (quickSave == SaveStateTypes::SAVE)
        {
            getQuickSavePath(tmppath, sizeof(tmppath));
            if (ensureSaveStateDirectories(crc))
            {
                bool ok = true;
                if (Frens::fileExists(tmppath))
                {
                    ok = showDialogYesNo("Overwrite existing quick save?");
                }
                if (ok)
                {
                    printf("Saving quick save to %s\n", tmppath);
                    if (savestatefunc(tmppath) == 0)
                    {
                        printf("Quick save successful\n");
                        // showMessageBox("State saved successfully.", settings.fgcolor);
                    }
                    else
                    {
                        printf("Quick save failed\n");
                        showMessageBox("Failed to save state.", CRED);
                    }
                }
            }
        }
        else if (quickSave == SaveStateTypes::LOAD_AND_START)
        {
            // do nothing if file does not exist
            if (autosaveFileExists)
            {
                bool ok = true;
                ok = showDialogYesNo("Load auto save state?");
                if (ok)
                {
                    printf("Loading auto save from %s\n", tmppath);
                    if (loadstatefunc(tmppath) == 0)
                    {
                        printf("Auto load successful\n");
                        // showMessageBox("State loaded successfully.", settings.fgcolor);
                    }
                    else
                    {
                        printf("Auto load failed\n");
                        showMessageBox("State load failed. Returning to menu.", CRED);
                        saveStateLoadedOK = false;
                    }
                }
            }
        }
        else if (quickSave == SaveStateTypes::SAVE_AND_EXIT)
        {
            getAutoSaveStatePath(tmppath, sizeof(tmppath));
            if (ensureSaveStateDirectories(crc))
            {
                bool ok = true;
                if (autosaveFileExists)
                {
                    ok = showDialogYesNo("Overwrite existing auto save?");
                }
                if (ok)
                {
                    printf("Saving auto save to %s\n", tmppath);
                    if (savestatefunc(tmppath) == 0)
                    {
                        autosaveFileExists = true;
                        printf("Auto save successful\n");
                        // showMessageBox("State saved successfully.", settings.fgcolor);
                    }
                    else
                    {
                        printf("Auto save failed\n");
                        showMessageBox("Failed to save state.", CRED);
                    }
                }
            }
        }
    }
    else
    {

        for (int i = 0; i < MAXSAVESTATESLOTS; i++)
        {
            getSaveStatePath(tmppath, sizeof(tmppath), i);
            saveslots[i] = (Frens::fileExists(tmppath)) ? 1 : 0;
        }
        // check if auto save is enabled
        printf("Checking if auto save is configured...\n");
        getAutoSaveIsConfiguredPath(tmppath, sizeof(tmppath));
        printf("Auto save path: %s\n", tmppath);
        bool autosaveEnabled = (Frens::fileExists(tmppath));
        printf("Auto save configured: %s\n", autosaveEnabled ? "Yes" : "No");
        int selected = 0;
        exitMenu = false;
        bool saved = false;
        DWORD pad = 0;
        int idleStart = -1;

        // confirmType: 0 none, 1 overwrite, 2 delete
        auto redraw = [&](int confirmType = 0, int confirmSlot = -1)
        {
#if FRENS_GFX_MENU
            if (s_overGame)
            {
                gfxSaveStates(saveslots, autosaveFileExists, autosaveEnabled, selected, saved, confirmSlot < 0 ? 0 : confirmType, extraMessage);
                return;
            }
#endif
            char linebuf[48];
            ClearScreen(settings.bgcolor);
            getButtonLabels(buttonLabel1, buttonLabel2);
            putText(9, 0, "-- Save/Load State --", settings.fgcolor, settings.bgcolor);
            putText(0, 2, "Choose slot:", settings.fgcolor, settings.bgcolor);

            for (int i = 0; i < MAXSAVESTATESLOTS && (4 + i) < ENDROW - 2; i++)
            {
                const char *status = saveslots[i] ? "Used" : "Empty";
                // Last soft used for quick save
                if (i == (MAXSAVESTATESLOTS - 1))
                {
                    snprintf(linebuf, sizeof(linebuf), "Quick Save: %s%s", status, (i == selected && saved) ? " Saved" : "");
                }
                else
                {
                    snprintf(linebuf, sizeof(linebuf), "Slot %d____: %s%s", i, status, (i == selected && saved) ? " Saved" : "");
                }
                int fg = settings.fgcolor;
                int bg = settings.bgcolor;
                if (confirmSlot == i)
                {
                    // Highlight slot being confirmed (overwrite/delete)
                    fg = CWHITE;
                    // bg = (confirmType == 2) ? CBLUE : CRED;
                    bg = CRED;
                }
                else if (i == selected && confirmSlot < 0)
                {
                    fg = settings.bgcolor;
                    bg = settings.fgcolor;
                }
                putText(2, 4 + i, linebuf, fg, bg);
            }
            // Add toggle option after the slots
            {
                int toggleRow = 4 + MAXSAVESTATESLOTS;
                const char *toggleStatus = autosaveEnabled ? "Enabled" : "Disabled";
                const char *autosaveUsed = autosaveFileExists ? "Used" : "Empty";
                snprintf(linebuf, sizeof(linebuf), "Auto Save : %s -  %s%s", autosaveUsed, toggleStatus, (selected == MAXSAVESTATESLOTS && saved) ? " Saved" : "");
                int fg = settings.fgcolor;
                int bg = settings.bgcolor;
                if (confirmSlot < 0 && selected == MAXSAVESTATESLOTS)
                {
                    fg = settings.bgcolor;
                    bg = settings.fgcolor;
                }
                else if (confirmSlot == MAXSAVESTATESLOTS)
                {
                    // Highlight slot being confirmed (overwrite/delete)
                    fg = CWHITE;
                    bg = CRED;
                }
                putText(2, toggleRow, linebuf, fg, bg);
            }
            putText(0, ENDROW - 9, extraMessage ? extraMessage : " ", settings.fgcolor, settings.bgcolor);
            if (confirmSlot >= 0)
            {
                if (confirmType == 1)
                {
                    putText(0, ENDROW - 4, "Overwrite existing state?", settings.fgcolor, settings.bgcolor);
                    snprintf(linebuf, sizeof(linebuf), "%s:Overwrite  %s:Cancel", buttonLabel1, buttonLabel2);
                }
                else
                {
                    putText(0, ENDROW - 4, "Delete this save state?", settings.fgcolor, settings.bgcolor);
                    snprintf(linebuf, sizeof(linebuf), "%s:Delete  %s:Cancel", buttonLabel1, buttonLabel2);
                }
                putText(0, ENDROW - 3, linebuf, settings.fgcolor, settings.bgcolor);
            }
            else
            {
                bool saveSlotHasData = false;
                if (selected < MAXSAVESTATESLOTS)
                {
                    saveSlotHasData = saveslots[selected];
                }
                else
                {
                    saveSlotHasData = autosaveFileExists;
                }
                // General instructions (each action on its own line)
                if (selected == MAXSAVESTATESLOTS)
                {
                    putText(0, ENDROW - 7, "LEFT/RIGHT: Toggle autosave", settings.fgcolor, settings.bgcolor);
                }
                // if ( selected < MAXSAVESTATESLOTS) {
                snprintf(linebuf, sizeof(linebuf), "%s_____:Save state", buttonLabel1);
                putText(0, ENDROW - 6, linebuf, settings.fgcolor, settings.bgcolor);
                //}
                if (saveSlotHasData)
                {
                    snprintf(linebuf, sizeof(linebuf), "SELECT:Delete state");
                    putText(0, ENDROW - 5, linebuf, settings.fgcolor, settings.bgcolor);
                    putText(0, ENDROW - 4, "START :Load state.", settings.fgcolor, settings.bgcolor);
                    // Back must be shown last when slot non-empty
                    snprintf(linebuf, sizeof(linebuf), "%s_____:Back", buttonLabel2);
                    putText(0, ENDROW - 3, linebuf, settings.fgcolor, settings.bgcolor);
                    // Toggle auto save now handled via menu line with A
                }
                else
                {
                    // When slot is empty, show Back immediately below Save
                    snprintf(linebuf, sizeof(linebuf), "%s_____:Back", buttonLabel2);
                    putText(0, ENDROW - 5, linebuf, settings.fgcolor, settings.bgcolor);
                }
                putText(0, SCREEN_ROWS - 4, "In-Game Quick Save/Load state: ", settings.fgcolor, settings.bgcolor);
                // snprintf(linebuf, sizeof(linebuf), "SELECT + %s : Quick Save", buttonLabel1);
                snprintf(linebuf, sizeof(linebuf), "START + DOWN : Quick Save");
                putText(1, SCREEN_ROWS - 3, linebuf, settings.fgcolor, settings.bgcolor);
                // snprintf(linebuf, sizeof(linebuf), "SELECT + %s : Quick Load", buttonLabel2);
                snprintf(linebuf, sizeof(linebuf), "START + UP___: Quick Load");
                putText(1, SCREEN_ROWS - 2, linebuf, settings.fgcolor, settings.bgcolor);
            }

            drawAllLines(-1);
        };

        waitForNoButtonPress();

        while (!exitMenu)
        {
            redraw();
            RomSelect_PadState(&pad);
            int frame = Menu_LoadFrame();
            if (idleStart < 0)
                idleStart = frame;
            if (pad)
                idleStart = frame;

            if ((frame - idleStart) > 3600)
            {
                exitMenu = true;
                idleStart = frame;
                continue;
            }

            if (pad & UP)
            {
                selected = (selected > 0) ? selected - 1 : (MAXSAVESTATESLOTS); // include toggle line
                saved = false;
            }
            else if (pad & DOWN)
            {
                selected = (selected < MAXSAVESTATESLOTS) ? selected + 1 : 0; // include toggle line
                saved = false;
            }
            else if (!(pad & SELECT) && (pad & START))
            {
                bool saveSlotHasData = false;
                if (selected < MAXSAVESTATESLOTS)
                {
                    saveSlotHasData = saveslots[selected];
                    getSaveStatePath(tmppath, sizeof(tmppath), selected);
                }
                else
                {
                    saveSlotHasData = autosaveFileExists;
                    getAutoSaveStatePath(tmppath, sizeof(tmppath));
                }
                if (!saveSlotHasData)
                {
                    // No save state in this slot
                    continue;
                }

                printf("Loading state  %s from slot %d\n", tmppath, selected);
                if (loadstatefunc(tmppath) == 0)
                {
                    printf("Save state loaded from slot %d: %s\n", selected, tmppath);
                    // showMessageBox("Loaded state from", CBLUE, tmppath, "Press any button to resume game.");
                    exitMenu = true;
                    break;
                }
                else
                {
                    showMessageBox("State load failed. Returning to menu.", CRED);
                    saveStateLoadedOK = false;
                    exitMenu = true;
                    break;
                }
            }
            else if ((pad & SELECT) && !(pad & START))
            {
                bool saveSlotHasData = false;
                if (selected < MAXSAVESTATESLOTS)
                {
                    saveSlotHasData = saveslots[selected];
                    getSaveStatePath(tmppath, sizeof(tmppath), selected);
                }
                else
                {
                    // Auto save slot
                    getAutoSaveStatePath(tmppath, sizeof(tmppath));
                    saveSlotHasData = autosaveFileExists;
                }
                // Delete confirmation only when slot used
                if (saveSlotHasData)
                {

                    while (true)
                    {
                        redraw(2, selected);
                        RomSelect_PadState(&pad);
                        Menu_LoadFrame();
                        if (pad & A) // Confirm delete
                        {
                            printf("Deleting save state file: %s\n", tmppath);
                            f_unlink(tmppath); // ignore result
                            saveslots[selected] = 0;
                            // showMessageBox("Save state deleted.", CBLUE);
                            if (selected == MAXSAVESTATESLOTS)
                            {
                                autosaveFileExists = false;
                            }
                            break;
                        }
                        if (pad & B) // Cancel
                            break;
                    }
                    continue;
                }
            }
            else if ((pad & LEFT || pad & RIGHT) && selected == MAXSAVESTATESLOTS)
            {
                if (ensureSaveStateDirectories(crc) == false)
                {
                    continue;
                }
                // Toggle auto save by creating/deleting AUTO file
                printf("Toggling auto save...\n");
                getAutoSaveIsConfiguredPath(tmppath, sizeof(tmppath));
                printf("Auto save config file path: %s\n", tmppath);
                FIL fil;
                FRESULT fr;
                fr = f_open(&fil, tmppath, FA_OPEN_EXISTING);
                if (fr == FR_OK)
                {
                    f_close(&fil);
                    fr = f_unlink(tmppath);
                    if (fr != FR_OK)
                    {
                        showMessageBox("Failed to disable auto save.", CRED);
                    }
                    else
                    {
                        autosaveEnabled = false;
                        // showMessageBox("Auto save disabled.", CBLUE);
                    }
                }
                else
                {
                    fr = f_open(&fil, tmppath, FA_WRITE | FA_CREATE_ALWAYS);
                    if (fr == FR_OK)
                    {
                        f_close(&fil);
                        autosaveEnabled = true;
                        // showMessageBox("Auto save enabled.", CBLUE);
                    }
                    else
                    {
                        showMessageBox("Failed to enable auto save.", CRED);
                    }
                }
                continue;
            }
            else if (pad & B)
            {
                exitMenu = true;
                saved = false;
            }
            else if (pad & A)
            {
                bool saveSlotHasData = false;
                if (selected < MAXSAVESTATESLOTS)
                {
                    saveSlotHasData = saveslots[selected];
                    getSaveStatePath(tmppath, sizeof(tmppath), selected);
                }
                else
                {
                    // Auto save slot
                    getAutoSaveStatePath(tmppath, sizeof(tmppath));
                    saveSlotHasData = autosaveFileExists;
                }
                bool proceed = true;
                if (saveSlotHasData)
                {

                    while (true)
                    {
                        // Overwrite confirmation
                        redraw(1, selected);
                        RomSelect_PadState(&pad);
                        Menu_LoadFrame();
                        if (pad & A)
                        {
                            proceed = true;
                            break;
                        }
                        if (pad & B)
                        {
                            proceed = false;
                            break;
                        }
                    }
                    if (!proceed)
                    {
                        continue;
                    }
                }

                // Ensure save state directories exist
                if (ensureSaveStateDirectories(crc))
                {

                    // Save file
                    printf("Saving state to slot %d: %s\n", selected, tmppath);
                    if (savestatefunc(tmppath) == 0)
                    {
                        printf("Save state saved to slot %d: %s\n", selected + 1, tmppath);
                        if (selected < MAXSAVESTATESLOTS)
                        {
                            saveslots[selected] = 1;
                        }
                        else
                        {
                            autosaveFileExists = true;
                        }
                        saved = true;
                    }
                    else
                    {
                        showMessageBox("Save failed.", CRED);
                    }
                }
            }
        }
    }
#if FRENS_GFX_MENU
    if (s_overGame)
        gfxBackToGame();
    else
#endif
    ClearScreen(CBLACK);
    waitForNoButtonPress();

    scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode);
    Frens::Video::marginsRestore(margintop, marginbottom);
    Frens::PaceFrames60fps(true, true);
    //Frens::waitForVSync();
    printf("Exiting save state menu.\n");
    menuStreamEnd();
    Frens::f_free(screenBuffer);
#if FRENS_GFX_MENU
    MenuGfx::end();
#endif
    return saveStateLoadedOK;
}

// --- Recently played games ---
// Modal list of the games most recently started on this emulator, newest first.
// Returns 1 when the user picked one (outPath receives its absolute path), 0
// otherwise (B, idle timeout, empty list or out of memory).
//
// PRECONDITION: the caller already owns screenBuffer and has put the display in
// NOSCANLINE_1_1 with zeroed margins - menu() does both before its loop. Unlike
// showSaveStateMenu this function must therefore NOT allocate screenBuffer and
// must NOT touch applyScreenMode / the dvi blank settings: doing so would leak
// the menu's buffer and swap the pointer under it.
// The info screen of the game that is selected in the rom browser, or of a recent game. Returns
// what showartwork() does: 0 = back, 1 = start the game, 2 = start the screen saver.
#if FRENS_GFX_MENU
static int __attribute__((noinline)) showInfo(const Frens::Recent::Entry *recent = nullptr)
{
    char open[2], back[2], buttons[24];
    DWORD pad;
    int start = -1;
    uint8_t keys = 0;

    if (recent)
        MenuBrowser::infoOpen(Frens::Recent::displayName(*recent), recent->crc, recent->size);
    else
        MenuBrowser::infoOpen();
    s_gfxShown = true;
    s_gfxClear = false;
    while (true)
    {
        const int frame = Menu_LoadFrame();
        getButtonLabels(open, back);
        snprintf(buttons, sizeof(buttons), "%s Play  %s Back", open, back);
        MenuBrowser::infoFrame(keys, buttons);
        RomSelect_PadState(&pad);
        if (start < 0 || pad)
            start = frame;
        if (pad & (A | START))
            return 1;
        if (pad & B)
            return 0;
        if (frame - start > 3600)
            return 2;
        keys = (pad & UP)      ? MenuBrowser::INFO_UP
               : (pad & DOWN)  ? MenuBrowser::INFO_DOWN
               : (pad & LEFT)  ? MenuBrowser::INFO_PAGE_UP
               : (pad & RIGHT) ? MenuBrowser::INFO_PAGE_DOWN
                               : 0;
    }
}
#endif

#if FRENS_GFX_MENU
// The recently played games on the panel of the settings; confirm: remove the selected one?
static void __attribute__((noinline)) gfxRecentGames(const Frens::Recent::List *list, int selected, bool confirm, int flashed, int &first)
{
    char keys[56], open[2], back[2];
    MenuGfx::Settings panel = {};

    getButtonLabels(open, back);
    if (confirm)
        snprintf(keys, sizeof(keys), "%s Remove  %s Cancel", open, back);
    else
        snprintf(keys, sizeof(keys), "%s Play  %s Back\n%s%s Remove", open, back, isArtWorkEnabled() ? "START Info  " : "", getSelectLabel());
    panel.title = "Recently played";
    // The whole name: the row may be too short for it
    panel.help = confirm ? "Remove this game from the list?" : Frens::Recent::displayName(list->items[selected]);
    panel.keys = keys;
    panel.count = list->count;
    panel.selected = selected;
    panel.button = MenuGfx::NO_BUTTONS;
    panel.warn = confirm;
    panel.rows = MenuGfx::settingsRows(panel);
    panel.first = first = MenuGfx::scrollTo(first, selected, panel.rows, panel.count, false);
    gfxPanel(panel);
    for (int i = 0; i < list->count; i++)
        MenuGfx::drawSetting(panel, i, {MenuGfx::Setting::INFO, Frens::Recent::displayName(list->items[i]), i == flashed ? "In flash" : "", 0},
                             gfxPaint());
}
#endif

static int showRecentGamesMenu(char *outPath, size_t outPathSize)
{
    Frens::Recent::List *list = Frens::Recent::load();
    if (!list || list->count == 0)
    {
        showMessageBox(list ? "No recently played games yet." : "Out of memory.",
                       list ? settings.fgcolor : CRED);
        Frens::Recent::free(list);
        return 0;
    }

    // -1 on PSRAM boards and whenever nothing recognisable is in flash.
    const int flashedIdx = Frens::Recent::flashedIndex(list);
    const bool showReady = (flashedIdx >= 0);
    // Width of the name column; the [READY] tag claims the last 8 columns.
    const int fieldw = showReady ? SCREEN_COLS - 9 : SCREEN_COLS - 2;

    int selected = 0;
    int scroll = 0; // horizontal scroll of the highlighted row only
    int idleStart = -1;
    int rc = 0;
    // Deliberately not the file-static exitMenu: showSettingsMenu is sitting in
    // while (!exitMenu) when it calls us.
    bool done = false;
    DWORD pad = 0;

#if FRENS_GFX_MENU
    int panelFirst = 0;
#endif
    auto redraw = [&](int confirmIndex = -1)
    {
#if FRENS_GFX_MENU
        if (Frens::Video::fbActive())
        {
            gfxRecentGames(list, selected, confirmIndex >= 0, flashedIdx, panelFirst);
            return;
        }
#endif
        char linebuf[MAX_SCREEN_COLS + 8];
        ClearScreen(settings.bgcolor);
        getButtonLabels(buttonLabel1, buttonLabel2);
        const char *title = "-- Recently Played --";
        putText(centerColClamped(strlen(title)), 0, title, settings.fgcolor, settings.bgcolor);
        snprintf(linebuf, sizeof(linebuf), "%d game%s%s", list->count,
                 list->count == 1 ? "" : "s", showReady ? "___[READY]:already in flash" : "");
        putText(1, 1, linebuf, settings.fgcolor, settings.bgcolor);
        for (auto i = 1; i < SCREEN_COLS - 1; i++)
        {
            putText(i, STARTROW - 1, "-", settings.fgcolor, settings.bgcolor);
        }

        // RECENTGAMES_MAX rows fit between STARTROW and ENDROW, so the list
        // never needs paging or scroll indicators.
        for (int i = 0; i < list->count; i++)
        {
            const Frens::Recent::Entry &e = list->items[i];
            // File name only, never the directory. A name too long for the
            // column scrolls, but only on the highlighted row.
            const char *name = Frens::Recent::displayName(e);
            const char *src = (i == selected) ? name + scroll : name;
            snprintf(linebuf, sizeof(linebuf), "%-*.*s%s", fieldw, fieldw, src,
                     (i == flashedIdx) ? "_[READY]" : "");
            // putText collapses runs of real spaces, which would pull the
            // [READY] tag left out of its column and shift any name containing
            // a double space. It renders '_' as a space without collapsing, so
            // that is what the rest of this menu pads with.
            for (char *c = linebuf; *c; c++)
            {
                if (*c == ' ')
                {
                    *c = '_';
                }
            }
            int fg = settings.fgcolor;
            int bg = settings.bgcolor;
            if (i == confirmIndex)
            {
                fg = CWHITE;
                bg = CRED;
            }
            else if (i == selected && confirmIndex < 0)
            {
                fg = settings.bgcolor;
                bg = settings.fgcolor;
            }
            putText(1, STARTROW + i, linebuf, fg, bg);
        }
        // Below the last entry. Normally at ENDROW - 1; one row lower when the overscan
        // setting shortens the screen, or it would cover the last of the entries.
        int separatorRow = ENDROW - 1;
        if (separatorRow < STARTROW + RECENTGAMES_MAX)
        {
            separatorRow = STARTROW + RECENTGAMES_MAX;
        }
        for (auto i = 1; i < SCREEN_COLS - 1; i++)
        {
            putText(i, separatorRow, "-", settings.fgcolor, settings.bgcolor);
        }

        if (confirmIndex >= 0)
        {
            putText(0, ENDROW + 1, "Remove this game from the list?", settings.fgcolor, settings.bgcolor);
            snprintf(linebuf, sizeof(linebuf), "%s:Remove__%s:Cancel", buttonLabel1, buttonLabel2);
            putText(0, ENDROW + 2, linebuf, settings.fgcolor, settings.bgcolor);
        }
        else
        {
            snprintf(linebuf, sizeof(linebuf), "%s_____:Start game", buttonLabel1);
            putText(0, ENDROW + 1, linebuf, settings.fgcolor, settings.bgcolor);
            putText(0, ENDROW + 2, "SELECT:Remove from list", settings.fgcolor, settings.bgcolor);
            if (isArtWorkEnabled())
            {
                putText(0, ENDROW + 3, "START :Info", settings.fgcolor, settings.bgcolor);
            }
            snprintf(linebuf, sizeof(linebuf), "%s_____:Back", buttonLabel2);
            putText(0, SCREEN_ROWS - 1, linebuf, settings.fgcolor, settings.bgcolor);
        }
        // Not DrawScreen(): that stamps the rom browser footer over these rows.
        drawAllLines(-1);
    };

    waitForNoButtonPress();

    while (!done)
    {
        redraw();
        RomSelect_PadState(&pad);
        int frame = Menu_LoadFrame();
        if (idleStart < 0 || pad)
        {
            idleStart = frame;
        }
        if ((frame - idleStart) > 3600)
        {
            break;
        }

        if (pad & UP)
        {
            selected = (selected > 0) ? selected - 1 : list->count - 1;
            scroll = 0;
        }
        else if (pad & DOWN)
        {
            selected = (selected + 1 < list->count) ? selected + 1 : 0;
            scroll = 0;
        }
        else if (pad & A)
        {
            strncpy(outPath, list->items[selected].path, outPathSize - 1);
            outPath[outPathSize - 1] = 0;
            // Not Frens::fileExists(): that keeps its FILINFO (288 bytes) on
            // the stack, and this runs one or two frames deep inside menu().
            // When the allocation fails we cannot check, so assume the game is
            // there and let the launch report any real problem - refusing to
            // start over a failed malloc would be a lie about the SD card.
            FILINFO *fno = (FILINFO *)Frens::f_malloc(sizeof(FILINFO));
            FRESULT statResult = fno ? f_stat(outPath, fno) : FR_OK;
            Frens::f_free(fno);
            bool exists = (statResult == FR_OK);
            if (!exists)
            {
                showMessageBox("Game is no longer on the SD card.", CRED,
                               "Use SELECT to remove it.");
                outPath[0] = 0;
            }
            else
            {
                rc = 1;
                done = true;
            }
        }
        else if (pad & B)
        {
            done = true;
        }
        else if (pad & SELECT)
        {
            // Nested confirm, same shape as the save state menu: reuse redraw()
            // with the row flagged, and keep pumping exactly one frame per pass.
            waitForNoButtonPress();
            bool deciding = true;
            while (deciding)
            {
                redraw(selected);
                RomSelect_PadState(&pad);
                Menu_LoadFrame();
                if (pad & A)
                {
                    Frens::Recent::removeAt(list, selected);
                    if (list->count == 0)
                    {
                        done = true;
                    }
                    else if (selected >= list->count)
                    {
                        selected = list->count - 1;
                    }
                    deciding = false;
                }
                else if (pad & B)
                {
                    deciding = false;
                }
            }
            scroll = 0;
            idleStart = -1;
            waitForNoButtonPress();
        }
        else if ((pad & START) && isArtWorkEnabled())
        {
#if FRENS_GFX_MENU
            const int action = Frens::Video::fbActive() ? showInfo(&list->items[selected])
                                                        : showartwork(list->items[selected].crc, list->items[selected].size);
            s_gfxClear = true; // not to be seen around the panel
            if (action == 1)
#else
            if (showartwork(list->items[selected].crc, list->items[selected].size) == 1)
#endif
            {
                strncpy(outPath, list->items[selected].path, outPathSize - 1);
                outPath[outPathSize - 1] = 0;
                rc = 1;
                done = true;
            }
            idleStart = -1; // frames spent in the artwork screen are not idle time
        }
        else if (frame % 30 == 0)
        {
            // Same cadence as the browser's horizontal scroll of the selected
            // row. Resets to 0 as soon as the rest fits, so it never runs off
            // the end of the name.
            const char *p = Frens::Recent::displayName(list->items[selected]);
            scroll = ((int)strlen(p + scroll) >= fieldw) ? scroll + 1 : 0;
        }
    }

#if FRENS_GFX_MENU
    if (!Frens::Video::fbActive())
#endif
    ClearScreen(settings.bgcolor);
    waitForNoButtonPress();
    Frens::Recent::free(list);
    return rc;
}

// --- Settings Menu Implementation ---
// returns 0 if no changes, 1 if settings applied
//         2 start screensaver
//         3 exit to menu
//         6 start the game in recentLaunchPath (rom browser only - the option
//           is hidden when calledFromGame, so this never reaches an emulator)

// -------------------------------------------------------------------------------------
// The list overlay.
//
// One full-screen list, used wherever a piece of media has to be chosen: UP/DOWN scroll,
// A takes the highlighted line, B leaves without choosing. The caller hands over an array
// of display strings it owns for the duration of the call and gets an index back, or -1.
//
// screenBuffer must already be allocated - every caller runs either inside the settings
// menu or inside menuCassettePrompt(), and both of those own one.
// -------------------------------------------------------------------------------------
#if FRENS_GFX_MENU
// The same on the panel of the settings. Out of line, as its callers have a large stack frame.
static void __attribute__((noinline)) gfxPickList(const char *title, const char *const *items, int n, int sel, int &first)
{
    char heading[MAX_SCREEN_COLS], keys[24];
    MenuGfx::Settings panel = {};

    const size_t len = strlen(title);
    snprintf(heading, sizeof(heading), "%.*s", (int)(len && title[len - 1] == ':' ? len - 1 : len), title);
    getButtonLabels(buttonLabel1, buttonLabel2);
    snprintf(keys, sizeof(keys), "%s Select  %s Cancel", buttonLabel1, buttonLabel2);
    panel.title = heading;
    panel.help = items[sel]; // the row may be too short for the whole name
    panel.keys = keys;
    panel.count = n;
    panel.selected = sel;
    panel.button = MenuGfx::NO_BUTTONS;
    panel.rows = MenuGfx::settingsRows(panel);
    panel.first = first = MenuGfx::scrollTo(first, sel, panel.rows, n, false);
    gfxPanel(panel);
    for (int i = 0; i < n; i++)
        MenuGfx::drawSetting(panel, i, {MenuGfx::Setting::INFO, items[i], "", 0}, gfxPaint());
}
#endif

static int menuPickFromList(const char *title, const char *const *items, int n, int sel)
{
    if (n <= 0) return -1;
    if (sel < 0 || sel >= n) sel = 0;
#if FRENS_GFX_MENU
    int panelFirst = 0;
#endif

    const int rows = SCREEN_ROWS - 9;
    DWORD pad;
    waitForNoButtonPress();

    while (true)
    {
#if FRENS_GFX_MENU
        if (Frens::Video::fbActive())
            gfxPickList(title, items, n, sel, panelFirst);
        else
#endif
        {
            ClearScreen(settings.bgcolor);
            putText(centerColClamped(strlen(title)), 2, title, settings.fgcolor, settings.bgcolor);

            // Keep the cursor on screen by scrolling the window, not the cursor.
            int first = (sel >= rows) ? sel - rows + 1 : 0;
            int row = 4;
            for (int i = first; i < n && row < 4 + rows; i++, row++)
            {
                if (i == sel) putText(4, row, items[i], settings.bgcolor, settings.fgcolor);
                else          putText(4, row, items[i], settings.fgcolor, settings.bgcolor);
            }

            getButtonLabels(buttonLabel1, buttonLabel2);
            char help[MAX_SCREEN_COLS];
            snprintf(help, sizeof(help), "%s:Select__%s:Cancel", buttonLabel1, buttonLabel2);
            putText(centerColClamped(strlen(help)), SCREEN_ROWS - 3, help, settings.fgcolor, settings.bgcolor);
        }

        drawAllLines(-1);
        RomSelect_PadState(&pad);
        Menu_LoadFrame();

        if      (pad & DOWN) sel = (sel + 1) % n;
        else if (pad & UP)   sel = (sel + n - 1) % n;
        else if (pad & A)    { waitForNoButtonPress(); return sel; }
        else if (pad & B)    { waitForNoButtonPress(); return -1; }
    }
}

#if FRENS_GFX_MENU
// 1.5 GB, 16 MB, 700 KB. In whole numbers: printing a float takes 900 bytes of SRAM.
static const char *sizeText(char *out, size_t outSize, uint32_t kb, const char *what)
{
    const int shift = kb >= 1u << 20 ? 20 : kb >= 1u << 10 ? 10 : 0;
    const unsigned tenths = (unsigned)(((uint64_t)kb * 10 + (shift ? 1u << (shift - 1) : 0)) >> shift);
    const char *unit = shift == 20 ? "GB" : shift ? "MB" : "KB";
    if (tenths % 10 && tenths < 1000)
        snprintf(out, outSize, "%u.%u %s%s", tenths / 10, tenths % 10, unit, what);
    else
        snprintf(out, outSize, "%u %s%s", tenths / 10, unit, what);
    return out;
}

// Version, SD card, flash, SRAM and PSRAM. Out of line, as its caller has a large stack frame.
// The board of a hardware configuration (BoardConfigs.cmake), as short as the info screen needs it
static constexpr const char *boardName(int config)
{
    switch (config)
    {
    case 1: return "Pimoroni DV Demo Base";
    case 2: return "Breadboard, PicoNES PCB";
    case 5: return "Adafruit Metro RP2350";
    case 6: return "RP2350-Zero with PCB";
    case 7: return "Waveshare RP2350-PiZero";
    case 8: return "Adafruit Fruit Jam";
    case 9: return "Waveshare RP2350-USB-A";
    case 10: return "Spotpear HDMI board";
    case 12: return "Murmulator M1";
    case 13: return "Murmulator M2";
    case 14: return "Feather RP2350 with DAC";
    case 15: return "Olimex RP2040-PICO-PC";
    case 16: return "RP2350-PiZero with I2S";
    case 17: return "Pico Computer 3";
    case 18: return "RP2350-PiZero, Liu PCB";
    case 19: return "Fruit Jam Touch Deck";
    case 20: return "PicoPocket";
    }
    return "Board";
}

__attribute__((noinline)) static void showSystemInfo()
{
    struct Texts
    {
        char version[30], chip[32], config[16], keys[24], text[4][32];
    } *t = (Texts *)Frens::f_malloc(sizeof(Texts));
    if (!t)
        return;
    Frens::StorageInfo storage;
    Frens::getStorageInfo(storage);
    MenuGfx::Splash app = {};
    splashPage(app);
    MenuGfx::SystemInfo page = {};
    page.name = app.title;
    page.version = getVersionString(t->version, sizeof(t->version), true);
#ifdef __riscv
    const char *chip = "RISC-V"; // with the RP2350 it is too wide
#else
    const char *chip = "RP2350 Arm";
#endif
    snprintf(t->chip, sizeof(t->chip), "%s, %u MHz", chip, (unsigned)(clock_get_hz(clk_sys) / 1000000));
    page.chip = t->chip;
    page.board = boardName(HW_CONFIG);
    snprintf(t->config, sizeof(t->config), "HW_CONFIG %d", HW_CONFIG);
    page.config = t->config;
    page.repo = app.repo;
    const struct
    {
        const char *name;
        uint32_t size, free;
        const char *none;
    } parts[4] = {{"SD card", storage.cardSize, storage.cardFree, "Cannot be read"},
                  {"Flash", storage.flashSize, storage.flashFree, "Unknown"},
                  {"SRAM", storage.sramSize, storage.sramFree, "Unknown"},
                  {"PSRAM", storage.psramSize, storage.psramFree, Frens::isPsramDisabledBySetting() ? "Switched off" : "Not fitted"}};
    for (int i = 0; i < 4; i++)
    {
        MenuGfx::SystemInfo::Memory &m = page.memory[i];
        m = {parts[i].name, parts[i].none, -1};
        if (!parts[i].size)
            continue;
        sizeText(t->text[i], sizeof(t->text[i]), parts[i].free, " free of ");
        const size_t n = strlen(t->text[i]);
        sizeText(t->text[i] + n, sizeof(t->text[i]) - n, parts[i].size, "");
        m.text = t->text[i];
        m.permille = (int)((uint64_t)(parts[i].size - parts[i].free) * 1000 / parts[i].size);
    }
    getButtonLabels(buttonLabel1, buttonLabel2);
    snprintf(t->keys, sizeof(t->keys), "%s Back", buttonLabel2);
    page.keys = t->keys;
    DWORD pad;
    waitForNoButtonPress();
    do
    {
        int x0, y0, x1, y1;
        MenuGfx::settingsBox(x0, y0, x1, y1);
        gfxBox(x0, y0, x1, y1);
        MenuGfx::drawSystemInfo(page, gfxPaint());
        drawAllLines(-1);
        RomSelect_PadState(&pad);
        Menu_LoadFrame();
    } while (!(pad & (A | B)));
    waitForNoButtonPress();
    Frens::f_free(t);
}
#endif

#if FRENS_RTC
#if FRENS_GFX_MENU
static void __attribute__((noinline)) gfxDateTime(const struct tm &t, const int vals[5], int field)
{
    static const char *const days[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *const months[12] = {"January", "February", "March", "April", "May", "June",
                                           "July", "August", "September", "October", "November", "December"};
    MenuGfx::DateTime d;
    struct tm wd; // the weekday follows from the date
    char date[36], keys[60];
    frens_rtc_to_tm(frens_rtc_from_tm(&t), &wd);
    snprintf(date, sizeof(date), "%s %d %s %d", days[wd.tm_wday], vals[0], months[t.tm_mon], vals[2]);
    getButtonLabels(buttonLabel1, buttonLabel2);
    snprintf(keys, sizeof(keys), "<> Field  UP/DOWN Change\n%s Save  %s Cancel", buttonLabel1, buttonLabel2);
    memcpy(d.value, vals, sizeof(d.value));
    d.field = field;
    d.date = date;
    d.note = frens_rtc_valid() ? nullptr : "The clock is not set";
    d.keys = keys;
    int x0, y0, x1, y1;
    MenuGfx::settingsBox(x0, y0, x1, y1);
    gfxBox(x0, y0, x1, y1);
    MenuGfx::drawDateTime(d, gfxPaint());
}
#endif

// The Date & time row's editor, opened with A from the settings menu (rom browser only).
// Five fields, DD/MM/YYYY HH:MM: LEFT/RIGHT picks one, UP/DOWN changes it (held: repeats),
// A writes the clock with the seconds at 0, B leaves it untouched. Until the first change
// the fields follow the running clock, and A without a change keeps a valid clock as it
// is, so opening the screen and leaving it never sets the clock back.
//
// Each field gets its own putText at a fixed column: putText collapses runs of spaces.
// Kept out of line for the same stack reason as cassetteMenuOverlay() below.
__attribute__((noinline)) static void showDateTimeEditor()
{
    enum { F_DAY, F_MONTH, F_YEAR, F_HOUR, F_MIN, F_COUNT };
    static const uint8_t fieldCol[F_COUNT] = {0, 3, 6, 11, 14}; // within "DD/MM/YYYY HH:MM"
    static const char *const dayNames[7] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                                            "Thursday", "Friday", "Saturday"};
    struct tm t;
    bool edited = false;
    int field = F_DAY;
    DWORD pad;
    char buf[MAX_SCREEN_COLS + 1];

    time_t now = frens_rtc_now();
    if (now)
    {
        frens_rtc_to_tm(now, &t);
    }
    else
    {
        // Not set yet: start from the day this was built, which is closer than any fixed date.
        static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
        const char *d = __DATE__; // "Dec  3 2026"
        memset(&t, 0, sizeof(t));
        for (int i = 0; i < 12; i++)
        {
            if (strncmp(months + i * 3, d, 3) == 0)
            {
                t.tm_mon = i;
                break;
            }
        }
        t.tm_mday = (d[4] == ' ' ? 0 : (d[4] - '0') * 10) + (d[5] - '0');
        t.tm_year = (d[7] - '0') * 1000 + (d[8] - '0') * 100 + (d[9] - '0') * 10 + (d[10] - '0') - 1900;
    }
    waitForNoButtonPress();

    while (true)
    {
        if (!edited && (now = frens_rtc_now()) != 0)
        {
            frens_rtc_to_tm(now, &t);
        }
        const int year = t.tm_year + 1900;
        const int vals[F_COUNT] = {t.tm_mday, t.tm_mon + 1, year, t.tm_hour, t.tm_min};

#if FRENS_GFX_MENU
        if (Frens::Video::fbActive())
            gfxDateTime(t, vals, field);
        else
#endif
        {
            ClearScreen(settings.bgcolor);
            const char *title = "Set date and time";
            putText(centerColClamped(strlen(title)), 2, title, settings.fgcolor, settings.bgcolor);

            const int x0 = centerColClamped(16);
            const int row = SCREEN_ROWS / 2 - 4;
            putText(x0 + 2, row, "/", settings.fgcolor, settings.bgcolor);
            putText(x0 + 5, row, "/", settings.fgcolor, settings.bgcolor);
            putText(x0 + 13, row, ":", settings.fgcolor, settings.bgcolor);
            for (int f = 0; f < F_COUNT; f++)
            {
                snprintf(buf, sizeof(buf), f == F_YEAR ? "%04d" : "%02d", vals[f]);
                if (f == field) putText(x0 + fieldCol[f], row, buf, settings.bgcolor, settings.fgcolor);
                else            putText(x0 + fieldCol[f], row, buf, settings.fgcolor, settings.bgcolor);
            }
            // The weekday follows from the date; recomputed so it tracks every change.
            struct tm wd;
            frens_rtc_to_tm(frens_rtc_from_tm(&t), &wd);
            const char *dayName = dayNames[wd.tm_wday];
            putText(centerColClamped(strlen(dayName)), row + 2, dayName, settings.fgcolor, settings.bgcolor);
            if (!frens_rtc_valid())
            {
                const char *notSet = "The clock is not set.";
                putText(centerColClamped(strlen(notSet)), row + 5, notSet, settings.fgcolor, settings.bgcolor);
            }

            const char *keys = "LEFT/RIGHT:Field__UP/DOWN:Change";
            putText(centerColClamped(strlen(keys)), SCREEN_ROWS - 5, keys, settings.fgcolor, settings.bgcolor);
            getButtonLabels(buttonLabel1, buttonLabel2);
            snprintf(buf, sizeof(buf), "%s:Save__%s:Cancel", buttonLabel1, buttonLabel2);
            putText(centerColClamped(strlen(buf)), SCREEN_ROWS - 3, buf, settings.fgcolor, settings.bgcolor);
        }

        drawAllLines(-1);
        RomSelect_PadState(&pad);
        Menu_LoadFrame();

        if (pad & LEFT)
        {
            field = (field + F_COUNT - 1) % F_COUNT;
        }
        else if (pad & RIGHT)
        {
            field = (field + 1) % F_COUNT;
        }
        else if (pad & (UP | DOWN))
        {
            const int step = (pad & UP) ? 1 : -1;
            edited = true;
            t.tm_sec = 0;
            switch (field)
            {
            case F_DAY:
            {
                int n = frens_rtc_days_in_month(year, t.tm_mon + 1);
                t.tm_mday = (t.tm_mday - 1 + step + n) % n + 1;
                break;
            }
            case F_MONTH: t.tm_mon = (t.tm_mon + step + 12) % 12; break;
            case F_YEAR:  t.tm_year = 2000 + (year - 2000 + step + 100) % 100 - 1900; break;
            case F_HOUR:  t.tm_hour = (t.tm_hour + step + 24) % 24; break;
            case F_MIN:   t.tm_min = (t.tm_min + step + 60) % 60; break;
            }
            // 31 January -> February: keep the day inside the month.
            int n = frens_rtc_days_in_month(t.tm_year + 1900, t.tm_mon + 1);
            if (t.tm_mday > n) t.tm_mday = n;
        }
        else if (pad & A)
        {
            waitForNoButtonPress();
            if (!edited && frens_rtc_valid())
            {
                return; // nothing changed: keep the seconds the clock already has
            }
            t.tm_sec = 0;
            if (!frens_rtc_set(&t))
            {
                showMessageBox("Setting the clock failed.", CRED);
            }
            return;
        }
        else if (pad & B)
        {
            waitForNoButtonPress();
            return;
        }
    }
}
#endif // FRENS_RTC

// The Cassette row's list, opened with A from the settings menu. The deck has two things
// to choose - which tape and what to do with it - and they go in one list: the tapes on
// the card, then the actions that have no tape to point at.
//
// Kept out of line on purpose. Its only caller is showSettingsMenu(), and inlined there the
// items[] array and the label buffer became part of that function's frame - about 270 bytes
// more stack every time any emulator opens the menu, cassette or not, on RP2040 boards that
// have a 3 KB core 0 stack. Out of line, the cost is paid only when the list is opened.
__attribute__((noinline)) static void cassetteMenuOverlay()
{
    if (s_cassetteHooks->refresh) s_cassetteHooks->refresh();

    int n = s_cassetteHooks->get_num_tapes ? s_cassetteHooks->get_num_tapes() : 0;
    if (n > MENU_PICK_MAX_ITEMS - 4) n = MENU_PICK_MAX_ITEMS - 4;

    // <no tape>, the record entries and Rewind, then the tapes: the actions stay at the
    // top, however long the list of tapes is
    const char *items[MENU_PICK_MAX_ITEMS];
    int count = 0;
    items[count++] = "<no tape>";
    int recWav = -1, recCas = -1;
    if (s_cassetteHooks->record_label)
    {
        recCas = count; items[count++] = s_cassetteHooks->record_label;
    }
    else
    {
        recWav = count; items[count++] = "Record (WAV)";
        recCas = count; items[count++] = "Record (CAS)";
    }
    int rewind = -1;
    if (cassetteIsPlaying()) { rewind = count; items[count++] = "Rewind"; }
    const int firstTape = count;
    for (int i = 0; i < n; i++) items[count++] = s_cassetteHooks->get_tape_name(i);

    // Open on whatever is in the deck now, so the common case is one press of A.
    int sel = 0;
    if (cassetteIsPlaying() && s_cassetteHooks->get_selected)
    {
        int live = s_cassetteHooks->get_selected();
        if (live >= 0 && live < n) sel = live + firstTape;
    }

    int choice = menuPickFromList("Cassette:", items, count, sel);
    if (choice < 0) return;

    if (choice == rewind)
    {
        if (s_cassetteHooks->rewind) s_cassetteHooks->rewind();
        return;
    }

    if (choice == recWav || choice == recCas)
    {
        int recMode = (choice == recWav) ? CAS_MODE_REC_WAV : CAS_MODE_REC_CAS;

        // SAVE CS1 carries no filename, so this is where the tape gets labelled. Without
        // a keyboard there is no ENTER to confirm with, so the default name is used as-is.
        char label[TAPE_LABEL_MAX] = {0};
        if (s_cassetteHooks->default_name) s_cassetteHooks->default_name(label, sizeof(label));

        bool go = true;
        if (io::getCurrentKeyboardState().connected)
            go = showTextEntry("Label this tape:", label, sizeof(label));

        if (go && s_cassetteHooks->name_exists && s_cassetteHooks->name_exists(label, recMode))
            go = showDialogYesNo("Tape exists. Overwrite?");

        if (go && s_cassetteHooks->commit && s_cassetteHooks->commit(-1, recMode, label) != 0)
            showMessageBox("Could not start recording.", CRED);

        if (s_cassetteHooks->refresh) s_cassetteHooks->refresh();
        return;
    }

    // Eject, or play the tape on that line. Play always reopens at the start, which is
    // what BASIC's CHECK TAPE verify pass needs after a save: switch from Record to Play
    // and the tape is rewound.
    if (s_cassetteHooks->commit &&
        s_cassetteHooks->commit(choice == 0 ? -1 : choice - firstTape, choice == 0 ? CAS_MODE_EMPTY : CAS_MODE_PLAY,
                                nullptr) != 0)
    {
        showMessageBox("Could not read that tape.", CRED);
    }
}

// The Disk row's list: eject, then every image in the disk folder, mounted into whichever
// drive the row is pointing at. A drive holding an image the folder does not list - one
// auto-mounted from beside the cartridge - can still be emptied, so the list is offered
// whenever there is either something to mount or something to eject. Out of line for the
// same reason as cassetteMenuOverlay().
__attribute__((noinline)) static void diskMenuOverlay(int drive)
{
    if (s_diskHooks->refresh) s_diskHooks->refresh();

    int n = s_diskHooks->get_num_images ? s_diskHooks->get_num_images() : 0;
    const char *cur = s_diskHooks->get_mounted_name ? s_diskHooks->get_mounted_name(drive) : nullptr;

    if (n <= 0 && !(cur && cur[0]) && !s_diskHooks->create)
    {
        showMessageBox("No disk images found in", CWHITE, s_diskHooks->folder ? s_diskHooks->folder : "/saves/ti99/disks");
        return;
    }
    if (n > MENU_PICK_MAX_ITEMS - 2) n = MENU_PICK_MAX_ITEMS - 2;

    // <no disk>, Create blank disk, then the images: the two actions stay at the top,
    // however long the list of images is
    const char *items[MENU_PICK_MAX_ITEMS];
    int count = 0;
    items[count++] = "<no disk>";
    int createEntry = -1;
    if (s_diskHooks->create) { createEntry = count; items[count++] = "Create blank disk"; }
    const int firstImage = count;
    for (int i = 0; i < n; i++) items[count++] = s_diskHooks->get_image_name(i);

    // Open on the image already in this drive, when it is one of the listed ones.
    int sel = 0;
    if (cur && cur[0])
    {
        for (int i = firstImage; i < count; i++)
            if (strcasecmp(items[i], cur) == 0) { sel = i; break; }
    }

    char title[MAX_SCREEN_COLS];
    if (s_diskHooks->drive_label)
        snprintf(title, sizeof(title), "Mount into %s:", s_diskHooks->drive_label(drive));
    else
        snprintf(title, sizeof(title), "Mount into DSK%d:", drive + 1);

    int choice = menuPickFromList(title, items, count, sel);
    if (choice < 0) return;

    if (choice == createEntry)
    {
        // A blank disk has no name until someone gives it one, so this is the moment to
        // ask - and the name goes on both the file and the TI volume header, so a
        // catalogue of it reads back the same name the menu lists.
        char label[24] = {0};
        size_t labelSize = s_diskHooks->name_max > 0 && s_diskHooks->name_max < (int)sizeof(label)
                               ? s_diskHooks->name_max + 1 : DISK_LABEL_MAX;
        if (s_diskHooks->default_name) s_diskHooks->default_name(label, labelSize);

        bool go;
        if (io::getCurrentKeyboardState().connected)
        {
            go = showTextEntry("Name the new disk:", label, labelSize);
        }
        else
        {
            // No keyboard to type a name with. Show the one that will be used and ask -
            // formatting a disk without saying so first is too much of a surprise.
            char msg[MAX_SCREEN_COLS];
            snprintf(msg, sizeof(msg), "Create disk %s?", label);
            go = showDialogYesNo(msg);
        }

        if (go && s_diskHooks->name_exists && s_diskHooks->name_exists(label))
            go = showDialogYesNo("Disk exists. Overwrite?");
        if (!go) return;

        // 360K of empty sectors takes a moment to lay down on the card. Say so rather
        // than looking like a freeze.
#if FRENS_GFX_MENU
        if (Frens::Video::fbActive())
            gfxMessage({nullptr, {"Creating disk..."}, 1, false, nullptr});
        else
#endif
        {
            ClearScreen(settings.bgcolor);
            putText(centerColClamped(16), 10, "Creating disk...", settings.fgcolor, settings.bgcolor);
        }
        drawAllLines(-1);
        Menu_LoadFrame();

        int made = s_diskHooks->create(label);
        if (made < 0)
        {
            showMessageBox("Could not create that disk.", CRED);
            return;
        }

        // A disk you have just made is a disk you want in the drive.
        if (s_diskHooks->mount && s_diskHooks->mount(drive, made) != 0)
            showMessageBox("Could not open that disk.", CRED);
        return;
    }

    // disk_mount() reports a failure by printing onto the emulated screen, which nobody
    // would see until the menu closes, so the result is checked and shown here instead.
    int image = choice == 0 ? -1 : choice - firstImage;    // <no disk>: eject
    if (s_diskHooks->mount && s_diskHooks->mount(drive, image) != 0)
        showMessageBox("Could not open that disk.", CRED);
}

// =====================================================================================
// Cassette prompts, driven by the console rather than by the menu.
//
// SAVE CS1 and OLD CS1 carry no filename - the TI cassette device takes only a device
// name - so there is nothing to pick a file from until the console actually asks. The
// emulator spots that from the DSR's first CRU access and calls in here, which is the
// same moment the console is telling the user to press RECORD or PLAY.
// =====================================================================================

// Tapes only: OLD CS1 is asking to be fed, so there is nothing to do here but choose one
// and start playing it.
static bool cassettePickTape()
{
    int n = s_cassetteHooks->get_num_tapes ? s_cassetteHooks->get_num_tapes() : 0;
    if (n <= 0)
    {
        showMessageBox("No tapes found in", CWHITE, s_cassetteHooks->folder ? s_cassetteHooks->folder : "/saves/ti99/tapes");
        return false;
    }
    if (n > MENU_PICK_MAX_ITEMS) n = MENU_PICK_MAX_ITEMS;

    const char *items[MENU_PICK_MAX_ITEMS];
    for (int i = 0; i < n; i++) items[i] = s_cassetteHooks->get_tape_name(i);

    int sel = s_cassetteHooks->get_selected ? s_cassetteHooks->get_selected() : 0;
    int choice = menuPickFromList("Insert a tape:", items, n, sel);
    if (choice < 0) return false;

    return (s_cassetteHooks->commit(choice, CAS_MODE_PLAY, nullptr) == 0);
}


// ---------------------------------------------------------------------------
// Prompts usable from a running game (i.e. after menu() has returned and freed
// its screen buffer). Both allocate their own, the way menuCassettePrompt does.
//
// menuNoticeScreen() deliberately leaves its text on screen: it renders into
// the framebuffer and returns, so a caller that is about to do something long
// and un-interruptible -- writing a ROM to flash, say -- can put a message up
// and then keep updating only a progress bar over the top of it.
// ---------------------------------------------------------------------------
static bool menuScreenBegin(int *margintop, int *marginbottom)
{
    screenBuffer = (charCell *)Frens::f_malloc(screenbufferSize);
    if (!screenBuffer) return false;
    menuApplyOverscan(settings.flags.menuOverscan);
    Frens::Video::marginsSuspend(*margintop, *marginbottom);
    scaleMode8_7_ = Frens::applyScreenMode(ScreenMode::NOSCANLINE_1_1);
    return true;
}

static void menuScreenEnd(int margintop, int marginbottom, bool restoreMode)
{
    menuStreamEnd();
    Frens::f_free((void *)screenBuffer);
    screenBuffer = nullptr;
#if FRENS_GFX_MENU
    MenuGfx::end();
#endif
    if (restoreMode)
        scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode);
    Frens::Video::marginsRestore(margintop, marginbottom);
}

#if FRENS_GFX_MENU
// A message on a screen of its own: no game and no list behind it. Empty lines are left out.
static void gfxStandAlone(MenuGfx::Message m, bool yesNo)
{
    int n = 0;
    for (int i = 0; i < m.count; i++)
        if (m.lines[i])
            m.lines[n++] = m.lines[i];
    m.count = n;
    char keys[24];
    snprintf(keys, sizeof(keys), "%s Yes  %s No", buttonLabel1, buttonLabel2);
    if (yesNo)
        m.keys = keys;
    s_gfxClear = true;
    gfxMessage(m);
}
#endif

bool menuConfirmPrompt(const char *line1, const char *line2, const char *line3)
{
    int mt = 0, mb = 0;
    if (!menuScreenBegin(&mt, &mb)) return false;

    ClearScreen(settings.bgcolor);
    int row = SCREEN_ROWS / 2 - 3;
    if (line1) putText(centerColClamped(strlen(line1)), row++, line1, settings.fgcolor, settings.bgcolor);
    if (line2) putText(centerColClamped(strlen(line2)), row++, line2, settings.fgcolor, settings.bgcolor);
    if (line3) putText(centerColClamped(strlen(line3)), row++, line3, settings.fgcolor, settings.bgcolor);

    char tmp[16];
    getButtonLabels(buttonLabel1, buttonLabel2);
    row++;
    snprintf(tmp, sizeof(tmp), "%s:Yes", buttonLabel1);
    putText(centerColClamped(strlen(tmp)), row++, tmp, settings.fgcolor, settings.bgcolor);
    snprintf(tmp, sizeof(tmp), "%s:No_", buttonLabel2);
    putText(centerColClamped(strlen(tmp)), row++, tmp, settings.fgcolor, settings.bgcolor);
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
        gfxStandAlone({nullptr, {line1, line2, line3}, 3, false, nullptr}, true);
#endif

    waitForNoButtonPress();
    bool yes = false;
    DWORD waitPad;
    while (true)
    {
        drawAllLines(-1);
        RomSelect_PadState(&waitPad);
        Menu_LoadFrame();
        if (waitPad & A) { yes = true;  break; }
        if (waitPad & B) { yes = false; break; }
    }
    waitForNoButtonPress();
    menuScreenEnd(mt, mb, true);
    return yes;
}

void menuNoticeScreen(const char *line1, const char *line2,
                      const char *line3, const char *line4)
{
    int mt = 0, mb = 0;
    if (!menuScreenBegin(&mt, &mb)) return;

    ClearScreen(settings.bgcolor);
    int row = SCREEN_ROWS / 2 - 5;
    if (line1) putText(centerColClamped(strlen(line1)), row++, line1, settings.fgcolor, settings.bgcolor);
    if (line2) putText(centerColClamped(strlen(line2)), row++, line2, settings.fgcolor, settings.bgcolor);
    if (line3) putText(centerColClamped(strlen(line3)), row++, line3, settings.fgcolor, settings.bgcolor);
    if (line4) putText(centerColClamped(strlen(line4)), row++, line4, settings.fgcolor, settings.bgcolor);
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
        gfxStandAlone({nullptr, {line1, line2, line3, line4}, 4, false, nullptr}, false);
#endif
    drawAllLines(-1);
    Menu_LoadFrame();

    /* Screen mode is deliberately NOT restored: the caller is about to draw a
     * progress bar straight into this framebuffer and needs the geometry the
     * text was laid out in. */
    menuScreenEnd(mt, mb, false);
}

bool menuCassettePrompt(int wantRecord)
{
    if (!s_cassetteHooks || !s_cassetteHooks->commit) return false;

    // Same screen setup showSettingsMenu does when it is opened from a running game.
    int margintop = 0, marginbottom = 0;
    screenBuffer = (charCell *)Frens::f_malloc(screenbufferSize);
    if (!screenBuffer) return false;
    menuApplyOverscan(settings.flags.menuOverscan);
    Frens::Video::marginsSuspend(margintop, marginbottom);
    scaleMode8_7_ = Frens::applyScreenMode(ScreenMode::NOSCANLINE_1_1);
#if FRENS_GFX_MENU
    gfxOverGame();
#endif

    if (s_cassetteHooks->refresh) s_cassetteHooks->refresh();

    bool ok = false;
    if (wantRecord)
    {
        // This is where a tape gets its label: the console has just started writing and
        // will not tell us a name, because there is no name to tell.
        char label[TAPE_LABEL_MAX] = {0};
        if (s_cassetteHooks->default_name) s_cassetteHooks->default_name(label, sizeof(label));

        bool go = true;
        if (io::getCurrentKeyboardState().connected)
            go = showTextEntry("Label this tape:", label, sizeof(label));

        // (one record entry: the machine's own format, else the TI's WAV)
        int recMode = s_cassetteHooks->record_label ? CAS_MODE_REC_CAS : CAS_MODE_REC_WAV;
        if (go && s_cassetteHooks->name_exists && s_cassetteHooks->name_exists(label, recMode))
            go = showDialogYesNo("Tape exists. Overwrite?");

        if (go)
        {
            ok = (s_cassetteHooks->commit(-1, recMode, label) == 0);
            if (!ok) showMessageBox("Could not start recording.", CWHITE);
        }
    }
    else
    {
        ok = cassettePickTape();
    }

#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
        gfxBackToGame();
    else
#endif
    ClearScreen(CBLACK);
    waitForNoButtonPress();
    menuStreamEnd();
    Frens::f_free((void *)screenBuffer);
    screenBuffer = nullptr;
#if FRENS_GFX_MENU
    MenuGfx::end();
#endif
    scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode);
    Frens::Video::marginsRestore(margintop, marginbottom);
    return ok;
}

#if FRENS_GFX_MENU
// An application without a metadata pack has no box art to show, and no link to a pack: the list
// then always has the full width.
static bool __attribute__((noinline)) gfxArtOffered()
{
    MenuGfx::Splash page = {};
    splashPage(page);
    return page.metadata || isArtWorkEnabled();
}

// The panel of the settings shows the options in groups, each with a heading but the first
static const char *const s_settingGroups[] = {"", "Display", "Sound", "Controls", "Disk System",
#if FRENS_DIP_SWITCHES == 1
                                              "DIP switches (restart the game)",
#elif FRENS_DIP_SWITCHES
                                              "DIP switches and options",
#else
                                              "Emulator specific",
#endif
                                              "Menu", "System"};
static int settingGroup(int option)
{
    switch (option)
    {
    case MOPT_SCREENMODE:
    case MOPT_SCANLINES:
    case MOPT_SCANLINE_TYPE:
    case MOPT_FPS_OVERLAY:
    case MOPT_FRAMESKIP:
    case MOPT_DISPLAY_MODE:
    case MOPT_SPRITE_LIMIT:
    case MOPT_NES_PALETTE:
    case MOPT_TATE_MODE:
    case MOPT_TEAR_FREE:
#if LCD_ST7789
    case MOPT_LCD_INVERT:
#endif
        return 1;
    case MOPT_AUDIO_ENABLE:
    case MOPT_EXTERNAL_AUDIO:
    case MOPT_VOLUME_CONTROL:
    case MOPT_FRUITJAM_VUMETER:
        return 2;
    case MOPT_RAPID_FIRE_ON_A:
    case MOPT_RAPID_FIRE_ON_B:
    case MOPT_BUTTON_LAYOUT:
    case MOPT_GENESIS_PAD:
        return 3;
    case MOPT_AUTO_INSERT_FDS_DISK_A:
    case MOPT_AUTO_SWAP_FDS_DISK:
        return 4;
    case MOPT_DMG_PALETTE:
    case MOPT_BORDER_MODE:
    case MOPT_FM_AUDIO:
    case MOPT_CASSETTE:
    case MOPT_DISK:
    case MOPT_SERIAL_KEYBOARD:
        return 5;
    case MOPT_FONT_COLOR: // the theme, here
    case MOPT_BOX_ART:
    case MOPT_MENU_TUNE:
    case MOPT_MENU_CLICKS:
    case MOPT_MENU_OVERSCAN:
        return 6;
    case MOPT_OVERCLOCK:
    case MOPT_DISABLE_PSRAM:
    case MOPT_SYSTEM_INFO:
    case MOPT_DATE_TIME:
    case MOPT_CONTROLLER_TEST:
    case MOPT_REBOOT:
    case MOPT_ENTER_BOOTSEL_MODE:
    case MOPT_USB_DRIVE_MODE:
        return 7;
    default: // the emulator's own options, which it keeps in a settings file of its own
        return option >= MOPT_COUNT ? 5 : 0;
    }
}

// Puts the options in the order of their groups and leaves out the second menu color: the theme
// takes the place of both. Returns how many are left.
static int groupSettings(int *options, int count)
{
    int n = 0;
    for (int i = 0; i < count; i++)
    {
        const int option = options[i], group = settingGroup(option);
        if (option == MOPT_FONT_BACK_COLOR)
            continue;
        int at = n++;
        for (; at > 0 && settingGroup(options[at - 1]) > group; at--)
            options[at] = options[at - 1];
        options[at] = option;
    }
    return n;
}

// An option that opens or does something when it is chosen
static bool settingIsAction(int option)
{
    return option == MOPT_EXIT_GAME || option == MOPT_RESET_GAME || option == MOPT_REBOOT_TO_LOADER || option == MOPT_SAVE_RESTORE_STATE ||
           option == MOPT_RECENT_GAMES || option == MOPT_CONTROLLER_TEST || option == MOPT_REBOOT ||
           option == MOPT_ENTER_BOOTSEL_MODE || option == MOPT_USB_DRIVE_MODE || option == MOPT_DATE_TIME || option == MOPT_CASSETTE || option == MOPT_SYSTEM_INFO;
}

// How an option is drawn: a switch, a slider, a value to choose
static MenuGfx::Setting gfxSetting(int option, const char *label, const char *value, const struct settings &working)
{
    using S = MenuGfx::Setting;
    static const char *const switches[][2] = {{"OFF", "ON"}, {"NO", "YES"}, {"Disable", "Enable"}};
    if (option == MOPT_FONT_COLOR)
        return {S::CHOICE, "Theme", MenuGfx::themes[working.lcd.menuTheme % MenuGfx::THEMES].name, 0};
    if (option == MOPT_NES_PALETTE) // below their heading these can be shorter
        label = "Palette";
    if (option == MOPT_BORDER_MODE)
        label = "Border";
    if (option == MOPT_AUTO_INSERT_FDS_DISK_A)
        label = "Insert disk 1 at start";
    if (option == MOPT_AUTO_SWAP_FDS_DISK)
        label = "Swap side automatically";
    if (option == MOPT_VOLUME_CONTROL)
        return {S::SLIDER, label, value, (working.volumeLevel - FRENS_VOLUME_MIN) * 100 / (FRENS_VOLUME_MAX - FRENS_VOLUME_MIN)};
    if (settingIsAction(option))
        return {S::ACTION, label, value, 0};
    const char *const *names = option >= MOPT_COUNT ? s_emuOptions[option - MOPT_COUNT].choice_names : nullptr;
    if (names && s_emuOptions[option - MOPT_COUNT].count != 2)
        return {S::CHOICE, label, value, 0};
    for (auto &sw : switches)
        for (int on = 0; on < 2; on++)
            if (names ? !strcasecmp(names[0], sw[0]) && !strcasecmp(names[1], sw[1]) && value == names[on] : !strcmp(value, sw[on]))
                return {S::SWITCH, label, value, on};
    return {S::CHOICE, label, value, 0};
}

// The texts of the panel and what part of the list it shows. selected -1: the buttons.
static void __attribute__((noinline)) gfxSettings(MenuGfx::Settings &panel, const int *options, int count, int selected, int button, bool changed, const struct settings &working)
{
    static const char *const buttonHelp[] = {"Take back what was changed since the settings were opened", "Set everything back to the defaults"};
    static char keys[56]; // the panel keeps a pointer
    int n;
    const int option = selected < 0 ? -1 : options[selected];
    char ok[2], back[2];
    bool heading = false;
    // The changes are saved when the settings are closed
    const char *const leave = changed ? "Save" : "Back";

    getButtonLabels(ok, back);
    panel.title = "Settings";
    panel.note = gfxDisplayName();
    panel.button = button;
    panel.changed = changed;
    panel.count = 0;
    panel.selected = -1;
    for (int i = 0, group = 0; i < count; i++)
    {
        const bool first = settingGroup(options[i]) != group;
        group = settingGroup(options[i]);
        panel.count += first;
        if (i == selected)
        {
            panel.selected = panel.count;
            heading = first;
        }
        panel.count++;
    }

    if (option < 0)
    {
        panel.help = button || changed ? buttonHelp[button] : "Nothing was changed";
        snprintf(keys, sizeof(keys), "<> Choose  %s Confirm  %s %s", ok, back, leave);
    }
    else
    {
        panel.help = option >= MOPT_COUNT            ? s_emuOptions[option - MOPT_COUNT].description
                     : option == MOPT_FONT_COLOR     ? "The colors of this menu"
                     : option == MOPT_NES_PALETTE && s_paletteList->descriptions && working.flags.nesPalette < s_paletteList->count
                         ? s_paletteList->descriptions[working.flags.nesPalette]
#if FRENS_LCD
                     : option == MOPT_SCREENMODE ? "How the game picture fills the screen" // the LCD's views, no scanlines
#endif
                                                 : g_settings_descriptions[option];
        if (settingIsAction(option))
            n = snprintf(keys, sizeof(keys), "%s Select  %s %s", ok, back, leave);
        else if (option == MOPT_FDS_DISK_SWAP || option == MOPT_DISK)
            n = snprintf(keys, sizeof(keys), "<> Choose  %s Select  %s %s", ok, back, leave);
        else
            n = snprintf(keys, sizeof(keys), "<> Change  %s %s", back, leave);
        if (changed) // SELECT goes to that button
            snprintf(keys + n, sizeof(keys) - n, "  %s Undo", getSelectLabel());
    }
    panel.keys = keys;
    panel.rows = MenuGfx::settingsRows(panel);
    if (selected >= 0)
        panel.first = MenuGfx::scrollTo(panel.first, panel.selected, panel.rows, panel.count, heading);
    else
        panel.first = MenuGfx::scrollTo(panel.first, panel.first, panel.rows, panel.count, false);
}
#endif

int showSettingsMenu(bool calledFromGame)
{
    bool settingsChanged = false;
    int rval = 0;
    int margintop = 0;
    int marginbottom = 0;
    settingsActive = true;
    // The Volume tune never outlives the menu, whichever way it is left.
    struct VolumeTuneStop
    {
        ~VolumeTuneStop() { volumetune::stop(); }
    } volumeTuneStop;
#if FRENS_GFX_MENU
    GfxSoundDrain soundDrain{calledFromGame};
#endif
    // Re-seed the FDS preview from the live current side on every menu
    // open. The render switch fills it in on first draw.
    s_fdsPendingChoice = -1;

    // The media rows need only their folders rescanned - each list is built when its
    // overlay opens. Scanning here rather than from the redraw lambda keeps SD access off
    // the per-frame path, where it would stall the menu.
    if (s_cassetteHooks && s_cassetteHooks->refresh) s_cassetteHooks->refresh();
    if (s_diskHooks && s_diskHooks->refresh) s_diskHooks->refresh();


    // #if HSTX
    //     if (settings.flags.useDVIModeForHDMI)
    //     {
    //         video_output_request_resync();
    //     }
    // #endif
    // Allocate screen buffer if called from game
    if (calledFromGame)
    {
#if 0
        assert(altscreenBufferSize >= screenbufferSize);
        FIL fil;
        FRESULT fr;
        size_t bw;
        fr = f_open(&fil, "/swapfile.DAT", FA_WRITE | FA_CREATE_ALWAYS);
        if (fr == FR_OK) {
            
            fr = f_write(&fil, altscreenBuffer, altscreenBufferSize, &bw);
            if (fr != FR_OK || bw != altscreenBufferSize) {
                printf("Error writing swapfile.DAT: %d, written %d bytes\n", fr, bw);
            } else {
                printf("Wrote %d bytes to swapfile.DAT\n", bw);
            }
            f_close(&fil);
            printf("%d bytes successfully written to swapfile.DAT.\n", altscreenBufferSize);
        } else {
            printf("Error opening swapfile.DAT for writing: %d\n", fr);
        }
        // exit if file operation failed
        if (fr != FR_OK || bw != altscreenBufferSize) {
            return 0;
        }
        screenBuffer = (charCell *)altscreenBuffer;
#else
        screenBuffer = (charCell *)Frens::f_malloc(screenbufferSize);
#if ENABLE_VU_METER
        turnOffAllLeds();
#endif
#endif
        menuApplyOverscan(settings.flags.menuOverscan);
        Frens::Video::marginsSuspend(margintop, marginbottom);
#if FRENS_VIDEO_HAS_MARGINS
        printf("Top margin: %d, bottom margin: %d\n", margintop, marginbottom);
#endif
        scaleMode8_7_ = Frens::applyScreenMode(ScreenMode::NOSCANLINE_1_1);
    }
#if FRENS_GFX_MENU
    const bool graphic = Frens::Video::fbActive();
    gfxLayout(settings.lcd.menuTheme);
#endif

    // Local working copy of settings.
    struct settings *workingDyn = (struct settings *)Frens::f_malloc(sizeof(settings));
    if (!workingDyn)
    {
        return false; // allocation failed
    }
    memcpy(workingDyn, &settings, sizeof(settings)); // byte-exact copy including padding for memcmp
    struct settings &working = *workingDyn; // keep existing code unchanged (reference alias)
    const bool psramOffInFlash = Frens::isPsramDisabledBySetting();
    bool workingPsramOff = psramOffInFlash; // not in settings: it lives in FlashParams
#if LCD_ST7789
    // Not in settings either: one value per handheld, in /lcd.txt. A change shows at once;
    // SAVE writes the file, leaving otherwise puts the saved value back.
    const bool invertSaved = lcd_video_get_invert();
    bool workingInvert = invertSaved;
    bool invertKeep = invertSaved;
#endif
    // Ensure current screenMode is valid; if not, pick first available
#if FRENS_VIDEO_PICODVI
    {
        int cur = static_cast<int>(working.screenMode);
        if (cur < 0 || cur > 3 || !g_available_screen_modes[cur])
        {
            // find first available
            for (int i = 0; i < 4; ++i)
            {
                if (g_available_screen_modes[i])
                {
                    working.screenMode = static_cast<ScreenMode>(i);
                    break;
                }
            }
        }
    }
#endif

    // Screen row indices:
    // 0: Title (non-selectable)
    // 1..visibleCount: options
    // visibleCount+1: SAVE
    // visibleCount+2: CANCEL
    // visibleCount+3: DEFAULT
    // Not on the stack: it is 4 KB, with the file list above this and FatFs below.
    struct Lists
    {
        int visibleIndices[MOPT_COUNT + MENU_MAX_EMULATOR_OPTIONS];
        int emuChoice[MENU_MAX_EMULATOR_OPTIONS];
    };
    Lists *const lists = (Lists *)Frens::f_malloc(sizeof(Lists));
    int *const visibleIndices = lists->visibleIndices;
    // The emulator's own settings, edited here and handed back on SAVE
    int *const emuChoice = lists->emuChoice;
    for (int k = 0; k < s_emuOptionCount; ++k)
    {
        emuChoice[k] = emuOptionInEffect(k);
    }
    int visibleCount = 0;
    // FDS disk swap goes first so it's auto-selected when an FDS game
    // is running and the BIOS prompts the user to flip the disk.
    if (g_settings_visibility[MOPT_FDS_DISK_SWAP] > 0)
    {
        visibleIndices[visibleCount++] = MOPT_FDS_DISK_SWAP;
    }
    // Recently played is a rom-browser feature and is never offered in-game:
    // starting another game from inside a running one has no clean teardown
    // path. Gating it here keeps it out of visibleIndices entirely when the
    // in-game menu is open, so it cannot be highlighted and its handler cannot
    // run. It is forced visible instead of read from g_settings_visibility[]
    // because every emulator sizes that array [MOPT_COUNT] with a positional
    // initializer list and so leaves the new trailing entry zero. It goes near
    // the top because it is the one entry that starts a game.
    if (!calledFromGame && g_settings_visibility[MOPT_RECENT_GAMES] >= 0)
    {
        visibleIndices[visibleCount++] = MOPT_RECENT_GAMES;
    }
    for (int i = 0; i < MOPT_COUNT; ++i)
    {
        if (i == MOPT_FDS_DISK_SWAP)
        {
            // Already listed first. Its slot, right after the other FDS entries,
            // is where the sprite limit goes: that option had to be appended at
            // the end of the enum, but it belongs with the NES settings.
            if (g_settings_visibility[MOPT_SPRITE_LIMIT] > 0)
            {
                visibleIndices[visibleCount++] = MOPT_SPRITE_LIMIT;
            }
            continue;
        }
#if FRENS_LCD
        // Tear-free display takes the place of Scanlines, right under Screen Mode: it is appended
        // at the end of the enum, but it is a display option. Apps that present their frames
        // (display_sync.h) make it visible.
        if (i == MOPT_SCANLINES && g_settings_visibility[MOPT_TEAR_FREE] > 0)
        {
            visibleIndices[visibleCount++] = MOPT_TEAR_FREE;
        }
#if LCD_ST7789
        // Invert Colors follows, in every app and in game too. Forced visible, as the apps'
        // g_settings_visibility tables do not list it.
        if (i == MOPT_SCANLINES)
        {
            visibleIndices[visibleCount++] = MOPT_LCD_INVERT;
        }
        if (i == MOPT_LCD_INVERT) continue; // listed under Screen Mode above
#endif
        // Nothing to choose on an LCD (settings.cpp applyDisplayConstraints): no HDMI signal,
        // scanlines or overscan, and the DAC is the only sound output. Screen Mode offers the
        // LCD's own views, for apps with 8:7 modes. Only the option itself is left out: the
        // entries listed after it (Tate mode and the palette after Scanline Type) stay.
        const bool lcdHidden = (i == MOPT_SCREENMODE && !Frens::lcdViewsOffered()) || i == MOPT_SCANLINES ||
                               i == MOPT_SCANLINE_TYPE || i == MOPT_DISPLAY_MODE || i == MOPT_EXTERNAL_AUDIO ||
                               i == MOPT_MENU_OVERSCAN;
#else
        const bool lcdHidden = false;
#endif
        if (i == MOPT_TEAR_FREE) continue;      // LCD only, listed under Screen Mode above
        if (i == MOPT_SPRITE_LIMIT) continue;  // already handled above
        if (i == MOPT_RECENT_GAMES) continue;  // already handled above
        if (i == MOPT_MENU_OVERSCAN) continue; // listed with the menu colors, below
        if (i == MOPT_NES_PALETTE) continue;   // listed with the display options, below
        if (i == MOPT_BUTTON_LAYOUT) continue;  // listed before Rapid Fire on A, below
        if (i == MOPT_TATE_MODE) continue;      // listed under Scanline Type, below
        if (i == MOPT_DISABLE_PSRAM) continue;  // listed after the emulator's settings, below
        // The three action entries that close the list are appended after this
        // loop in a fixed order, so skip them here.
        if (i == MOPT_CONTROLLER_TEST) continue;
        if (i == MOPT_REBOOT) continue;
        if (i == MOPT_BOX_ART) continue;        // listed with the menu colors, below
        if (i == MOPT_MENU_TUNE || i == MOPT_MENU_CLICKS) continue; // the same
        if (i == MOPT_SYSTEM_INFO) continue;    // listed in the fixed tail, below
        if (i == MOPT_ENTER_BOOTSEL_MODE) continue;
        if (i == MOPT_USB_DRIVE_MODE) continue;
        if (i == MOPT_DATE_TIME) continue;      // listed in the fixed tail, below
        // Overclock is reachable only from the file-browser menu — applying it
        // mid-game would reboot the box and drop unsaved emulator state. An
        // emulator without a file browser (an arcade game) can offer it in-game
        // with a visibility of 2: it keeps no state a reboot would lose.
        const bool overclockHidden = i == MOPT_OVERCLOCK && calledFromGame && g_settings_visibility[MOPT_OVERCLOCK] < 2;
        // The button layout goes right before the rapid fire entries: it is appended
        // at the end of the enum, but it belongs with the other button settings.
        if (i == MOPT_RAPID_FIRE_ON_A && g_settings_visibility[MOPT_BUTTON_LAYOUT] > 0)
        {
            visibleIndices[visibleCount++] = MOPT_BUTTON_LAYOUT;
        }
        // The mirror of that: a disk can only be mounted against a running machine,
        // because loading a cartridge resets every drive. In-game only.
        if (i == MOPT_DISK && !calledFromGame) continue;
        // -1 is always hidden
        if (g_settings_visibility[i] >= 0 && !overclockHidden && !lcdHidden)
        {
            if (g_settings_visibility[i] || (i == MenuSettingsIndex::MOPT_EXIT_GAME || i == MenuSettingsIndex::MOPT_SAVE_RESTORE_STATE || i == MenuSettingsIndex::MOPT_RESET_GAME) && calledFromGame)
            {
                visibleIndices[visibleCount++] = i;
            }
        }
#if FRENS_GFX_MENU
        // Box art or the list alone, below the theme. In-game there is no list to see it in; an
        // arcade port with a carousel asks for it with a visibility of 1.
        if (i == MOPT_FONT_BACK_COLOR && graphic && (g_settings_visibility[MOPT_BOX_ART] > 0 || (!calledFromGame && gfxArtOffered())))
            visibleIndices[visibleCount++] = MOPT_BOX_ART;
        if (i == MOPT_FONT_BACK_COLOR && graphic)
        {
            visibleIndices[visibleCount++] = MOPT_MENU_TUNE;
            visibleIndices[visibleCount++] = MOPT_MENU_CLICKS;
        }
#endif
        // Overscan in menu goes right after the menu colors: it is appended at the end
        // of the enum, but it belongs with them. Forced visible for the same reason as
        // MOPT_RECENT_GAMES above; only -1 hides it.
        if (i == MOPT_FONT_BACK_COLOR && g_settings_visibility[MOPT_MENU_OVERSCAN] >= 0 && !FRENS_LCD)
        {
            visibleIndices[visibleCount++] = MOPT_MENU_OVERSCAN;
        }
        // Tate mode goes right under Scanline Type, whether or not that one is shown
        // (PicoDVI and LCD builds hide it): it is appended at the end of the enum, but it is a
        // display option. Only vertical arcade games show it.
        if (i == MOPT_SCANLINE_TYPE && g_settings_visibility[MOPT_TATE_MODE] > 0)
        {
            visibleIndices[visibleCount++] = MOPT_TATE_MODE;
        }
        // The palette goes right after the screen options for the same reason. Unlike
        // the overscan entry it needs the emulator's palette list, so it stays hidden
        // unless the emulator registered one and sets it visible.
        if (i == MOPT_SCANLINE_TYPE && g_settings_visibility[MOPT_NES_PALETTE] > 0 &&
            s_paletteList && s_paletteList->count > 0)
        {
            visibleIndices[visibleCount++] = MOPT_NES_PALETTE;
        }
    }
    // The emulator's own settings, after the shared ones
    for (int k = 0; k < s_emuOptionCount; ++k)
    {
        visibleIndices[visibleCount++] = MOPT_COUNT + k;
    }
    if (isPsramOptionOffered(calledFromGame))
    {
        visibleIndices[visibleCount++] = MOPT_DISABLE_PSRAM;
    }
    // Fixed tail of the list: Date & time, Controller test, Enter BOOTSEL mode, USB drive
    // mode. Their order cannot come from the loop above because the enum in
    // menu_settings.h is append-only - every emulator sizes its
    // g_settings_visibility_* array [MOPT_COUNT] with a positional initializer
    // list, so renumbering MOPT_* values would silently shift their settings.
    // Appending here keeps the enum untouched and pins the display order.
#if FRENS_GFX_MENU
    if (graphic && g_settings_visibility[MOPT_SYSTEM_INFO] >= 0)
    {
        visibleIndices[visibleCount++] = MOPT_SYSTEM_INFO;
    }
#endif
#if FRENS_RTC
    // Date & time sets the board's real-time clock. Rom browser only: a running game may
    // be counting its cartridge clock from the board's (S-RTC), and moving the board's
    // clock under it would make the game's clock jump. Shown only when the chip answered
    // at boot, so a board without one looks as before. Forced visible like
    // MOPT_RECENT_GAMES above; only -1 hides it.
    if (!calledFromGame && frens_rtc_present() && g_settings_visibility[MOPT_DATE_TIME] >= 0)
    {
        visibleIndices[visibleCount++] = MOPT_DATE_TIME;
    }
#endif
    if (g_settings_visibility[MOPT_CONTROLLER_TEST] > 0)
    {
        visibleIndices[visibleCount++] = MOPT_CONTROLLER_TEST;
    }
    if (g_settings_visibility[MOPT_ENTER_BOOTSEL_MODE] > 0)
    {
        visibleIndices[visibleCount++] = MOPT_ENTER_BOOTSEL_MODE;
    }
#if FRENS_USB_MSC
    // USB drive mode hands the raw SD card to a PC, so it is a rom-browser
    // feature only: in-game there are save files open and the rom is mapped out
    // of flash, and letting a host rewrite the card underneath corrupts both.
    // Leaving it out of visibleIndices when the in-game menu is open means it
    // cannot be highlighted and its handler cannot run. It is forced visible
    // rather than read from g_settings_visibility[] for the same reason as
    // MOPT_RECENT_GAMES above: sibling emulators leave the trailing entry zero.
    if (!calledFromGame || FRENS_FORCE_USB_MSC_IN_SETTINGS)
    {
        visibleIndices[visibleCount++] = MOPT_USB_DRIVE_MODE;
    }
#endif
    // Last. Forced visible for the same reason as MOPT_RECENT_GAMES above. Not beside Return to
    // boot loader: a restart ends in the loader's picker too.
    if (g_settings_visibility[MOPT_REBOOT] >= 0 && g_settings_visibility[MOPT_REBOOT_TO_LOADER] <= 0)
    {
        visibleIndices[visibleCount++] = MOPT_REBOOT;
    }
    bool rebootAsked = false; // in a game: chosen once, the help line asks for the second time
    static const char *const rebootWarning = "Progress is lost. Press again to reboot";
#if FRENS_GFX_MENU
    MenuGfx::Settings panel = {};
    int shownTheme = settings.lcd.menuTheme;
    if (graphic)
    {
        visibleCount = groupSettings(visibleIndices, visibleCount);
        if (calledFromGame)
            gfxOverGame();
    }
#endif
    // Layout rows (option list is a scrollable window of optionWindowSize rows):
    //   title, blank,
    //   upIndicatorRow,
    //   rowStartOptions .. rowStartOptions+optionWindowSize-1 (option slots),
    //   downIndicatorRow,
    //   blank,
    //   actionRowScreen (SAVE / CANCEL / DEFAULT),
    //   blank,
    //   helpRowScreen (option description),
    //   bottom-anchored hint lines at SCREEN_ROWS-3 .. SCREEN_ROWS-1.
    // The option window takes every row the others leave free: 19 on the full screen, 17 when
    // the overscan setting blanks the top and bottom row. That setting is previewed while the
    // menu is open, so redraw() recomputes the rows below rowStartOptions on every frame.
    // The color palette is not part of the layout: while one of the menu colors is highlighted
    // it is drawn in a box above the action row, over whatever is there. The NES palette
    // description uses the same box.
    const int rowStartOptions   = 3;
    const int upIndicatorRow    = rowStartOptions - 1;
    int optionWindowSize        = 0;
    int downIndicatorRow        = 0;
    int actionRowScreen         = 0;
    int helpRowScreen           = 0;
    // That box: a blank row, the 4 rows of the color grid or of the description, and a
    // blank row, the last one being the spacer above the action row.
    int boxStartRow             = 0;
    const int boxRowCount       = 6;
    const int paletteRowCount   = 4;
    int  selectedOptionIndex = 0;                   // logical 0..visibleCount-1
    int  firstVisibleOption  = 0;                   // scroll offset
    bool onActionRow         = (visibleCount == 0); // no options -> start on action row
    int  actionSubSelect     = 0;                   // 0=SAVE, 1=CANCEL, 2=DEFAULT
    exitMenu = false;
    bool applySettings = false; // true when SAVE, false when CANCEL
#if FRENS_GFX_MENU
    // The graphical settings have no SAVE: leaving them saves what was changed, in one go. What
    // restarts the board waits until that is done.
    int restartWith = -1; // MOPT_REBOOT, MOPT_ENTER_BOOTSEL_MODE or MOPT_REBOOT_TO_LOADER
#endif
    bool mediaChanged = false;  // a PC wrote to the card in USB drive mode
    auto isColorOption = [](int opt)
    {
        return opt == MOPT_FONT_COLOR || opt == MOPT_FONT_BACK_COLOR;
    };
    // lambda to redraw the entire menu
    auto redraw = [&]()
    {
        getButtonLabels(buttonLabel1, buttonLabel2);
        // Preview the overscan setting while it is being changed; on exit it goes back
        // to the saved value.
        menuApplyOverscan(working.flags.menuOverscan);
        optionWindowSize = SCREEN_ROWS - 11;
        downIndicatorRow = rowStartOptions + optionWindowSize;
        actionRowScreen  = downIndicatorRow + 2;
        helpRowScreen    = actionRowScreen + 2;
        boxStartRow      = actionRowScreen - boxRowCount;
        // Keep the scroll offset valid for the window size just computed. The entries that
        // must stay on screen are the selection, or on a menu color both color rows (they are
        // adjacent in visibleIndices) - and then above the box with the color grid or the NES
        // palette description, which covers the last option rows while it is up.
        const int maxFirst = (visibleCount > optionWindowSize) ? visibleCount - optionWindowSize : 0;
        if (firstVisibleOption > maxFirst)
            firstVisibleOption = maxFirst;
        bool colorSelected = false;
        bool paletteSelected = false; // the NES palette option: its description covers the last option rows too
        int keepFirst = selectedOptionIndex;
        int keepLast  = selectedOptionIndex;
        if (!onActionRow && visibleCount > 0)
        {
            colorSelected = isColorOption(visibleIndices[selectedOptionIndex]);
            paletteSelected = visibleIndices[selectedOptionIndex] == MOPT_NES_PALETTE;
            int keepWindow = optionWindowSize;
            if (colorSelected)
            {
                if (keepFirst > 0 && isColorOption(visibleIndices[keepFirst - 1]))
                    keepFirst--;
                if (keepLast < visibleCount - 1 && isColorOption(visibleIndices[keepLast + 1]))
                    keepLast++;
            }
            if (colorSelected || paletteSelected)
            {
                keepWindow -= downIndicatorRow - boxStartRow; // option rows under the box
            }
            if (keepFirst < firstVisibleOption)
                firstVisibleOption = keepFirst;
            if (keepLast >= firstVisibleOption + keepWindow)
                firstVisibleOption = keepLast - keepWindow + 1;
        }
        ClearScreen(CWHITE); // Always white background
#if FRENS_GFX_MENU
        int panelRow = 0, panelGroup = 0;
        if (graphic)
        {
            // The panel scrolls by itself: its headings are rows too. The loop below goes over
            // all options and draws those that are in sight.
            firstVisibleOption = 0;
            optionWindowSize = visibleCount;
            if (shownTheme != working.lcd.menuTheme)
            {
                shownTheme = working.lcd.menuTheme;
                gfxLayout(shownTheme);
                s_gfxClear = true; // the rom browser behind the panel has the other colors
            }
            gfxSettings(panel, visibleIndices, visibleCount, onActionRow ? -1 : selectedOptionIndex, actionSubSelect, settingsChanged, working);
            if (rebootAsked)
                panel.help = rebootWarning;
            gfxPanel(panel);
        }
#endif

        int row = 0;
        showhdmilabel();
        // Centered Title
        constexpr int titleLen = 13; // "-- Settings --"
        int titleCol = (SCREEN_COLS - titleLen) / 2;
        if (titleCol < 0)
            titleCol = 0;
        putText(titleCol, row++, "-- Settings --", CBLACK, CWHITE);
        // Blank spacer line
        putText(0, row++, "", CBLACK, CWHITE);
        // Up-scroll indicator (centered): shown when there are options above the window
        putText(SCREEN_COLS / 2, upIndicatorRow,
                (firstVisibleOption > 0) ? "^" : " ", CBLACK, CWHITE);
        // Render the visible option window (up to optionWindowSize entries)
        row = rowStartOptions;
        const int lastVi = (firstVisibleOption + optionWindowSize < visibleCount)
                               ? firstVisibleOption + optionWindowSize
                               : visibleCount;
        for (int vi = firstVisibleOption; vi < lastVi; ++vi)
        {
            int optIndex = visibleIndices[vi];
            const char *label = "";
            const char *value = "";
#if FRENS_GFX_MENU
            if (graphic)
            {
                if (settingGroup(optIndex) != panelGroup)
                {
                    panelGroup = settingGroup(optIndex);
                    MenuGfx::drawSetting(panel, panelRow++, {MenuGfx::Setting::GROUP, s_settingGroups[panelGroup], "", 0}, gfxPaint());
                }
                if (panelRow < panel.first || panelRow >= panel.first + panel.rows)
                {
                    panelRow++;
                    continue;
                }
            }
#endif
            if (optIndex >= MOPT_COUNT)
            {
                int k = optIndex - MOPT_COUNT;
                label = s_emuOptions[k].label;
                value = emuOptionValue(k, emuChoice[k]);
            }
            else switch (optIndex)
            {
            case MenuSettingsIndex::MOPT_EXIT_GAME:
            {
                if (calledFromGame)
                {
                    label = "Quit game";
                }
                else
                {
                    label = "Back to main menu";
                }
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_RESET_GAME:
            {
                label = "Reset game";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_REBOOT:
            {
                label = "Reboot";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_SYSTEM_INFO:
            {
                label = "System info";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_BOX_ART:
            {
                label = g_settings_visibility[MOPT_BOX_ART] > 0 ? "Pictures in list" : "Box art in list";
#if FRENS_GFX_MENU
                value = working.lcd.menuHideArt ? "OFF" : "ON";
#endif
                break;
            }
#if FRENS_GFX_MENU
            case MenuSettingsIndex::MOPT_MENU_TUNE:
                label = "Startup tune";
                value = working.lcd.menuNoTune ? "OFF" : "ON";
                break;
            case MenuSettingsIndex::MOPT_MENU_CLICKS:
                label = "Button clicks";
                value = working.lcd.menuClicks ? "ON" : "OFF";
                break;
#endif
             case MenuSettingsIndex::MOPT_ENTER_BOOTSEL_MODE:
            {


                label = "Enter BOOTSEL Mode";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_CONTROLLER_TEST:
            {
                label = "Controller Test";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_RECENT_GAMES:
            {
                label = "Recently played";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_USB_DRIVE_MODE:
            {
                label = "USB drive mode";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_DATE_TIME:
            {
                // Read from the system clock on every redraw, so the row ticks; no I2C.
                static char dateTimeBuf[24];
                label = "Date & time";
                time_t now = frens_rtc_now();
                if (now)
                {
                    struct tm t;
                    frens_rtc_to_tm(now, &t);
                    snprintf(dateTimeBuf, sizeof(dateTimeBuf), "%s %02d/%02d/%04d %02d:%02d",
                             frens_rtc_wday_name(t.tm_wday), t.tm_mday, t.tm_mon + 1,
                             t.tm_year + 1900, t.tm_hour, t.tm_min);
                    value = dateTimeBuf;
                }
                else
                {
                    value = "Not set";
                }
                break;
            }
            case MenuSettingsIndex::MOPT_REBOOT_TO_LOADER:
            {
                label = "Return to boot loader";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_SAVE_RESTORE_STATE:
            {
                label = "Save/Load State";
                value = "";
                break;
            }
            case MenuSettingsIndex::MOPT_SCREENMODE:
            {
                label = "Screen Mode";
#if FRENS_LCD
                // The LCD's own views (settings.lcd.view) in place of the HDMI modes
                switch (working.lcd.view)
                {
                case (uint8_t)LcdView::ASPECT_8_7:
                    value = "8:7";
                    break;
                case (uint8_t)LcdView::FULL_WIDTH:
                    value = "FULL WIDTH";
                    break;
                default:
                    value = "ORIGINAL";
                    break;
                }
#else
                switch (working.screenMode)
                {
                case ScreenMode::SCANLINE_1_1:
                    value = "1:1 SCANLINES";
                    break;
                case ScreenMode::SCANLINE_8_7:
                    value = "8:7 SCANLINES";
                    break;
                case ScreenMode::NOSCANLINE_1_1:
                    value = "1:1 NO SCANLINES";
                    break;
                case ScreenMode::NOSCANLINE_8_7:
                    value = "8:7 NO SCANLINES";
                    break;
                default:
                    value = "?";
                    break;
                }
                // If current mode is not available show marker
                if (!g_available_screen_modes[static_cast<int>(working.screenMode)])
                {
                    value = "None"; // fallback when all disabled
                }
#endif
                break;
            }
            case MenuSettingsIndex::MOPT_SCANLINES:
            {
#if HSTX
                label = "Scanlines";
                value = working.flags.scanlineOn ? "ON" : "OFF";
#else
                // When !HSTX the scanlines are encoded in screen mode and this option is hidden via visibility array.
                label = "Scanlines";
                value = "-";
#endif
                break;
            }
            case MenuSettingsIndex::MOPT_SCANLINE_TYPE:
            {
                label = "Scanline Type";
                if (working.screenMode == ScreenMode::SCANLINE_8_7)
                {
                    value = "Simple";
                }
                else
                {
                    switch ((ScanlineType)working.scanlineType)
                    {
                    case ScanlineType::SIMPLE:
                        value = "Simple";
                        break;
                    case ScanlineType::LCD:
                        value = "LCD";
                        break;
                    default:
                        value = "?";
                        break;
                    }
                }
                break;
            }
            case MenuSettingsIndex::MOPT_FPS_OVERLAY:
            {
                label = "Framerate Overlay";
                value = working.flags.displayFrameRate ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_AUDIO_ENABLE:
            {
                label = "Audio enabled";
                value = working.flags.audioEnabled ? "ON" : "OFF";
                break;
            }
              case MenuSettingsIndex::MOPT_DISPLAY_MODE:
            {
                label = "Display Mode";
                value = working.flags.useDVIModeForHDMI ? "DVI" : "HDMI";
                break;
            }
            case MenuSettingsIndex::MOPT_EXTERNAL_AUDIO:
            {
                label = "External Audio";
                value = working.flags.useExtAudio ? "Enable" : "Disable";
                break;
            }
            case MenuSettingsIndex::MOPT_FONT_COLOR:
            {
                label = "Menu Font Color";
                snprintf(valueBuf, sizeof(valueBuf), "%d", working.fgcolor);
                value = valueBuf;
                break;
            }
            case MenuSettingsIndex::MOPT_FONT_BACK_COLOR:
            {
                label = "Menu Font Back Color";
                snprintf(valueBuf, sizeof(valueBuf), "%d", working.bgcolor);
                value = valueBuf;
                break;
            }
            case MenuSettingsIndex::MOPT_MENU_OVERSCAN:
            {
                label = "Overscan fix in menu";
                switch (working.flags.menuOverscan)
                {
                case 0:
                    value = "Off";
                    break;
                case 1:
                    value = "Rows";
                    break;
                default:
                    value = "Rows & columns";
                    break;
                }
                break;
            }
            case MenuSettingsIndex::MOPT_GENESIS_PAD:
            {
                label = "Genesis pad";
                switch (working.flags.genesisPad)
                {
                case 0:
                    value = "Auto";
                    break;
                case 1:
                    value = "3 button";
                    break;
                default:
                    value = "6 button";
                    break;
                }
                break;
            }
            case MenuSettingsIndex::MOPT_FRUITJAM_VUMETER:
            {
                label = "Fruit Jam VU Meter";
                value = working.flags.enableVUMeter ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_OVERCLOCK:
            {
                label = "Overclock";
                value = working.flags.overclock ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_DISABLE_PSRAM:
            {
                label = "Disable PSRAM";
                value = workingPsramOff ? "YES" : "NO";
                break;
            }
            case MenuSettingsIndex::MOPT_FM_AUDIO:
            {
                label = "YM2413 FM";
                value = working.flags.useFM ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_SERIAL_KEYBOARD:
            {
                label = "Serial keyboard";
                value = working.flags.serialKeyboard ? "ON" : "OFF";
                break;
            }
            // case MenuSettingsIndex::MOPT_FRUITJAM_INTERNAL_SPEAKER:
            // {
            //     label = "Fruit Jam Internal Speaker";
            //     value = working.flags.fruitJamEnableInternalSpeaker ? "ON" : "OFF";
            //     break;
            // }
            case MenuSettingsIndex::MOPT_VOLUME_CONTROL:
            {
                label = "Volume";
                sprintf(valueBuf, "%d", working.volumeLevel);
                value = valueBuf;
                break;
            }
            case MenuSettingsIndex::MOPT_DMG_PALETTE:
            {
                label = "DMG Palette";
                switch (working.flags.dmgLCDPalette)
                {
                case 0:
                    value = "Green";
                    break;
                case 1:
                    value = "Color";
                    break;
                case 2:
                    value = "Black & White";
                    break;
                default:
                    value = "?";
                    break;
                }
                break;
            }
            case MenuSettingsIndex::MOPT_BORDER_MODE:
            {
                label = "Border Mode";
                if (FrensSettings::getEmulatorType() == FrensSettings::emulators::NGP)
                {
                    // No random borders: the console, the bezel of the game, or none
                    value = working.flags.borderMode == FrensSettings::DEFAULTBORDER ? "Neo Geo Pocket Console"
                            : working.flags.borderMode == FrensSettings::NOBORDER    ? "Off"
                                                                                     : "Game-Specific";
                    break;
                }
                switch (working.flags.borderMode)
                {
                case FrensSettings::DEFAULTBORDER:
                    value = "Super Gameboy Default";
                    break;
                case FrensSettings::RANDOMBORDER:
                    value = "Super Gameboy Random";
                    break;
                case FrensSettings::THEMEDBORDER:
                    value = "Game-Specific";
                    break;
                case FrensSettings::NOBORDER:
                    value = "Off";
                    break;
                default:
                    value = "?";
                    break;
                }
                break;
            }
            case MenuSettingsIndex::MOPT_FRAMESKIP:
            {
                label = "Frame Skip";
                value = working.flags.frameSkip ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_TEAR_FREE:
            {
                label = "Tear-free Display";
                value = working.lcd.tearFree ? "ON" : "OFF";
                break;
            }
#if LCD_ST7789
            case MenuSettingsIndex::MOPT_LCD_INVERT:
            {
                label = "Invert Colors";
                value = workingInvert ? "ON" : "OFF";
                break;
            }
#endif
            case MenuSettingsIndex::MOPT_RAPID_FIRE_ON_A:
            {
                if (strcmp(buttonLabel1, "B") == 0)
                {
                    label = "Rapid Fire on B";
                }
                else
                {
                    label = "Rapid Fire on A";
                }
                value = working.flags.rapidFireOnA ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_RAPID_FIRE_ON_B:
            {
                if (strcmp(buttonLabel2, "A") == 0)
                {
                    label = "Rapid Fire on A";
                }
                else
                {
                    label = "Rapid Fire on B";
                }
                value = working.flags.rapidFireOnB ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_AUTO_SWAP_FDS_DISK:
            {
                label = "FDS Auto Swap Disk side";
                value = working.flags.autoSwapFDS ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_AUTO_INSERT_FDS_DISK_A:
            {
                label = "FDS Auto Insert Disk 1 On Start";
                value = working.flags.autoInsertDiskA ? "ON" : "OFF";
                break;
            }
            case MenuSettingsIndex::MOPT_NES_PALETTE:
            {
                label = "NES Palette";
                // Listed only when a palette list is registered, see visibleIndices.
                const int idx = working.flags.nesPalette;
                value = (idx < s_paletteList->count) ? s_paletteList->names[idx] : "?";
                break;
            }
            case MenuSettingsIndex::MOPT_SPRITE_LIMIT:
            {
                label = "Sprite Limit (8 per line)";
                value = working.flags.removeSpriteLimit ? "OFF" : "ON";
                break;
            }
            case MenuSettingsIndex::MOPT_BUTTON_LAYOUT:
            {
                label = "Button Layout";
                value = working.flags.snesButtonLayout ? "SNES" : "NES";
                break;
            }
            case MenuSettingsIndex::MOPT_TATE_MODE:
            {
                label = "Tate mode";
                switch (working.flags.tateMode)
                {
                case 0:
                    value = "Off";
                    break;
                case 1:
                    value = "Bottom left";  // monitor turned clockwise
                    break;
                default:
                    value = "Bottom right"; // monitor turned counter-clockwise
                    break;
                }
                break;
            }
            case MenuSettingsIndex::MOPT_FDS_DISK_SWAP:
            {
                label = (s_fdsHooks && s_fdsHooks->label) ? s_fdsHooks->label : "Select disk";
                static char fdsBuf[16];
                if (!s_fdsHooks || !s_fdsHooks->get_num_sides)
                {
                    value = "N/A";
                }
                else
                {
                    int n = s_fdsHooks->get_num_sides();
                    if (s_fdsPendingChoice < 0)
                    {
                        // First render after menu open: seed pending choice
                        // from the live current side (or 0 if ejected).
                        int v = s_fdsHooks->get_swap_value();
                        s_fdsPendingChoice = (v >= n) ? 0 : v;
                    }
                    if (s_fdsPendingChoice == n)
                    {
                        value = "Reset";
                    }
                    else if (s_fdsHooks->choice_name)
                    {
                        s_fdsHooks->choice_name(s_fdsPendingChoice, fdsBuf, sizeof(fdsBuf));
                        value = fdsBuf;
                    }
                    else if (n == 1)
                    {
                        value = "Side A";
                    }
                    else
                    {
                        // 0 -> "Side A", 1 -> "Side B", ...
                        snprintf(fdsBuf, sizeof(fdsBuf), "Side %c",
                                 'A' + s_fdsPendingChoice);
                        value = fdsBuf;
                    }
                }
                break;
            }
            case MenuSettingsIndex::MOPT_CASSETTE:
            {
                label = "Cassette";
                static char casBuf[TAPE_LABEL_MAX];
                value = s_cassetteHooks ? cassetteRowLabel(casBuf, sizeof(casBuf)) : "N/A";
                break;
            }
            case MenuSettingsIndex::MOPT_DISK:
            {
                // The label carries the drive because that is what LEFT/RIGHT changes;
                // the value is what is in it. A opens the list for the drive shown.
                static char dskLabel[16];
                static char dskBuf[40];
                if (!s_diskHooks)
                {
                    label = "Disk";
                    value = "N/A";
                }
                else
                {
                    int drives = s_diskHooks->get_num_drives ? s_diskHooks->get_num_drives() : 0;
                    if (drives <= 0) drives = 1;
                    if (s_diskDrive < 0 || s_diskDrive >= drives) s_diskDrive = 0;

                    if (s_diskHooks->drive_label)
                        snprintf(dskLabel, sizeof(dskLabel), "%s", s_diskHooks->drive_label(s_diskDrive));
                    else
                        snprintf(dskLabel, sizeof(dskLabel), "Disk DSK%d", s_diskDrive + 1);
                    label = dskLabel;

                    const char *m = s_diskHooks->get_mounted_name
                                        ? s_diskHooks->get_mounted_name(s_diskDrive) : nullptr;
                    if (m && m[0])
                    {
                        snprintf(dskBuf, sizeof(dskBuf), "%s", m);
                        value = dskBuf;
                    }
                    else value = "Empty";
                }
                break;
            }
            default:
                label = "Unknown";
                value = "";
                break;
            }
#if FRENS_GFX_MENU
            if (graphic)
            {
                MenuGfx::drawSetting(panel, panelRow++, gfxSetting(optIndex, label, value, working), gfxPaint());
                continue;
            }
#endif
            snprintf(line, sizeof(line), "%s%s%s", label, (optIndex == MOPT_EXIT_GAME || optIndex == MOPT_SAVE_RESTORE_STATE || optIndex == MOPT_REBOOT || optIndex == MOPT_ENTER_BOOTSEL_MODE || optIndex == MOPT_REBOOT_TO_LOADER || optIndex == MOPT_RESET_GAME || optIndex == MOPT_CONTROLLER_TEST || optIndex == MOPT_RECENT_GAMES || optIndex == MOPT_USB_DRIVE_MODE) ? "" : ": ", value);
            putText(0, row++, line, CBLACK, CWHITE);
        }
#if FRENS_GFX_MENU
        if (graphic)
            return;
#endif
        // Down-scroll indicator (centered): shown when there are options below the window
        putText(SCREEN_COLS / 2, downIndicatorRow,
                (firstVisibleOption + optionWindowSize < visibleCount) ? "v" : " ", CBLACK, CWHITE);
        // Render SAVE / CANCEL / DEFAULT at a fixed row, with per-word highlighting
        row = actionRowScreen;
        {
            const char *saveLabel  = settingsChanged ? "SAVE*" : "SAVE";
            const char *labels[3]  = { saveLabel, "CANCEL", "DEFAULT" };
            int lens[3]            = { (int)strlen(labels[0]), (int)strlen(labels[1]), (int)strlen(labels[2]) };
            const int gap          = 2; // spaces between words
            int totalLen           = lens[0] + gap + lens[1] + gap + lens[2];
            int startCol           = (SCREEN_COLS - totalLen) / 2;
            if (startCol < 0) startCol = 0;
            int col3 = startCol;
            for (int ai = 0; ai < 3; ++ai)
            {
                int fg = (onActionRow && actionSubSelect == ai) ? CWHITE : CBLACK;
                int bg = (onActionRow && actionSubSelect == ai) ? CBLACK : CWHITE;
                putText(col3, row, labels[ai], fg, bg);
                col3 += lens[ai] + gap;
            }
            row++;
        }
        // 64-color palette grid (4 rows x 16 columns), only while a menu color is highlighted.
        // It sits in the box above the action row, with a blank row above and below, over the
        // last option rows - the scroll clamp above keeps the color rows themselves clear of
        // it. Each block is a space with fg=bg=colorIndex.
        if (colorSelected)
        {
            fillRect(0, boxStartRow, SCREEN_COLS, boxRowCount, CWHITE); // no option text beside it
            row = boxStartRow + 1;
            int blocksPerRow = 16;
            int gridStartCol = centerColClamped(blocksPerRow);
            for (int pr = 0; pr < paletteRowCount; ++pr)
            {
                char tmp[4];
                snprintf(tmp, sizeof(tmp), "%02d", pr * blocksPerRow);
                putText(gridStartCol - 2, row, tmp, CBLACK, CWHITE); // row label
                for (int pc = 0; pc < blocksPerRow; ++pc)
                {
                    int colorIndex = pr * blocksPerRow + pc;
                    if (colorIndex < 64)
                    {
                        putText(gridStartCol + pc, row, " ", colorIndex, colorIndex);
                    }
                }
                // FG= after first palette row, BG= after second
                int afterGrid = gridStartCol + blocksPerRow + 1;
                if (pr == 0)
                {
                    snprintf(line, sizeof(line), "FG=%02d", working.fgcolor);
                    putText(afterGrid, row, line, working.fgcolor, working.bgcolor);
                }
                else if (pr == 1)
                {
                    snprintf(line, sizeof(line), "BG=%02d", working.bgcolor);
                    putText(afterGrid, row, line, working.fgcolor, working.bgcolor);
                }
                row++;
            }
        }
        // Description of the palette being chosen, in the same box as the color grid, in blue
        // to set it apart from the options.
        if (paletteSelected)
        {
            fillRect(0, boxStartRow, SCREEN_COLS, boxRowCount, CWHITE);
            const int idx = working.flags.nesPalette;
            if (idx < s_paletteList->count && s_paletteList->descriptions)
            {
                putText(0, boxStartRow + 1, s_paletteList->descriptions[idx], CBLUE, CWHITE, true);
            }
        }
        // Help text (dynamic button labels)

        if (!onActionRow && visibleCount > 0)
        {
            int curOpt = visibleIndices[selectedOptionIndex];
            if (curOpt == MOPT_EXIT_GAME ||
                curOpt == MOPT_SAVE_RESTORE_STATE ||
                curOpt == MOPT_REBOOT ||
                curOpt == MOPT_ENTER_BOOTSEL_MODE ||
                curOpt == MOPT_REBOOT_TO_LOADER ||
                curOpt == MOPT_RESET_GAME ||
                curOpt == MOPT_CONTROLLER_TEST ||
                curOpt == MOPT_RECENT_GAMES ||
                curOpt == MOPT_USB_DRIVE_MODE ||
                curOpt == MOPT_DATE_TIME)
            {
                snprintf(line, sizeof(line), "UP/DOWN: Move, %s: select", buttonLabel1);
            }
            else
            {
                strcpy(line, "UP/DOWN: Move, LEFT/RIGHT: Change");
            }
        }
        else
        {
            // On the action row: show LEFT/RIGHT + confirm hint
            snprintf(line, sizeof(line), "LEFT/RIGHT: Select, %s: Confirm", buttonLabel1);
        }

        int helpCount = 2;
        row = SCREEN_ROWS - helpCount - 1; // leave one blank row at bottom
        int hlen = (int)strlen(line);
        int col = (SCREEN_COLS - hlen) / 2;
        if (col < 0)
            col = 0;
        putText(col, row++, line, CBLACK, CWHITE);
        if (onActionRow)
        {
            const char *actionHints[3] = { "Confirm changes", "Discard changes", "Restore defaults" };
            snprintf(line, sizeof(line), "%s: %s", buttonLabel1, actionHints[actionSubSelect]);
        }
        else
        {
            strcpy(line, ""); // no second line
        }
        // display helptext
        if (!onActionRow && visibleCount > 0)
        {
            int helpOpt = visibleIndices[selectedOptionIndex];
            if (helpOpt >= MOPT_COUNT)
            {
                char help[41];
                const char *d = s_emuOptions[helpOpt - MOPT_COUNT].description;
                snprintf(help, sizeof(help), "%-40s", d ? d : "");
                putText(0, helpRowScreen, help, CBLACK, CWHITE);
            }
            else
            {
                const char *d = g_settings_descriptions[helpOpt];
#if FRENS_LCD
                if (helpOpt == MOPT_SCREENMODE)
                    d = "How the game picture fills the screen"; // the LCD's views, no scanlines
#endif
                if (rebootAsked)
                    d = rebootWarning;
                putText(0, helpRowScreen, d, CBLACK, CWHITE);
            }
        }
        else
        {
            putText(0, helpRowScreen, "                                        ", CBLACK, CWHITE);
        }

        hlen = (int)strlen(line);
        col = (SCREEN_COLS - hlen) / 2;
        if (col < 0)
            col = 0;
        putText(col, row++, line, CBLACK, CWHITE);
        if (onActionRow)
            snprintf(line, sizeof(line), "Press %s to go back.", buttonLabel2);
        else
            snprintf(line, sizeof(line), "%s: Back, SELECT: Go to Save", buttonLabel2);
        hlen = (int)strlen(line);
        col = (SCREEN_COLS - hlen) / 2;
        if (col < 0)
            col = 0;
        putText(col, row++, line, CBLACK, CWHITE);
#if 0
        putText(0, helpRowScreen + 3, "System info:", CBLACK, CWHITE);
        Frens::getFsInfo(line, sizeof(line));
        putText(1, helpRowScreen + 4, "SD:", CBLACK, CWHITE);
        putText(5, helpRowScreen + 4, line, CBLACK, CWHITE);
#endif
        // Suppress row-level highlight for action row; per-word colors handle it.
        // Selected screen row is derived from the logical option index + scroll offset.
        int displayRow = onActionRow
                             ? -1
                             : rowStartOptions + (selectedOptionIndex - firstVisibleOption);
        drawAllLines(displayRow);
    }; // redraw lambda
#if FRENS_VOLUME_CONTROL && PICO_RP2350
    // A WAV started in the ROM browser would play into the same output as the Volume tune.
    wavplayer::reset();
#endif

#if FRENS_GFX_MENU
    if (graphic)
        redraw(); // already before the button is let go
#endif
    waitForNoButtonPress();
    int startFrames = -1;
    while (!exitMenu)
    {
        // Always redraw before reading pad state (requested behavior)
        settingsChanged = (memcmp(&working, &settings, sizeof(settings)) != 0) || workingPsramOff != psramOffInFlash;
#if LCD_ST7789
        settingsChanged = settingsChanged || workingInvert != invertSaved;
#endif
        // the emulator's own settings too (SAVE*), which are not in `working`
        for (int k = 0; k < s_emuOptionCount && !settingsChanged; ++k)
        {
            settingsChanged = emuChoice[k] != emuOptionInEffect(k);
        }
#if FRENS_GFX_MENU
        if (graphic && !onActionRow) // where that row starts: UNDO, or DEFAULT when nothing was changed
            actionSubSelect = settingsChanged ? 0 : 1;
#endif
        redraw();
        DWORD pad;
        RomSelect_PadState(&pad);
        auto frameCount = Menu_LoadFrame();
        if (startFrames == -1)
        {
            startFrames = frameCount;
        }
        bool pushed = pad != 0;
        int optIndex = -1;
        if (!onActionRow && selectedOptionIndex >= 0 && selectedOptionIndex < visibleCount)
        {
            optIndex = visibleIndices[selectedOptionIndex];
        }
#if FRENS_VOLUME_CONTROL
        // The Volume tune plays while Volume is selected, so each step can be heard.
        volumetune::select(optIndex == MOPT_VOLUME_CONTROL);
#endif
#if FRENS_GFX_MENU
        s_clicksPreview = working.lcd.menuClicks; // heard at once, as the theme is seen at once
#endif
        if (pushed)
        {
            startFrames = frameCount; // reset idle counter
            const bool rebootNow = rebootAsked || !calledFromGame;
            rebootAsked = false;
            // detect SELECT + START
            if ((pad & SELECT) && (pad & START))
            {
                // abort without changes
                exitMenu = true;
                applySettings = false;
                rval = 3; // exit to main menu
                continue;
            }

            if (pad & SELECT)
            {
                // shortcut: jump straight to SAVE on the action row (graphical: UNDO or DEFAULT)
                onActionRow = true;
#if FRENS_GFX_MENU
                if (!graphic)
#endif
                actionSubSelect = 0;
            }
            else if (pad & UP)
            {
                const int maxFirst = (visibleCount > optionWindowSize)
                                         ? visibleCount - optionWindowSize
                                         : 0;
                if (onActionRow)
                {
                    // re-enter list at the bottom; scroll so last option is visible
                    if (visibleCount > 0)
                    {
                        onActionRow = false;
                        selectedOptionIndex = visibleCount - 1;
                        firstVisibleOption = maxFirst;
                    }
                }
                else if (selectedOptionIndex == 0)
                {
                    onActionRow = true; // wrap to action row
                }
                else
                {
                    selectedOptionIndex--;
                    if (selectedOptionIndex < firstVisibleOption)
                        firstVisibleOption = selectedOptionIndex; // scroll up
                }
            }
            else if (pad & DOWN)
            {
                if (onActionRow)
                {
                    // re-enter list at the top
                    if (visibleCount > 0)
                    {
                        onActionRow = false;
                        selectedOptionIndex = 0;
                        firstVisibleOption = 0;
                    }
                }
                else if (selectedOptionIndex == visibleCount - 1)
                {
                    onActionRow = true; // wrap to action row
                }
                else
                {
                    selectedOptionIndex++;
                    if (selectedOptionIndex >= firstVisibleOption + optionWindowSize)
                        firstVisibleOption = selectedOptionIndex - optionWindowSize + 1; // scroll down
                }
            }
            else if (pad & LEFT || pad & RIGHT || ((pad & A) && (optIndex == MOPT_EXIT_GAME || optIndex == MOPT_SAVE_RESTORE_STATE || optIndex == MOPT_REBOOT || optIndex == MOPT_ENTER_BOOTSEL_MODE || optIndex == MOPT_REBOOT_TO_LOADER || optIndex == MOPT_RESET_GAME || optIndex == MOPT_FDS_DISK_SWAP || optIndex == MOPT_CASSETTE || optIndex == MOPT_DISK || optIndex == MOPT_CONTROLLER_TEST || optIndex == MOPT_RECENT_GAMES || optIndex == MOPT_USB_DRIVE_MODE || optIndex == MOPT_DATE_TIME || optIndex == MOPT_SYSTEM_INFO)))
            {
                // LEFT/RIGHT on the action row cycles sub-selection
                if (onActionRow && (pad & (LEFT | RIGHT)))
                {
#if FRENS_GFX_MENU
                    const int buttons = graphic ? 2 : 3;
#else
                    constexpr int buttons = 3;
#endif
                    if (pad & RIGHT)
                        actionSubSelect = (actionSubSelect + 1) % buttons;
                    else
                        actionSubSelect = (actionSubSelect + buttons - 1) % buttons;
                }
#if FRENS_GFX_MENU
                else if (graphic && settingsChanged && (pad & A) &&
                         ((optIndex == MOPT_REBOOT && rebootNow) || optIndex == MOPT_ENTER_BOOTSEL_MODE || optIndex == MOPT_REBOOT_TO_LOADER))
                {
                    restartWith = optIndex;
                    exitMenu = true;
                }
#endif
                else if (optIndex != -1)
                {
                    if (optIndex == MOPT_REBOOT && pad & A)
                    {
                        if (rebootNow)
                            Frens::reboot(); // does not return
                        rebootAsked = true;
                    }
                     if (optIndex == MOPT_ENTER_BOOTSEL_MODE && pad & A)
                    {
                       reset_usb_boot(0, 0);
                    }
                    if (optIndex == MOPT_REBOOT_TO_LOADER && pad & A)
                    {
                       Frens::rebootToBootloader(); // does not return
                    }
                    bool right = pad & RIGHT;
                    if (optIndex >= MOPT_COUNT)
                    {
                        int k = optIndex - MOPT_COUNT, n = s_emuOptions[k].count;
                        if (n > 0)
                            emuChoice[k] = right ? (emuChoice[k] + 1) % n : (emuChoice[k] + n - 1) % n;
                    }
                    else switch (optIndex)
                    {
                    // LEFT/RIGHT also reach these three via the OR-list above. Only A acts: a slip
                    // of the thumb must not end or reset the game.
                    case MOPT_EXIT_GAME:
                    case MOPT_SAVE_RESTORE_STATE:
                    case MOPT_RESET_GAME:
                    {
                        if (pad & A)
                        {
                            rval = optIndex == MOPT_EXIT_GAME            ? 3  // exit to main menu
                                   : optIndex == MOPT_SAVE_RESTORE_STATE ? 4  // save/restore state
                                                                         : 5; // reset game
                            exitMenu = true;
                        }
                        break;
                    }
#if FRENS_GFX_MENU
                    case MOPT_BOX_ART:
                        working.lcd.menuHideArt = !working.lcd.menuHideArt;
                        break;
                    case MOPT_MENU_TUNE:
                        working.lcd.menuNoTune = !working.lcd.menuNoTune;
                        break;
                    case MOPT_MENU_CLICKS:
                        working.lcd.menuClicks = !working.lcd.menuClicks;
                        s_clicksPreview = working.lcd.menuClicks;
                        gfxClick(pad); // an example of what was switched on
                        break;
#endif
#if FRENS_GFX_MENU
                    case MOPT_SYSTEM_INFO:
                        if (pad & A)
                        {
                            showSystemInfo();
                            startFrames = -1;
                        }
                        break;
#endif
                    case MOPT_CONTROLLER_TEST:
                    {
                        // LEFT/RIGHT also reach this case via the OR-list above;
                        // only A opens the screen.
                        if (pad & A)
                        {
                            showControllerTestScreen();
                            startFrames = -1; // re-seed idle counter: frames spent in the
                                              // test screen must not trip the screensaver
                        }
                        break;
                    }
                    case MOPT_DATE_TIME:
                    {
#if FRENS_RTC
                        // LEFT/RIGHT also reach this case via the OR-list above;
                        // only A opens the editor. Rom browser only - see the
                        // visibleIndices gate at the top of this function.
                        if (pad & A)
                        {
                            showDateTimeEditor();
                            startFrames = -1; // re-seed idle counter: frames spent in the
                                              // editor must not trip the screensaver
                        }
#endif
                        break;
                    }
                    case MOPT_USB_DRIVE_MODE:
                    {
#if FRENS_USB_MSC
                        // LEFT/RIGHT also reach this case via the OR-list above;
                        // only A opens the screen. Rom browser only - see the
                        // visibleIndices gate at the top of this function.
                        if (pad & A)
                        {
                            // Close any WAV file first. USB drive mode unmounts
                            // FatFs and hands the raw card to a PC, so no file
                            // handle may stay open across it.
                            wavplayer::reset();
                            if (showUsbDriveScreen())
                            {
                                mediaChanged = true;
                            }
                            startFrames = -1; // re-seed idle counter: frames spent
                                              // in USB drive mode are not idle time
                        }
#endif
                        break;
                    }
                    case MOPT_RECENT_GAMES:
                    {
                        // Only reachable from the rom browser: the option is not
                        // added to visibleIndices when calledFromGame, so rval 6
                        // can never be returned to an emulator's main loop.
                        if (pad & A)
                        {
                            if (recentLaunchPath &&
                                showRecentGamesMenu(recentLaunchPath, RECENTGAMES_MAXPATH) == 1)
                            {
                                rval = 6; // menu() starts recentLaunchPath
                                exitMenu = true;
                            }
                            startFrames = -1;
                        }
                        break;
                    }
                    case MOPT_SCREENMODE:
                    {
#if FRENS_LCD
                        // The LCD's own views; the screen mode follows (settings.cpp)
                        constexpr int kViews = (int)LcdView::COUNT;
                        working.lcd.view = (uint8_t)((working.lcd.view + kViews + (right ? 1 : -1)) % kViews);
                        working.screenMode = working.lcd.view == (uint8_t)LcdView::ORIGINAL ? ScreenMode::NOSCANLINE_1_1 : ScreenMode::NOSCANLINE_8_7;
#else
                        // Filter cycling: skip unavailable modes using enumeration order (0..3)
                        int cur = static_cast<int>(working.screenMode);
                        // Count available modes
                        int availableCount = 0;
                        for (int i = 0; i < 4; ++i)
                            if (g_available_screen_modes[i])
                                availableCount++;
                        if (availableCount == 0)
                        { /* nothing selectable */
                            break;
                        }
                        if (right)
                        {
                            for (int step = 0; step < 4; ++step)
                            {
                                cur = (cur + 1) & 3; // wrap 0..3
                                if (g_available_screen_modes[cur])
                                {
                                    working.screenMode = static_cast<ScreenMode>(cur);
                                    break;
                                }
                            }
                        }
                        else
                        { // left
                            for (int step = 0; step < 4; ++step)
                            {
                                cur = (cur + 3) & 3; // equivalent to -1 & 3
                                if (g_available_screen_modes[cur])
                                {
                                    working.screenMode = static_cast<ScreenMode>(cur);
                                    break;
                                }
                            }
                        }
                        if (working.screenMode == ScreenMode::SCANLINE_8_7)
                            working.scanlineType = (uint8_t)ScanlineType::SIMPLE;
#endif
                        break;
                    }
                    case MOPT_TEAR_FREE:
                    {
                        working.lcd.tearFree = !working.lcd.tearFree;
                        break;
                    }
                    case MOPT_SCANLINES:
                    {
#if HSTX
                        working.flags.scanlineOn = !working.flags.scanlineOn;
#endif
                        // !HSTX build will never have this option visible.
                        break;
                    }
                    case MOPT_SCANLINE_TYPE:
                    {
                        if (working.screenMode != ScreenMode::SCANLINE_8_7)
                        {
                            int t = working.scanlineType;
                            if (right)
                                t = (t + 1) % (int)ScanlineType::MAX;
                            else
                                t = (t == 0) ? (int)ScanlineType::MAX - 1 : t - 1;
                            working.scanlineType = (uint8_t)t;
                        }
                        break;
                    }
                    case MOPT_FPS_OVERLAY:
                        working.flags.displayFrameRate = !working.flags.displayFrameRate;
                        break;
                    case MOPT_AUDIO_ENABLE:
                        working.flags.audioEnabled = !working.flags.audioEnabled;
                        working.flags.frameSkip = working.flags.audioEnabled;
                        break;
                    case MOPT_DISPLAY_MODE:
                        working.flags.useDVIModeForHDMI = !working.flags.useDVIModeForHDMI;
                        working.flags.useExtAudio = working.flags.useDVIModeForHDMI;
                        break;
                    case MOPT_EXTERNAL_AUDIO:
                        working.flags.useExtAudio = !working.flags.useExtAudio;
                        break;
                    case MOPT_FONT_COLOR:
                    {
#if FRENS_GFX_MENU
                        if (graphic)
                        {
                            working.lcd.menuTheme = (working.lcd.menuTheme + (right ? 1 : MenuGfx::THEMES - 1)) % MenuGfx::THEMES;
                            break;
                        }
#endif
                        if (right)
                        {
                            working.fgcolor = (working.fgcolor + 1) % 64;
                        }
                        else
                        {
                            working.fgcolor = (working.fgcolor == 0 ? 63 : working.fgcolor - 1);
                        }
                        break;
                    }
                    case MOPT_FONT_BACK_COLOR:
                    {
                        if (right)
                        {
                            working.bgcolor = (working.bgcolor + 1) % 64;
                        }
                        else
                        {
                            working.bgcolor = (working.bgcolor == 0 ? 63 : working.bgcolor - 1);
                        }
                        break;
                    }
                    case MOPT_FRUITJAM_VUMETER:
                        working.flags.enableVUMeter = !working.flags.enableVUMeter;
                        break;
                    case MOPT_OVERCLOCK:
                        working.flags.overclock = !working.flags.overclock;
                        break;
                    case MOPT_DISABLE_PSRAM:
                        workingPsramOff = !workingPsramOff;
                        break;
#if LCD_ST7789
                    case MOPT_LCD_INVERT:
                        workingInvert = !workingInvert;
                        lcd_video_set_invert(workingInvert); // shown at once
                        break;
#endif
                    case MOPT_FM_AUDIO:
                        working.flags.useFM = !working.flags.useFM;
                        break;
                    case MOPT_SERIAL_KEYBOARD:
                        working.flags.serialKeyboard = !working.flags.serialKeyboard;
                        break;
                    case MOPT_DMG_PALETTE:
                    {
                        if (right)
                        {
                            working.flags.dmgLCDPalette = (working.flags.dmgLCDPalette + 1) % 3;
                        }
                        else
                        {
                            working.flags.dmgLCDPalette = (working.flags.dmgLCDPalette == 0 ? 2 : working.flags.dmgLCDPalette - 1);
                        }
                        break;
                    }
                    case MOPT_BORDER_MODE:
                    {
                        int mode = working.flags.borderMode;
                        do
                        {
                            mode = (mode + (right ? 1 : FrensSettings::NOBORDER)) % (FrensSettings::NOBORDER + 1);
                        } while (mode == FrensSettings::RANDOMBORDER && FrensSettings::getEmulatorType() == FrensSettings::emulators::NGP);
                        working.flags.borderMode = mode;
                        break;
                    }
                    case MOPT_FRAMESKIP:
                    {
                        working.flags.frameSkip = !working.flags.frameSkip;
                        break;
                    }
                    // case MOPT_FRUITJAM_INTERNAL_SPEAKER:
                    // {
                    //     working.flags.fruitJamEnableInternalSpeaker = !working.flags.fruitJamEnableInternalSpeaker;
                    //     break;
                    // }
                    case MOPT_VOLUME_CONTROL:
                    {
                        if (right)
                        {
                            if (working.volumeLevel < FRENS_VOLUME_MAX)
                            {
                                working.volumeLevel++;
                                Frens::setVolume(working.volumeLevel);
                            }
                        }
                        else
                        {
                            if (working.volumeLevel > FRENS_VOLUME_MIN)
                            {
                                working.volumeLevel--;
                                Frens::setVolume(working.volumeLevel);
                            }
                        }
                        break;
                    }
                    case MOPT_RAPID_FIRE_ON_A:
                    {

                        working.flags.rapidFireOnA = !working.flags.rapidFireOnA;

                        break;
                    }
                    case MOPT_RAPID_FIRE_ON_B:
                    {

                        working.flags.rapidFireOnB = !working.flags.rapidFireOnB;

                        break;
                    }
                    case MOPT_AUTO_SWAP_FDS_DISK:
                    {
                        working.flags.autoSwapFDS = !working.flags.autoSwapFDS;
                        break;
                    }
                    case MOPT_AUTO_INSERT_FDS_DISK_A:
                    {
                        working.flags.autoInsertDiskA = !working.flags.autoInsertDiskA;
                        break;
                    }
                    case MOPT_SPRITE_LIMIT:
                    {
                        working.flags.removeSpriteLimit = !working.flags.removeSpriteLimit;
                        break;
                    }
                    case MOPT_BUTTON_LAYOUT:
                    {
                        working.flags.snesButtonLayout = !working.flags.snesButtonLayout;
                        break;
                    }
                    case MOPT_MENU_OVERSCAN:
                    {
                        // Off -> Rows -> Rows & columns
                        int m = working.flags.menuOverscan;
                        if (right)
                            m = (m + 1) % 3;
                        else
                            m = (m == 0) ? 2 : m - 1;
                        working.flags.menuOverscan = m;
                        break;
                    }
                    case MOPT_GENESIS_PAD:
                    {
                        // Auto -> 3 button -> 6 button
                        int m = working.flags.genesisPad;
                        if (right)
                            m = (m + 1) % 3;
                        else
                            m = (m == 0) ? 2 : m - 1;
                        working.flags.genesisPad = m;
                        break;
                    }
                    case MOPT_TATE_MODE:
                    {
                        // Off -> Bottom left -> Bottom right
                        int m = working.flags.tateMode;
                        if (right)
                            m = (m + 1) % 3;
                        else
                            m = (m == 0) ? 2 : m - 1;
                        working.flags.tateMode = m;
                        break;
                    }
                    case MOPT_NES_PALETTE:
                    {
                        const int n = s_paletteList->count;
                        int m = working.flags.nesPalette;
                        if (m >= n)
                            m = 0;
                        else if (right)
                            m = (m + 1) % n;
                        else
                            m = (m == 0) ? n - 1 : m - 1;
                        working.flags.nesPalette = m;
                        break;
                    }
                    case MOPT_FDS_DISK_SWAP:
                    {
                        if (!s_fdsHooks || !s_fdsHooks->get_num_sides) break;
                        int n = s_fdsHooks->get_num_sides();
                        if (n <= 0) break;
                        int total = n + 1; // sides + Reset

                        if (s_fdsPendingChoice < 0)
                        {
                            int v = s_fdsHooks->get_swap_value();
                            s_fdsPendingChoice = (v >= n) ? 0 : v;
                        }

                        if (pad & A)
                        {
                            // Commit. n means "Reset", anything else is a side index.
                            if (s_fdsPendingChoice == n)
                            {
                                rval = 5; // reset game (same as MOPT_RESET_GAME)
                            }
                            else
                            {
                                if (s_fdsHooks->request_swap)
                                    s_fdsHooks->request_swap(s_fdsPendingChoice);
                                rval = 0; // stay in game, no settings save needed
                            }
                            exitMenu = true;
                            s_fdsPendingChoice = -1; // reset for next open
                        }
                        else
                        {
                            // LEFT/RIGHT just preview the next choice; do not
                            // commit until the user presses A.
                            s_fdsPendingChoice = right
                                ? (s_fdsPendingChoice + 1) % total
                                : (s_fdsPendingChoice + total - 1) % total;
                        }
                        break;
                    }
                    case MOPT_CASSETTE:
                    {
                        // A door, not a value: LEFT/RIGHT does nothing and A opens the
                        // list. Control returns here afterwards, so the row redraws with
                        // whatever is now in the deck and a second choice costs one press.
                        if (!s_cassetteHooks || !s_cassetteHooks->commit) break;
                        if (!(pad & A)) break;

                        cassetteMenuOverlay();  // nothing here is a saveable setting
                        break;
                    }
                    case MOPT_DISK:
                    {
                        if (!s_diskHooks) break;
                        int drives = s_diskHooks->get_num_drives ? s_diskHooks->get_num_drives() : 0;
                        if (drives <= 0) break;
                        if (s_diskDrive < 0 || s_diskDrive >= drives) s_diskDrive = 0;

                        if (!(pad & A))
                        {
                            // LEFT/RIGHT walks DSK1..DSKn; nothing is mounted until A.
                            s_diskDrive = right ? (s_diskDrive + 1) % drives
                                                : (s_diskDrive + drives - 1) % drives;
                            break;
                        }

                        diskMenuOverlay(s_diskDrive);
                        break;
                    }
                    default:
                        break;
                    }
                }
            }
            else if (pad & A)
            {
                if (onActionRow)
                {
#if FRENS_GFX_MENU
                    if (graphic && actionSubSelect == 0) // UNDO
                    {
                        memcpy(&working, &settings, sizeof(settings));
                        workingPsramOff = psramOffInFlash;
                        for (int k = 0; k < s_emuOptionCount; ++k)
                            emuChoice[k] = emuOptionInEffect(k);
#if LCD_ST7789
                        workingInvert = invertSaved;
                        lcd_video_set_invert(workingInvert);
#endif
                        Frens::setVolume(working.volumeLevel);
                        continue;
                    }
                    switch (graphic ? 2 : actionSubSelect)
#else
                    switch (actionSubSelect)
#endif
                    {
                    case 0: // SAVE
                        applySettings = true;
                        exitMenu = true;
                        break;
                    case 1: // CANCEL
                        applySettings = false;
                        exitMenu = true;
                        break;
                    case 2: // DEFAULT
                        FrensSettings::resetsettings(&working);
                        workingPsramOff = false;
                        for (int k = 0; k < s_emuOptionCount; ++k)
                        {
                            emuChoice[k] = s_emuOptions[k].default_choice;
                        }
                        break;
                    }
                }
            }
            else if (pad & B)
            {
                // B acts like cancel (the graphical settings save, below)
                applySettings = false;
                exitMenu = true;
            }
        }
        // startFrames == -1 means "re-seed on the next pass" - set by the
        // handlers that open a screen of their own, because the frames spent
        // in there are not idle time. It must not be treated as a timestamp:
        // frameCount - (-1) is over 3600 for all but the first minute of
        // uptime, which silently turned any result those handlers had just
        // set into rval 2 (screensaver).
        if (startFrames != -1 && frameCount - startFrames > 3600)
        {
            // if no input for 3600 frames, start screensaver
            rval = 2;
            break;
        }
    }
#if HW_CONFIG != 7 && HW_CONFIG != 16
    bool mayRestart = true;
#endif
#if FRENS_GFX_MENU
    if (graphic)
    {
        applySettings = settingsChanged;
#if HW_CONFIG != 7 && HW_CONFIG != 16
        // Saving that restarts the board (below) is asked for first, unless Overclock's own warning
        // comes or Reboot was chosen. Nobody is there to answer when the screensaver ends the settings.
        const bool highClock = working.flags.overclock || working.flags.useFM;
        const bool clockChanged = clock_get_hz(clk_sys) / 1000 != (highClock ? Frens::getMaxFreqKHz() : Frens::getMinFreqKHz());
        const bool psramChanged = workingPsramOff != psramOffInFlash;
        const bool warned = working.flags.overclock && !settings.flags.overclock && Frens::getMaxFreqKHz() > OVERCLOCK_WARN_KHZ;
        if (settingsChanged && restartWith != MOPT_REBOOT && (psramChanged || clockChanged) &&
            (rval == 2 || ((psramChanged || !warned) && !showRestartQuestion(calledFromGame, true))))
        {
            working.flags.overclock = settings.flags.overclock;
            working.flags.useFM = settings.flags.useFM;
            workingPsramOff = psramOffInFlash;
            mayRestart = false; // the other changes are kept
        }
        const bool boardRestarts = settingsChanged && mayRestart && (psramChanged || clockChanged);
#else
        const bool boardRestarts = false;
#endif
        // The same for a DIP switch that restarts the game, unless the game ends anyway
        if (calledFromGame && settingsChanged && !boardRestarts && restartWith < 0 && (rval == 0 || rval == 2))
        {
            uint32_t rows = 0;
            for (int k = 0; k < s_emuOptionCount; ++k)
                if ((s_emuRestartRows >> k & 1) && emuChoice[k] != emuOptionInEffect(k))
                    rows |= 1u << k;
            if (rows && (rval == 2 || !showRestartQuestion(true, false)))
                for (int k = 0; k < s_emuOptionCount; ++k)
                    if (rows >> k & 1)
                        emuChoice[k] = emuOptionInEffect(k);
        }
    }
    if (applySettings && (graphic || rval == 0 || rval == 5))
#else
    if (applySettings && (rval == 0 || rval == 5))
#endif
    {
#if HW_CONFIG != 7 && HW_CONFIG != 16
        // Enabling overclock (OFF->ON) boots into a higher clock. If that target
        // exceeds the safe default, warn first and let the user back out. Checked
        // before the commit below, while settings still holds the old value.
        if (working.flags.overclock && !settings.flags.overclock &&
            Frens::getMaxFreqKHz() > OVERCLOCK_WARN_KHZ)
        {
            if (!showOverclockWarning(Frens::getMaxFreqKHz() / 1000, Frens::getMaxVoltage()))
            {
                working.flags.overclock = 0; // Undo: keep overclock OFF, no reboot
            }
        }
#endif
        // Copy working settings into global settings and persist.
        // Preserve directory navigation fields that user did not edit here.
        working.firstVisibleRowINDEX = settings.firstVisibleRowINDEX;
        working.selectedRow = settings.selectedRow;
        working.horzontalScrollIndex = settings.horzontalScrollIndex;
        strcpy(working.currentDir, settings.currentDir);
        settings = working;
        FrensSettings::savesettings();
#if LCD_ST7789
        if (workingInvert != invertSaved)
            Frens::saveLcdSettings();
        invertKeep = workingInvert;
#endif
        for (int k = 0; k < s_emuOptionCount; ++k)
        {
            if (s_emuOptions[k].set)
                s_emuOptions[k].set(emuChoice[k]);
        }
        if (rval == 0) rval = 1;

        // If the overclock toggle disagrees with the live clock, or Disable
        // PSRAM was changed, rewrite FlashParams and reboot.
        // writeFlashParamsToFlash arms the watchdog and never returns.
#if HW_CONFIG != 7 && HW_CONFIG != 16
        const bool highClock = settings.flags.overclock || settings.flags.useFM;
        uint32_t liveKHz   = clock_get_hz(clk_sys) / 1000;
        uint32_t targetKHz = highClock ? Frens::getMaxFreqKHz() : Frens::getMinFreqKHz();
        vreg_voltage targetV = highClock ? Frens::getMaxVoltage() : Frens::getMinVoltage();
        const bool psramOffChanged = workingPsramOff != psramOffInFlash;
        // One write for both, so a save that changes both loses neither.
        const uint32_t options = psramOffChanged ? Frens::getFlashParamsOptions() ^ FLASHPARAM_OPT_DISABLE_PSRAM : Frens::getFlashParamsOptions();
        if (mayRestart && (liveKHz != targetKHz || psramOffChanged))
        {
            showLoadingScreen(liveKHz != targetKHz ? (highClock ? "Enabling overclock" : "Disabling overclock") : (workingPsramOff ? "Disabling PSRAM" : "Enabling PSRAM"), 60);
            if (Frens::writeFlashParamsToFlash(targetKHz, targetV, options) == false)
            {
                printf("Failed to write FlashParams\n");
            }
        }
#endif
    }
#if FRENS_GFX_MENU
    // Do not return
    if (restartWith == MOPT_REBOOT)
        Frens::reboot();
    if (restartWith == MOPT_ENTER_BOOTSEL_MODE)
        reset_usb_boot(0, 0);
    if (restartWith == MOPT_REBOOT_TO_LOADER)
        Frens::rebootToBootloader();
#endif
    // A PC wrote to the card while in USB drive mode, so the rom list on screen
    // is out of date. rval 1 is what makes the browser re-run romlister.list()
    // for the current directory. Done after the commit block above so pending
    // setting edits are still saved normally.
    if (mediaChanged && rval == 0)
    {
        rval = 1;
    }
    // Drop the preview: the saved value if SAVE was chosen, the old one otherwise.
    menuApplyOverscan(settings.flags.menuOverscan);
#if LCD_ST7789
    if (lcd_video_get_invert() != invertKeep)
        lcd_video_set_invert(invertKeep);
#endif
    Frens::f_free(lists);
    Frens::f_free(workingDyn);
    // restore contents of swap file back to altScreenbuffer when not nullptr
    if (calledFromGame)
    {

#if FRENS_GFX_MENU
        if (graphic)
            gfxBackToGame();
        else
#endif
        ClearScreen(CBLACK); // Removes artifacts from previous screen
        waitForNoButtonPress();
        menuStreamEnd();
        Frens::f_free((void *)screenBuffer);
        screenBuffer = nullptr;
#if FRENS_GFX_MENU
        MenuGfx::end();
#endif

      
        scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode);
        Frens::Video::marginsRestore(margintop, marginbottom);
        // Speaker can be muted/unmuted from settings menu
        //EXT_AUDIO_MUTE_INTERNAL_SPEAKER(settings.flags.fruitJamEnableInternalSpeaker == 0);
        Frens::PaceFrames60fps(true, true);
        //Frens::waitForVSync();
    }
    // The saved volume: a change left without SAVE must not stay audible (ROM browser too).
    Frens::setVolume(settings.volumeLevel);
#if FRENS_VOLUME_CONTROL && PICO_RP2350
    wavplayer::reset(); // as at the start: no WAV from before the menu resumes
#endif
    settingsActive = false; 
    Frens::PaceFrames60fps(true); // ensure normal timing after menu
    return rval;
}
void setclockInFlashAndReboot(uint32_t freq, vreg_voltage voltage)
{
    Frens::FlashParams flashParams;
    flashParams.cpuFreqKHz = freq;
    flashParams.voltage = voltage;
    auto flashparamInFlash = ((uintptr_t)&__flash_binary_end + 0xFFF) & ~0xFFF;
    flashparamInFlash -= XIP_BASE;
    printf("Writing clock params to flash at 0x%08X: freq %d kHz, voltage %d\n", (unsigned int)flashparamInFlash, flashParams.cpuFreqKHz, (int)flashParams.voltage);
}

// Keeps the highlighted rom on the list after the list got fewer rows, which is what
// the "Overscan in menu" setting does. Moves the list instead of the highlight, so
// the same rom stays selected.
// The rows of the rom browser: LISTPAGE of them, from STARTROW to LISTEND
#if FRENS_GFX_MENU
#define LISTPAGE (Frens::Video::fbActive() ? MenuGfx::browserRows() : PAGESIZE)
#define LISTEND (STARTROW + LISTPAGE - 1)
#else
#define LISTPAGE PAGESIZE
#define LISTEND ENDROW
#endif

static void clampBrowserSelection()
{
    if (settings.selectedRow < STARTROW)
    {
        settings.selectedRow = STARTROW;
    }
    else if (settings.selectedRow > LISTEND)
    {
        settings.firstVisibleRowINDEX += settings.selectedRow - LISTEND;
        settings.selectedRow = LISTEND;
    }
}

#if FRENS_GFX_MENU
// The texts around the list, then one frame of the browser
static void __attribute__((noinline)) browserFrame(Frens::RomLister &romlister)
{
    const int selected = settings.selectedRow - STARTROW + settings.firstVisibleRowINDEX;
    const int count = (int)romlister.Count();
    const Frens::RomLister::RomEntry *entry = selected >= 0 && selected < count ? &romlister.GetEntries()[selected] : nullptr;
    const char *pad0 = connectedGamePadName[0], *pad1 = connectedGamePadName[1];
    char open[2], back[2], pads[24];
    const char *dot = entry && !entry->IsDirectory ? strrchr(entry->Path, '.') : nullptr;
    const bool music = dot && !strcasecmp(dot, ".wav");
    MenuBrowser::Look look = {};

    look.path = settings.currentDir;
    look.display = gfxDisplayName();
    if (time_t now = frens_rtc_now())
    {
        struct tm t;
        frens_rtc_to_tm(now, &t);
        snprintf(look.clock, sizeof(look.clock), "%02d:%02d", t.tm_hour % 100, t.tm_min % 100);
    }

    getButtonLabels(open, back);
    const char *settingsKey = getSelectLabel();
    if (!entry)
        snprintf(look.keys, sizeof(look.keys), "%s Back  %s Settings", back, settingsKey);
    else
        snprintf(look.keys, sizeof(look.keys), "%s %s  %s Back  %s%s Settings", open, entry->IsDirectory ? "Open" : "Play", back,
                 !entry->IsDirectory && !music && isArtWorkEnabled() ? "START Info  " : "",
                 settingsKey);

    if (connectedGamePadShortName[0] && connectedGamePadShortName[1])
        snprintf(pads, sizeof(pads), "%s/%s", connectedGamePadShortName[0], connectedGamePadShortName[1]);
    else
        snprintf(pads, sizeof(pads), "%s", pad0 ? pad0 : pad1 ? pad1 : "No USB GamePad");
    if (EXT_AUDIO_DACERROR())
        snprintf(look.status, sizeof(look.status), "Dac Initialization Failed");
    else
        snprintf(look.status, sizeof(look.status), "%s  %uMHz  %c%dK %s%s", pads, (unsigned)(clock_get_hz(clk_sys) / 1000000),
                 Frens::isPsramEnabled() ? 'P' : 'F', (int)(maxRomSize / 1024), WIIPAD_IS_CONNECTED() ? "W" : "",
                 EXT_AUDIO_IS_ENABLED ? (USE_PICO_EXTRAS_I2S ? "E" : "L") : "");
    getVersionString(look.version, sizeof(look.version));
    look.wide = settings.lcd.menuHideArt || !gfxArtOffered();
    look.music = wavplayer::isPlaying();

    MenuBrowser::frame(romlister.GetEntries(), count, settings.firstVisibleRowINDEX, selected, look);
}
#endif

#if FRENS_GFX_MENU
static void __attribute__((noinline)) openBrowser(int crcOffset)
{
    MenuGfx::Splash page = {};
    splashPage(page); // for its link to the metadata pack
    MenuBrowser::open(FrensSettings::getEmulatorTypeString(), crcOffset, isArtWorkEnabled(), page.metadata);
}
#endif

// The browser's list is another one, or its page was turned
static __force_inline void showRoms(Frens::RomLister &romlister)
{
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
        return; // browserFrame() sees it
#endif
    displayRoms(romlister, settings.firstVisibleRowINDEX);
}

// The selection is kept in the settings, but the list can have become shorter: games were removed
// from the card, or the card comes from a board that lists more games. Then the first one.
static void __attribute__((noinline)) keepSelectionInList(Frens::RomLister &romlister)
{
    const int index = settings.selectedRow - STARTROW + settings.firstVisibleRowINDEX;
    if (index < 0 || index >= (int)romlister.Count() || settings.firstVisibleRowINDEX < 0)
    {
        settings.firstVisibleRowINDEX = 0;
        settings.selectedRow = STARTROW;
        settings.horzontalScrollIndex = 0;
    }
}

// Back in the browser from another screen
static __force_inline void backToRoms(Frens::RomLister &romlister)
{
    keepSelectionInList(romlister);
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
    {
        MenuBrowser::redraw();
        s_gfxShown = true;
        s_gfxClear = false;
        return;
    }
#endif
    displayRoms(romlister, settings.firstVisibleRowINDEX);
}

#if FRENS_ATTRACT_APP
// --- pico-bootLoader attract mode (attract.h) --------------------------------
// The loader started this application to show it off: instead of the rom
// browser, menu() starts a random game from the emulator's default folder,
// exactly as if it had been picked there, and the first input or the end of
// the game time (Frens::attractPoll) does the rest.

// Never picked: disc images (they need a BIOS and start slowly), SuperGrafx
// (the browser sets its clock when one is highlighted) and music. An emulator
// that gets a disc going by itself takes its images back in with
// Frens::attractAllowExtensions().
static const char *const attractSkippedExtensions[] = {".cue", ".chd", ".m3u", ".sgx", ".wav", ".nsf"};
// Games are looked for in the emulator's folder and three levels of folders below
// it (/roms/PCE/CD/CHD/<game>/<game>.chd), up to this many folders.
static constexpr int ATTRACT_FOLDER_DEPTH = 3;
static constexpr int ATTRACT_MAX_FOLDERS = 256;
static constexpr size_t ATTRACT_FOLDER_NAMES = 8192; // their paths below it, one after the other

// True when the space-separated list holds the extension ext (".cue").
static bool attractExtensionListed(const char *list, const char *ext)
{
    const size_t n = strlen(ext);
    for (const char *p = list; *p;)
    {
        while (*p == ' ')
            p++;
        const char *end = p;
        while (*end && *end != ' ')
            end++;
        if ((size_t)(end - p) == n && strncasecmp(p, ext, n) == 0)
            return true;
        p = end;
    }
    return false;
}

static bool attractSkipped(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot)
        return false;
    for (const char *ext : attractSkippedExtensions)
    {
        if (strcasecmp(dot, ext) == 0)
            return !attractExtensionListed(Frens::attractAllowedExtensions(), dot);
    }
    return false;
}

// Folders not looked in: BIOS images, tools and test cartridges, music players.
// A folder is left out when one of these is a whole word of its name, in any
// case ("5 Bios - CD Systems", "5 Tools & Service Test Carts"; not "Greatest").
static const char *const attractSkippedFolderWords[] = {"bios", "tool", "tools", "test", "tests", "music"};

static bool attractSkippedFolder(const char *name)
{
    auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    for (const char *p = name; *p;)
    {
        while (*p && !alnum(*p))
            p++;
        size_t n = 0;
        while (alnum(p[n]))
            n++;
        for (const char *w : attractSkippedFolderWords)
        {
            if (strlen(w) == n && strncasecmp(p, w, n) == 0)
                return true;
        }
        p += n;
    }
    return false;
}

// --- Rounds of games --------------------------------------------------------
// As the loader does with applications, an emulator shows every game once, in
// random order, before any comes again, and a new round does not start with the
// game shown last. The games of the current round are listed one full path a
// line in /attract/attract_<EMU>.txt on the card; a new round starts the file
// over. Only a hash of each path is kept in memory. Without the file, or without
// memory for it, every game is picked as if none had been shown. Paths are
// hashed in lower case: FAT does not tell /ROMS/x from /roms/x.
static constexpr int ATTRACT_ROUND_MAX = 8192;   // games one round remembers

// The files attract mode writes, a few per emulator, are kept together in this
// folder rather than in the root of the card. It is made when the first one is
// written. Not under /emu: installing the loader's SD-card archive replaces that.
#define ATTRACTDIR "/attract"

static void attractMakeDir()
{
    const FRESULT fr = f_mkdir(ATTRACTDIR);
    if (fr != FR_OK && fr != FR_EXIST)
        printf("Attract mode: cannot create %s: %d\n", ATTRACTDIR, fr);
}

static uint32_t attractHashLower(uint32_t h, const char *s)
{
    for (; *s; s++)
    {
        unsigned char c = (unsigned char)*s;
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c - 'A' + 'a');
        h = (h ^ c) * 16777619u; // FNV-1a
    }
    return h;
}

static uint32_t attractGameHash(const char *dir, const char *name)
{
    uint32_t h = attractHashLower(2166136261u, dir);
    h = attractHashLower(h, "/");
    return attractHashLower(h, name);
}

struct AttractRound
{
    uint32_t *seen; // sorted hashes of the games shown this round; nullptr: none known
    int count;
    uint32_t last;  // hash of the game shown last, 0: none
};

static void attractRoundFile(char *buf, size_t size)
{
    snprintf(buf, size, ATTRACTDIR "/attract_%s.txt", FrensSettings::getEmulatorTypeString());
}

// Read the round from the card. Two passes: count the games, then hash them
// into an array of exactly that size.
static void attractRoundLoad(AttractRound &r, const char *file)
{
    r = {nullptr, 0, 0};
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    char *line = (char *)Frens::f_malloc(FF_MAX_LFN + 2);
    if (fil && line && f_open(fil, file, FA_READ) == FR_OK)
    {
        int lines = 0;
        while (f_gets(line, FF_MAX_LFN + 2, fil))
        {
            if (line[0] != '#' && line[0] != '\r' && line[0] != '\n')
                lines++;
        }
        if (lines > ATTRACT_ROUND_MAX)
            lines = ATTRACT_ROUND_MAX;
        r.seen = lines ? (uint32_t *)Frens::f_malloc(lines * sizeof(uint32_t)) : nullptr;
        if (r.seen && f_lseek(fil, 0) == FR_OK)
        {
            while (f_gets(line, FF_MAX_LFN + 2, fil))
            {
                line[strcspn(line, "\r\n")] = 0;
                if (!line[0] || line[0] == '#')
                    continue;
                const uint32_t h = attractHashLower(2166136261u, line);
                r.last = h;
                if (r.count < lines)
                    r.seen[r.count++] = h;
            }
            std::sort(r.seen, r.seen + r.count);
        }
        f_close(fil);
    }
    Frens::f_free(fil);
    Frens::f_free(line);
}

static bool attractRoundHas(const AttractRound &r, uint32_t h)
{
    return r.seen && std::binary_search(r.seen, r.seen + r.count, h);
}

// Add the game to the round, or start a new round with it. A failure only means
// the game may come again sooner; attract mode carries on.
static void attractRoundAdd(const char *file, const char *dir, const char *name, bool newRound)
{
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    char *line = (char *)Frens::f_malloc(FF_MAX_LFN + 2);
    if (fil && line &&
        f_open(fil, file, FA_WRITE | (newRound ? FA_CREATE_ALWAYS : FA_OPEN_APPEND)) == FR_OK)
    {
        UINT bw;
        int n;
        if (newRound || f_size(fil) == 0)
        {
            n = snprintf(line, FF_MAX_LFN + 2,
                         "# pico-bootLoader attract mode: the %s games shown in this round.\n"
                         "# Delete this file to start a new round.\n",
                         FrensSettings::getEmulatorTypeString());
            f_write(fil, line, (UINT)n, &bw);
        }
        n = snprintf(line, FF_MAX_LFN + 2, "%s/%s\n", dir, name);
        if (n > 0 && n < FF_MAX_LFN + 2)
            f_write(fil, line, (UINT)n, &bw);
        f_close(fil);
    }
    else
    {
        printf("Attract mode: cannot write %s\n", file);
    }
    Frens::f_free(fil);
    Frens::f_free(line);
}

// With a popular list the games are shown from two piles, and each pile's round
// knows only its own last game. The game shown last of all is kept in
// /attract/attract_<EMU>_last.txt, so that it does not come straight back from either.
static void attractLastFile(char *buf, size_t size)
{
    snprintf(buf, size, ATTRACTDIR "/attract_%s_last.txt", FrensSettings::getEmulatorTypeString());
}

// Hash of the game shown last, as attractGameHash() makes it; 0 when not known.
static uint32_t attractLastLoad()
{
    uint32_t h = 0;
    char file[48];
    attractLastFile(file, sizeof(file));
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    char *line = (char *)Frens::f_malloc(FF_MAX_LFN + 2);
    if (fil && line && f_open(fil, file, FA_READ) == FR_OK)
    {
        while (f_gets(line, FF_MAX_LFN + 2, fil))
        {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0] && line[0] != '#')
            {
                h = attractHashLower(2166136261u, line);
                break;
            }
        }
        f_close(fil);
    }
    Frens::f_free(fil);
    Frens::f_free(line);
    return h;
}

static void attractLastSave(const char *dir, const char *name)
{
    char file[48];
    attractLastFile(file, sizeof(file));
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    char *line = (char *)Frens::f_malloc(FF_MAX_LFN + 80);
    if (fil && line && f_open(fil, file, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
    {
        UINT bw;
        int n = snprintf(line, FF_MAX_LFN + 80, "# pico-bootLoader attract mode: the %s game shown last.\n%s/%s\n",
                         FrensSettings::getEmulatorTypeString(), dir, name);
        if (n > 0 && n < FF_MAX_LFN + 80)
            f_write(fil, line, (UINT)n, &bw);
        f_close(fil);
    }
    else
    {
        printf("Attract mode: cannot write %s\n", file);
    }
    Frens::f_free(fil);
    Frens::f_free(line);
}

// --- Popular games --------------------------------------------------------------
// /emu/attract/<EMU>.txt (in the SD-card archive, made by the loader's
// tools/make_attract_lists.py from the LaunchBox Games Database) lists the
// popular games of the emulator's systems: per line, the keys their ROM files
// may match, then '#' and a comment. The games on the card that match are a pile
// of their own, with its own round (/attract/attract_<EMU>_popular.txt), and that pile
// is chosen as if each of its games counted ATTRACT_POPULAR_WEIGHT times. Without
// the list every game is in the other pile, as before.
static constexpr uint32_t ATTRACT_POPULAR_WEIGHT = 4;
static constexpr int ATTRACT_POPULAR_MAX = 2048; // keys read from a list

// The key of a title: tools/make_attract_lists.py, title_key(), does exactly
// the same, so change both together. The extension and everything from the
// first " (" or " [" go (region, version and dump tags), bytes above 127 go,
// '&' reads "and", the articles ", the" / ", an" / ", a" (before the end or a
// character that is not a letter or digit) and a leading "the " / "an " / "a "
// go, and of the rest only letters and digits stay, in lower case. So
// "Legend of Zelda, The - A Link to the Past (USA).sfc" and "The Legend of
// Zelda: A Link to the Past" are both "legendofzeldaalinktothepast".
static void attractTitleKey(const char *name, char *key, size_t size)
{
    char s[2 * ROMLISTER_MAXPATH];
    size_t n = 0;
    const char *dot = strrchr(name, '.');
    const char *cut = name + strlen(name);
    if (dot)
        cut = dot;
    const char *paren = strstr(name, " (");
    const char *bracket = strstr(name, " [");
    if (paren && paren < cut)
        cut = paren;
    if (bracket && bracket < cut)
        cut = bracket;
    for (const char *p = name; p < cut && n + 6 < sizeof(s); p++)
    {
        unsigned char c = (unsigned char)*p;
        if (c >= 128)
            continue;
        if (c == '&')
        {
            memcpy(s + n, " and ", 5);
            n += 5;
            continue;
        }
        s[n++] = (char)((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
    }
    s[n] = 0;
    // articles before the end or a non-alphanumeric character
    static const char *const arts[] = {", the", ", an", ", a"};
    size_t w = 0;
    for (size_t i = 0; i < n;)
    {
        bool hit = false;
        for (const char *art : arts)
        {
            const size_t len = strlen(art);
            if (strncmp(s + i, art, len) != 0)
                continue;
            const char after = s[i + len]; // the terminator when the article ends the title
            if (!((after >= 'a' && after <= 'z') || (after >= '0' && after <= '9')))
            {
                i += len;
                hit = true;
                break;
            }
        }
        if (!hit)
            s[w++] = s[i++];
    }
    s[w] = 0;
    const char *t = s;
    static const char *const leading[] = {"the ", "an ", "a "};
    for (const char *art : leading)
    {
        if (strncmp(t, art, strlen(art)) == 0)
        {
            t += strlen(art);
            break;
        }
    }
    size_t k = 0;
    for (; *t && k + 1 < size; t++)
    {
        if ((*t >= 'a' && *t <= 'z') || (*t >= '0' && *t <= '9'))
            key[k++] = *t;
    }
    key[k] = 0;
}

// The popular games' keys, as sorted hashes. count 0: no list.
struct AttractPopular
{
    uint32_t *keys;
    int count;
};

static void attractPopularLoad(AttractPopular &pop)
{
    pop = {nullptr, 0};
    char file[48];
    snprintf(file, sizeof(file), "/emu/attract/%s.txt", FrensSettings::getEmulatorTypeString());
    FIL *fil = (FIL *)Frens::f_malloc(sizeof(FIL));
    char *line = (char *)Frens::f_malloc(512);
    pop.keys = (uint32_t *)Frens::f_malloc(ATTRACT_POPULAR_MAX * sizeof(uint32_t));
    if (fil && line && pop.keys && f_open(fil, file, FA_READ) == FR_OK)
    {
        while (f_gets(line, 512, fil) && pop.count < ATTRACT_POPULAR_MAX)
        {
            char *hash = strchr(line, '#');
            if (hash)
                *hash = 0;
            for (char *tok = strtok(line, " \t\r\n"); tok && pop.count < ATTRACT_POPULAR_MAX;
                 tok = strtok(nullptr, " \t\r\n"))
            {
                pop.keys[pop.count++] = attractHashLower(2166136261u, tok);
            }
        }
        f_close(fil);
        std::sort(pop.keys, pop.keys + pop.count);
        printf("Attract mode: %d popular-game keys in %s\n", pop.count, file);
    }
    Frens::f_free(fil);
    Frens::f_free(line);
    if (!pop.count)
    {
        Frens::f_free(pop.keys);
        pop.keys = nullptr;
    }
}

static bool attractIsPopular(const AttractPopular &pop, const char *name)
{
    if (!pop.count)
        return false;
    char key[ROMLISTER_MAXPATH];
    attractTitleKey(name, key, sizeof(key));
    return key[0] && std::binary_search(pop.keys, pop.keys + pop.count, attractHashLower(2166136261u, key));
}

// Reservoir sampling: every game offered so far had the same chance to be kept.
struct AttractReservoir
{
    char *dir;  // FF_MAX_LFN
    char *name; // ROMLISTER_MAXPATH
    uint32_t seen;
};

static void attractOffer(AttractReservoir &r, const char *dir, const char *name)
{
    r.seen++;
    if (get_rand_32() % r.seen == 0)
    {
        snprintf(r.dir, FF_MAX_LFN, "%s", dir);
        snprintf(r.name, ROMLISTER_MAXPATH, "%s", name);
    }
}

// A pile of games with its own round. One pass over the games makes three draws
// per pile at once: among the games this round has not shown (the normal pick),
// among all but the game shown last (the first of a new round), and among all
// (a pile of one).
struct AttractPile
{
    const char *what; // for the log
    char file[48];    // its round file
    AttractRound round;
    AttractReservoir fresh, other, any;
};

struct AttractScan
{
    AttractPile *popular, *rest;
    const AttractPopular *list;
    uint32_t last; // the game shown last, in either pile; 0: not known, each pile's own last then counts
};

static void attractConsider(Frens::RomLister &rl, const char *dir, AttractScan &scan)
{
    Frens::RomLister::RomEntry *e = rl.GetEntries();
    for (size_t i = 0; e && i < rl.Count(); i++)
    {
        if (e[i].IsDirectory || attractSkipped(e[i].Path))
            continue;
        AttractPile &pile = attractIsPopular(*scan.list, e[i].Path) ? *scan.popular : *scan.rest;
        const uint32_t h = attractGameHash(dir, e[i].Path);
        attractOffer(pile.any, dir, e[i].Path);
        // the game shown last does not come straight back
        if (scan.last ? h == scan.last : (h == scan.popular->round.last || h == scan.rest->round.last))
            continue;
        attractOffer(pile.other, dir, e[i].Path);
        if (!attractRoundHas(pile.round, h))
            attractOffer(pile.fresh, dir, e[i].Path);
    }
}

// A random game from root and three levels of folders below it, filtered as the rom
// browser filters them (RomLister: extensions, size, hidden and system folders).
// First the pile: the popular games count ATTRACT_POPULAR_WEIGHT times each.
// Then a game of that pile its round has not shown yet. The pick is written to
// the pile's round file before it starts, as a board without PSRAM restarts to
// load it. Its own frame, so that the RomLister is off the stack before the game
// loads.
static __attribute__((noinline)) bool attractPickRandomRom(const char *root, const char *allowedExtensions,
                                                           char *dir, char *name)
{
    FILINFO *fno = (FILINFO *)Frens::f_malloc(sizeof(FILINFO));
    bool isDir = fno && f_stat(root, fno) == FR_OK && (fno->fattrib & AM_DIR);
    Frens::f_free(fno);
    if (!isDir)
    {
        printf("Attract mode: no folder %s\n", root);
        return false;
    }
    AttractPopular list;
    attractPopularLoad(list);
    AttractPile *piles = (AttractPile *)Frens::f_malloc(2 * sizeof(AttractPile));
    // six draws, each a directory and a name
    const size_t slot = FF_MAX_LFN + ROMLISTER_MAXPATH;
    char *bufs = (char *)Frens::f_malloc(6 * slot);
    // the folders below root still to list, as paths relative to it, one after
    // the other in names; folder[i] is where the i-th starts
    char *names = (char *)Frens::f_malloc(ATTRACT_FOLDER_NAMES);
    uint16_t *folder = (uint16_t *)Frens::f_malloc(ATTRACT_MAX_FOLDERS * sizeof(uint16_t));
    uint8_t *depth = (uint8_t *)Frens::f_malloc(ATTRACT_MAX_FOLDERS);
    char *sub = (char *)Frens::f_malloc(FF_MAX_LFN);
    if (!piles || !bufs)
    {
        Frens::f_free(list.keys);
        Frens::f_free(piles);
        Frens::f_free(bufs);
        Frens::f_free(names);
        Frens::f_free(folder);
        Frens::f_free(depth);
        Frens::f_free(sub);
        printf("Attract mode: out of memory\n");
        return false;
    }
    AttractPile &popular = piles[0], &rest = piles[1];
    popular.what = "popular";
    rest.what = "other";
    snprintf(popular.file, sizeof(popular.file), ATTRACTDIR "/attract_%s_popular.txt", FrensSettings::getEmulatorTypeString());
    attractRoundFile(rest.file, sizeof(rest.file));
    int b = 0;
    for (AttractPile *p : {&popular, &rest})
    {
        attractRoundLoad(p->round, p->file);
        for (AttractReservoir *r : {&p->fresh, &p->other, &p->any})
        {
            *r = {bufs + b * slot, bufs + b * slot + FF_MAX_LFN, 0};
            b++;
        }
    }
    AttractScan scan = {&popular, &rest, &list, list.count ? attractLastLoad() : 0u};
    int nsubs = 0;
    {
        Frens::RomLister rl(32768, allowedExtensions);
        size_t used = 0;
        // The folders in the listing rl holds, which is of the folder at path
        // (relative to root, "" for root itself) and level, go to the list.
        auto addFolders = [&](const char *path, int level) {
            Frens::RomLister::RomEntry *e = rl.GetEntries();
            for (size_t i = 0; names && folder && depth && e && i < rl.Count() && nsubs < ATTRACT_MAX_FOLDERS; i++)
            {
                if (!e[i].IsDirectory)
                    continue;
                if (attractSkippedFolder(e[i].Path))
                {
                    printf("Attract mode: not looking in %s%s%s\n", path, *path ? "/" : "", e[i].Path);
                    continue;
                }
                int n = snprintf(names + used, ATTRACT_FOLDER_NAMES - used, "%s%s%s", path, *path ? "/" : "", e[i].Path);
                if (n < 0 || used + n + 1 > ATTRACT_FOLDER_NAMES)
                    break;
                folder[nsubs] = (uint16_t)used;
                depth[nsubs++] = (uint8_t)(level + 1);
                used += n + 1;
            }
        };
        rl.list(root);
        addFolders("", 0);
        attractConsider(rl, root, scan);
        for (int i = 0; sub && i < nsubs; i++)
        {
            snprintf(sub, FF_MAX_LFN, "%s/%s", root, names + folder[i]);
            rl.list(sub);
            if (depth[i] < ATTRACT_FOLDER_DEPTH)
                addFolders(names + folder[i], depth[i]);
            attractConsider(rl, sub, scan);
        }
    }
    const uint32_t nPopular = popular.any.seen, nRest = rest.any.seen;
    printf("Attract mode: %lu games in %s and %d folders below it: %lu popular (%lu not shown yet), "
           "%lu others (%lu not shown yet)\n",
           (unsigned long)(nPopular + nRest), root, nsubs, (unsigned long)nPopular,
           (unsigned long)popular.fresh.seen, (unsigned long)nRest, (unsigned long)rest.fresh.seen);
    bool found = nPopular + nRest > 0;
    if (found)
    {
        const uint32_t tickets = ATTRACT_POPULAR_WEIGHT * nPopular + nRest;
        AttractPile *chosen = (get_rand_32() % tickets < ATTRACT_POPULAR_WEIGHT * nPopular) ? &popular : &rest;
        // A pile holding nothing but the game shown last gives way to the other
        // pile, when that has another game: the same game never comes twice in a row.
        AttractPile *otherPile = chosen == &popular ? &rest : &popular;
        if (chosen->other.seen == 0 && otherPile->other.seen > 0)
            chosen = otherPile;
        AttractPile &pile = *chosen;
        const bool newRound = pile.fresh.seen == 0;
        // a new round does not start with the last game unless it is the only one
        const AttractReservoir &r = !newRound ? pile.fresh : pile.other.seen ? pile.other : pile.any;
        if (newRound)
            printf("Attract mode: every %s game shown, a new round\n", pile.what);
        printf("Attract mode: from the %s games\n", pile.what);
        snprintf(dir, FF_MAX_LFN, "%s", r.dir);
        snprintf(name, ROMLISTER_MAXPATH, "%s", r.name);
        attractMakeDir();
        attractRoundAdd(pile.file, dir, name, newRound);
        if (list.count)
            attractLastSave(dir, name);
    }
    Frens::f_free(popular.round.seen);
    Frens::f_free(rest.round.seen);
    Frens::f_free(list.keys);
    Frens::f_free(piles);
    Frens::f_free(bufs);
    Frens::f_free(sub);
    Frens::f_free(names);
    Frens::f_free(folder);
    Frens::f_free(depth);
    return found;
}

// Starts a random game and returns with rompath set, as menu() does after a
// pick; or does not return: the restart that loads the rom on a board without
// PSRAM, or back to the loader when there is nothing (more) to show.
static __attribute__((noinline)) void attractStartRandomRom(char *errorMessage, bool isFatal,
                                                            const char *allowedExtensions, char *rompath)
{
    if (isFatal || errorMessage[0])
    {
        printf("Attract mode: %s\n", errorMessage);
        Frens::attractNext();
    }
    if (Frens::attractGameStarted())
    {
        // menu() again after the game started: it ended or could not be loaded
        printf("Attract mode: the game is over\n");
        Frens::attractNext();
    }
    char *dir = (char *)Frens::f_malloc(FF_MAX_LFN);
    char *name = (char *)Frens::f_malloc(ROMLISTER_MAXPATH);
    char *root = (char *)Frens::f_malloc(FF_MAX_LFN);
    if (!dir || !name || !root)
    {
        printf("Attract mode: out of memory\n");
        Frens::attractNext();
    }
    FrensSettings::getDefaultRomDir(root, FF_MAX_LFN);
    bool found = attractPickRandomRom(root, allowedExtensions, dir, name);
    Frens::f_free(root);
    if (!found)
    {
        Frens::attractNext();
    }
    printf("Attract mode: starting %s/%s\n", dir, name);
    Frens::attractSetGameStarted();
    globalErrorMessage = errorMessage;
    bool ok = startRom(dir, name, rompath);
    Frens::f_free(dir);
    Frens::f_free(name);
    if (!ok || errorMessage[0])
    {
        printf("Attract mode: cannot start it: %s\n", errorMessage);
        Frens::attractNext();
    }
    if (!Frens::isPsramEnabled() && !skipRebootAfterMenu)
    {
        // As at the end of menu(): flashrom() loads it after the restart, which
        // the loader resumes. scratch[7] still says attract mode.
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
        wiipad_end();
#endif
        Frens::resetWifi();
        printf("Attract mode: restarting to load the game\n");
        watchdog_enable(1, 1);
        while (1)
        {
            tight_loop_contents();
        }
    }
    Frens::PaceFrames60fps(true, true); // reset frame pacing, as menu() does
}
#endif

#if PICO_RP2350
// Play the highlighted WAV file, or stop it when it is playing. Not inlined: the path would stay on
// the stack of menu(), below everything that is opened from the list.
static void __attribute__((noinline)) playOrStopWav(const char *dir, const char *file)
{
    char fullWavPath[FF_MAX_LFN];
    snprintf(fullWavPath, sizeof(fullWavPath), "%s/%s", dir, file);

    // If same track is already playing, stop it; else start new track
    if (wavplayer::isPlaying() && isLastWavPath(fullWavPath))
    {
        printf("Stopping WAV playback: %s\n", fullWavPath);
        wavplayer::reset();
        setLastWavPath(nullptr);
        return;
    }
    printf("Playing WAV file: %s\n", fullWavPath);
    wavplayer::reset();
    if (wavplayer::use_file(fullWavPath))
    {
        Frens::setVolume(settings.volumeLevel);
        wavplayer::resume();
        setLastWavPath(fullWavPath);
    }
    else
    {
        printf("Error opening WAV file: %s\n", fullWavPath);
    }
}
#endif

void menu(const char *title, char *errorMessage, bool isFatal, bool showSplash, const char *allowedExtensions, char *rompath)
{
    FRESULT fr;
    // No FIL here on purpose: it is 592 bytes and this frame lives for the
    // whole menu, on a 3 KB stack. File access goes through helpers that take
    // their FIL off the heap.
    DWORD PAD1_Latch;
    char *curdir = nullptr; // FF_MAX_LFN bytes, not on the stack
    auto clockFreq = clock_get_hz(clk_sys) / 1000; // in kHz
#if !PICO_RP2350
    EXT_AUDIO_DISABLE();
#endif
#if ENABLE_VU_METER
    turnOffAllLeds();
#endif
    // artworkEnabled = isArtWorkEnabled();
    crcOffset = FrensSettings::getEmulatorType() == FrensSettings::emulators::NES ? 16 : 0; // crc offset according to  https://github.com/ducalex/retro-go-covers
    printf("Emulator: %s, crcOffset: %d\n", FrensSettings::getEmulatorTypeString(), crcOffset);
#if FRENS_ATTRACT_APP
    if (Frens::attractActive())
    {
        attractStartRandomRom(errorMessage, isFatal, allowedExtensions, rompath);
        return;
    }
#endif
    int margintop = 0, marginbottom = 0;
    Frens::Video::marginsSuspend(margintop, marginbottom);
#if FRENS_VIDEO_HAS_MARGINS
    printf("Top margin: %d, bottom margin: %d\n", margintop, marginbottom);
#endif
    scaleMode8_7_ = Frens::applyScreenMode(ScreenMode::NOSCANLINE_1_1);
    abSwapped = 1; // Swap A and B buttons, so menu is consistent across different emulators
    Frens::PaceFrames60fps(true, true);
    //Frens::waitForVSync();
    //
    menutitle = (char *)title;
    int totalFrames = -1;
    menuApplyOverscan(settings.flags.menuOverscan);
#if FRENS_GFX_MENU
    s_overGame = false;
    gfxLayout(settings.lcd.menuTheme);
#endif
    clampBrowserSelection();
    globalErrorMessage = errorMessage;

    printf("Starting Menu\n");
    // allocate buffers

    printf("Allocating %d bytes for screenbuffer\n", screenbufferSize);
    screenBuffer = (charCell *)Frens::f_malloc(screenbufferSize); // (charCell *)InfoNes_GetRAM(&ramsize);
    size_t directoryContentsBufferSize = 32768;
    // void *buffer = (void *)Frens::f_malloc(directoryContentsBufferSize); // InfoNes_GetChrBuf(&chr_size);
    Frens::RomLister romlister(directoryContentsBufferSize, allowedExtensions);

    if (strlen(errorMessage) > 0)
    {
        if (isFatal) // SD card not working, show error
        {
            DisplayFatalError(errorMessage);
        }
        else
        {
            showMessageBox("An error has occurred", CRED, errorMessage);
        }
        showSplash = false;
    }
#if USE_I2S_AUDIO == PICO_AUDIO_I2S_DRIVER_TLV320
    if (EXT_AUDIO_DACERROR())
    {
        DisplayDacError();
    }
#endif
#if FRENS_GFX_MENU
    bool fromSplash = false;
#endif
    if (showSplash && !watchdog_enable_caused_reboot())
    {
        showSplash = false;
#if !BOOTLOADER_BUILD
        printf("Showing splash screen\n");
        showSplashScreen();
#if FRENS_GFX_MENU
        fromSplash = true;
#endif
#else
        printf("Bootloader build, skipping splash screen\n");
#endif
    }
    srand(get_rand_32()); // Seed the random number generator for screensaver
    // Scratch for the path picked in the recently played list. Allocated after
    // the error handling above, which can call DisplayFatalError and never
    // return. Feature degrades gracefully when it cannot be allocated.
    recentLaunchPath = (char *)Frens::f_malloc(RECENTGAMES_MAXPATH);
    curdir = (char *)Frens::f_malloc(FF_MAX_LFN);
    if (recentLaunchPath)
    {
        recentLaunchPath[0] = 0;
    }
    romlister.list(settings.currentDir);
#if FRENS_GFX_MENU
    if (Frens::Video::fbActive())
    {
        f_getcwd(settings.currentDir, FF_MAX_LFN); // the root, when the folder is gone
        openBrowser(crcOffset);
    }
#endif
    backToRoms(romlister);
#if FRENS_GFX_MENU
    if (fromSplash && Frens::Video::fbActive())
        MenuBrowser::reveal();
#endif
    bool startGame = false;
    bool startRecent = false;
    int oldIndex = -1;
    bool isWav = false;
    waitForNoButtonPress();
    while (1)
    {
        char fileExt[8];
        auto frameCount = Menu_LoadFrame();
      
        auto index = settings.selectedRow - STARTROW + settings.firstVisibleRowINDEX;
        auto entries = romlister.GetEntries();
        selectedRomOrFolder = (romlister.Count() > 0) ? entries[index].Path : nullptr;
   
#if PICO_RP2350
        if (selectedRomOrFolder  && entries[index].IsDirectory == false )
        {
            // check if selected file is a .wav file
            Frens::getextensionfromfilename(selectedRomOrFolder, fileExt, sizeof(fileExt));
            isWav = (strcasecmp(fileExt, ".wav") == 0);
        } else {
            isWav = false;
        }
#endif
// SGX auto-clock-switch: .sgx ROMs run at the max clock (384 MHz). USB is
// divided from PLL_SYS there and HSTX runs from PLL_USB, so the built-in USB
// port keeps working on every board (see setClocksAndStartStdio()).
#if HSTX && SGX
        // Skip per-ROM auto-switch when user explicitly locked overclock on:
        // the system stays at FLASHPARAM_MAX_FREQ_KHZ for every ROM.
        if (!settings.flags.overclock && selectedRomOrFolder && entries[index].IsDirectory == false && oldIndex != index)
        {
            oldIndex = index;
            if ( strncasecmp(fileExt, ".sgx", 4) == 0)
            {
                if (clockFreq != Frens::getMaxFreqKHz())
                {
                    char message[40];
                    snprintf(message, sizeof(message), "Setting clock to  %dMHZ for SGX", Frens::getMaxFreqKHz() /1000);
                    showLoadingScreen(message, 60);
                    FrensSettings::savesettings(); // save current settings before changing clock
                    if (Frens::WriteMaxValuesToFlash() == false)
                    {
                        printf("Failed to write flash params for high clock\n");
                    }
                }
            } else {
                if (clockFreq != Frens::getMinFreqKHz())
                {
                    char message[40];
                    snprintf(message, sizeof(message), "Setting clock to  %dMHZ", Frens::getMinFreqKHz() /1000);
                    showLoadingScreen(message, 60);
                    FrensSettings::savesettings(); // save current settings before changing clock
                    if (Frens::WriteMinValuesToFlash() == false)
                    {
                        printf("Failed to write flash params for low clock\n");
                    }
                }
            }
        }
#endif
#if RETROJAM
        // retroJam: adjust clock speed and crc offset based on selected ROM type
        if (selectedRomOrFolder && entries[index].IsDirectory == false && oldIndex != index)
        {        
            oldIndex = index;
            // set emulator type based on file extension of the currently selected ROM           
            if (!isWav)
            {
                FrensSettings::setEmulatorType((const char *)fileExt);
                crcOffset = FrensSettings::getEmulatorType() == FrensSettings::emulators::NES ? 16 : 0; // crc offset according to  https://github.com/ducalex/retro-go-covers
            }
            // printf("Emulator: %s, settingstype %s, crcOffset: %d, Current clock freq: %d kHz\n", FrensSettings::getEmulatorTypeString(), FrensSettings::getEmulatorTypeString(true), crcOffset, (unsigned int)clockFreq);
            // Sega Genesis: adjust to higher clock speed.
            // printf(" Current clock freq: %d kHz\n", (unsigned int)clockFreq);
            if (FrensSettings::getEmulatorType() == FrensSettings::emulators::GENESIS && !isWav)
            {
                // Skip clock switch when user locked overclock on (stay at MAX).
                if (!settings.flags.overclock && clockFreq != Frens::getMaxFreqKHz())
                {
                    char message[40];
                    snprintf(message, sizeof(message), "Setting clock to  %dMHZ", Frens::getMaxFreqKHz() /1000);
                    showLoadingScreen(message, 60);
                    FrensSettings::savesettings(); // save current settings before changing clock
                    if (Frens::WriteMaxValuesToFlash() == false)
                    {
                        printf("Failed to write flash params for high clock\n");
                    }
                }
            }
            else
            {
                // Skip clock switch when user locked overclock on (stay at MAX).
                if (!settings.flags.overclock && clockFreq != Frens::getMinFreqKHz())
                {
                    char message[40];
                    snprintf(message, sizeof(message), "Setting clock to  %dMHZ", Frens::getMinFreqKHz() /1000);
                    showLoadingScreen(message, 60);
                    FrensSettings::savesettings(); // save current settings before changing clock
                    if (Frens::WriteMinValuesToFlash() == false)
                    {
                        printf("Failed to write flash params for low clock\n");
                    }
                }
            }
        }
#endif
        errorInSavingRom = false;
#if FRENS_GFX_MENU
        if (Frens::Video::fbActive())
        {
            if (!startGame) // chosen on the info screen, which stays until the game loads
                browserFrame(romlister);
        }
        else
#endif
        DrawScreen(settings.selectedRow);
        RomSelect_PadState(&PAD1_Latch);
        if (resetScreenSaver)
        {
            resetScreenSaver = false;
            totalFrames = frameCount;
        }
        if (PAD1_Latch > 0 || startGame)
        {
#if FRENS_GFX_MENU
            if (PAD1_Latch & ~(UP | DOWN | LEFT | RIGHT))
                MenuBrowser::finish(); // a panel may come over it
#endif
#if !HSTX
            if ((PAD1_Latch)&UP && (PAD1_Latch & SELECT))
            {
                if (clockFreq == Frens::getMaxFreqKHz())
                {
                    printf("Emergency reset to low clock speed requested\n");
                    // Emergency reset to default settings and clock speed
                    // This can be used to in case there is no display or unstable display because of high clock speed settings
                    FrensSettings::resetsettings();
                    FrensSettings::savesettings();
                    Frens::WriteMinValuesToFlash();
                } else {
                    printf("Emergency reset requested, but already at low clock speed\n");
                }
            }
#endif
            // reset horizontal scroll of highlighted row
            settings.horzontalScrollIndex = 0;
            putText(3, settings.selectedRow, selectedRomOrFolder, settings.fgcolor, settings.bgcolor);
            putText(SCREEN_COLS - 1, settings.selectedRow, " ", settings.bgcolor, settings.bgcolor);
            // if ((PAD1_Latch & Y) == Y)
            // {
            //     fgcolor++;
            //     if (fgcolor > 63)
            //     {
            //         fgcolor = 0;
            //     }
            //     printf("fgColor++ : %02d (%04x)\n", fgcolor, NesMenuPalette[fgcolor]);
            //     displayRoms(romlister, firstVisibleRowINDEX);
            // }
            // else if ((PAD1_Latch & X) == X)
            // {
            //     bgcolor++;
            //     if (bgcolor > 63)
            //     {
            //         bgcolor = 0;
            //     }
            //     printf("bgColor++ : %02d (%04x)\n", bgcolor, NesMenuPalette[bgcolor]);
            //     displayRoms(romlister, firstVisibleRowINDEX);
            // }
            // else
            if ((PAD1_Latch & UP) == UP && selectedRomOrFolder)
            {
                if (settings.selectedRow > STARTROW)
                {
                    settings.selectedRow--;
                }
                else
                {
                    if (settings.firstVisibleRowINDEX > 0)
                    {
                        settings.firstVisibleRowINDEX--;
                    }
                    else
                    {
                        settings.firstVisibleRowINDEX = romlister.Count() - LISTPAGE;
                        settings.selectedRow = LISTEND;
                        if (settings.firstVisibleRowINDEX < 0)
                        {
                            settings.firstVisibleRowINDEX = 0;
                            settings.selectedRow = romlister.Count() + STARTROW - 1;
                        }
                    }
                    showRoms(romlister);
                }
            }
            else if ((PAD1_Latch & DOWN) == DOWN && selectedRomOrFolder)
            {
                if (settings.selectedRow < LISTEND && (index) < romlister.Count() - 1)
                {
                    settings.selectedRow++;
                }
                else
                {
                    if (index < romlister.Count() - 1)
                    {
                        settings.firstVisibleRowINDEX++;
                        showRoms(romlister);
                    }
                    else
                    {

                        settings.firstVisibleRowINDEX = 0;
                        settings.selectedRow = STARTROW;
                        showRoms(romlister);
                    }
                }
            }
            else if ((PAD1_Latch & LEFT) == LEFT && selectedRomOrFolder)
            {
                settings.firstVisibleRowINDEX -= LISTPAGE;
                settings.selectedRow = STARTROW;
                if (settings.firstVisibleRowINDEX < 0)
                {
                    settings.firstVisibleRowINDEX = romlister.Count() - LISTPAGE;
                    settings.selectedRow = LISTEND;
                    if (settings.firstVisibleRowINDEX < 0)
                    {
                        settings.firstVisibleRowINDEX = 0;
                        settings.selectedRow = romlister.Count() + STARTROW - 1;
                    }
                }
                showRoms(romlister);
            }
            else if ((PAD1_Latch & RIGHT) == RIGHT && selectedRomOrFolder)
            {
                if (settings.firstVisibleRowINDEX + LISTPAGE < romlister.Count())
                {
                    settings.firstVisibleRowINDEX += LISTPAGE;
                }
                else
                {
                    settings.firstVisibleRowINDEX = 0;
                }
                settings.selectedRow = STARTROW;
                showRoms(romlister);
            }
            else if ((PAD1_Latch & B) == B)
            {
                oldIndex = -1;
                fr = f_getcwd(settings.currentDir, FF_MAX_LFN); // f_getcwd(settings.currentDir, FF_MAX_LFN);
                if (fr == FR_OK)
                {

                    if (strcmp(settings.currentDir, "/") != 0)
                    {
                        // Capture the directory we're leaving so we can
                        // re-highlight it in the parent listing.
                        char childName[ROMLISTER_MAXPATH] = {0};
                        const char *slash = strrchr(settings.currentDir, '/');
                        if (slash && *(slash + 1) != '\0')
                        {
                            strncpy(childName, slash + 1, sizeof(childName) - 1);
                        }

                        romlister.list("..");

                        int foundIndex = -1;
                        if (childName[0] != '\0')
                        {
                            auto *parentEntries = romlister.GetEntries();
                            for (size_t i = 0; i < romlister.Count(); ++i)
                            {
                                if (parentEntries[i].IsDirectory &&
                                    strcasecmp(parentEntries[i].Path, childName) == 0)
                                {
                                    foundIndex = (int)i;
                                    break;
                                }
                            }
                        }

                        if (foundIndex >= 0)
                        {
                            settings.firstVisibleRowINDEX =
                                (foundIndex / LISTPAGE) * LISTPAGE;
                            settings.selectedRow =
                                STARTROW + (foundIndex - settings.firstVisibleRowINDEX);
                        }
                        else
                        {
                            settings.firstVisibleRowINDEX = 0;
                            settings.selectedRow = STARTROW;
                        }
                        showRoms(romlister);
                        fr = f_getcwd(settings.currentDir, FF_MAX_LFN); // f_getcwd(settings.currentDir, FF_MAX_LFN);
                        if (fr == FR_OK)
                        {
                            printf("Current dir: %s\n", settings.currentDir);
                        }
                        else
                        {
                            printf("Cannot get current dir: %d\n", fr);
                        }
                    }
                }
                else
                {
                    printf("Cannot get current dir: %d\n", fr);
                }
            }
            else if ((PAD1_Latch & SELECT) == SELECT)
            {
                // Open settings menu
                auto settingsResult = showSettingsMenu();
                if (settingsResult == 1)
                {
                    // reload rom list to apply possible changes
                    romlister.list(settings.currentDir);
#if FRENS_GFX_MENU
                    s_artworkCheckedFor = FrensSettings::emulators::MULTI; // a PC may have put a pack on the card
                    MenuBrowser::forget(isArtWorkEnabled());
#endif
                }
                if (settingsResult == 2)
                {
                    // start screensaver
                    screenSaver();
                }
                if (settingsResult == 6)
                {
                    // A game was picked in the recently played list.
                    startRecent = true;
                    break;
                }
#if FRENS_GFX_MENU
                gfxLayout(settings.lcd.menuTheme);
#endif
                clampBrowserSelection(); // the overscan setting may have changed the page size
                backToRoms(romlister);
                totalFrames = -1; // re-seed: frames spent in the settings menu are not idle time
                continue;         // skip other processing this frame
            }
            else if ((PAD1_Latch & X) == X)
            {
                // Recently played games. Also reachable from the settings menu
                // (SELECT), which is the route for pads without an X button -
                // notably a NES pad on the GPIO port.
                if (recentLaunchPath && showRecentGamesMenu(recentLaunchPath, RECENTGAMES_MAXPATH) == 1)
                {
                    startRecent = true;
                    break; // launch it below, outside the browser loop
                }
                backToRoms(romlister);
                totalFrames = -1; // re-seed: frames spent in the list are not idle time
                continue;         // skip other processing this frame
            }
            else if ((PAD1_Latch & START) == START && ((PAD1_Latch & SELECT) != SELECT) && !isWav)
            {
                // show screen with ArtWork

#if FRENS_GFX_MENU
                if (Frens::Video::fbActive())
                {
                    if (selectedRomOrFolder && !entries[index].IsDirectory && isArtWorkEnabled())
                    {
                        const int action = showInfo();
                        startGame = action == 1;
                        if (action == 2)
                            screenSaver();
                        if (!startGame)
                            backToRoms(romlister);
                        totalFrames = -1; // re-seed: frames spent there are not idle time
                    }
                }
                else
#endif
                if (!entries[index].IsDirectory && selectedRomOrFolder && isArtWorkEnabled())
                {
                    // if (strcmp(emulator, "MD") == 0)
                    // {
                    showLoadingScreen("Metadata loading...");
                    //}
                    // romlister.ClearMemory();
                    fr = f_getcwd(curdir, FF_MAX_LFN);
                    FSIZE_t romsize = 0;
                    // printf("Current dir: %s\n", curdir);
                    uint32_t crc = GetCRCOfRomFile(curdir, selectedRomOrFolder, rompath, romsize);
                    int startAction = showartwork(crc, romsize);
                    switch (startAction)
                    {
                    case 0:
                        break;
                    case 1:
                        startGame = true;
                        break;
                    case 2:

                        screenSaver();

                        break;
                    default:
                        break;
                    }
                    romlister.list(curdir);
                    backToRoms(romlister);
                }
            }
            else if ((startGame || (PAD1_Latch & A) == A) && selectedRomOrFolder && !isWav)
            {
                oldIndex = -1;
                if (entries[index].IsDirectory && !startGame)
                {
                    romlister.list(selectedRomOrFolder);
                    settings.firstVisibleRowINDEX = 0;
                    settings.selectedRow = STARTROW;
                    showRoms(romlister);
                    // get full path name of folder
                    fr = f_getcwd(settings.currentDir, FF_MAX_LFN); //  f_getcwd(settings.currentDir, FF_MAX_LFN);
                    if (fr != FR_OK)
                    {
                        printf("Cannot get current dir: %d\n", fr);
                    }
                    printf("Current dir: %s\n", settings.currentDir);
                }
                else
                {
#if PICO_RP2350
                    // Stop any playing WAV file
                    wavplayer::reset();
                    setLastWavPath(nullptr);
#endif
                    showLoadingScreen();
                    fr = f_getcwd(curdir, FF_MAX_LFN);
                    printf("Current dir: %s\n", curdir);
                    if (startRom(curdir, selectedRomOrFolder, rompath))
                    {
                        break; // from while(1) loop, so we can reboot or return to main.cpp
                    }
#if FRENS_GFX_MENU
                    startGame = false;
                    backToRoms(romlister);
#endif
                }
            }
            else if (((PAD1_Latch & A) == A || (PAD1_Latch & START) == START) && selectedRomOrFolder && isWav)
            {
#if PICO_RP2350
                fr = f_getcwd(curdir, FF_MAX_LFN);
                playOrStopWav(curdir, selectedRomOrFolder);
#endif
            }
        }
        // Refresh selectedRomOrFolder in case navigation changed selectedRow this frame
        auto newIdx = settings.selectedRow - STARTROW + settings.firstVisibleRowINDEX;
        selectedRomOrFolder = (romlister.Count() > 0) ? entries[newIdx].Path : nullptr;

        // scroll selected row horizontally if textsize exceeds rowlength
        if (selectedRomOrFolder)
        {
            if ((frameCount % 30) == 0)
            {
                if (strlen(selectedRomOrFolder + settings.horzontalScrollIndex) >= VISIBLEPATHSIZE)
                {
                    settings.horzontalScrollIndex++;
                }
                else
                {
                    settings.horzontalScrollIndex = 0;
                }
                putText(3, settings.selectedRow, selectedRomOrFolder + settings.horzontalScrollIndex, settings.fgcolor, settings.bgcolor);
                putText(SCREEN_COLS - 1, settings.selectedRow, " ", settings.bgcolor, settings.bgcolor);
            }
        }
        if (totalFrames == -1)
        {
            totalFrames = frameCount;
        }
        if ((frameCount - totalFrames) > 800)
        {
            // printf("Starting screensaver\n");
            totalFrames = -1;
            // romlister.ClearMemory();

            if (!wavplayer::isPlaying())
            {
                screenSaver();
                romlister.list(".");
                backToRoms(romlister);
            }
        }
    } // while 1

    // A game picked from the recently played list is started here, outside the
    // browser loop, so it takes exactly the same path as a normal launch.
    if (startRecent)
    {
        printf("Recent: launching '%s'\n", recentLaunchPath ? recentLaunchPath : "(null)");
        showLoadingScreen();
        char *slash = recentLaunchPath ? strrchr(recentLaunchPath, '/') : nullptr;
        if (slash)
        {
            *slash = 0; // split "<dir>/<name>" in place; dir is "" in the root
            bool ok = startRom(recentLaunchPath, slash + 1, rompath);
            printf("Recent: startRom(dir='%s', name='%s') -> %d, rompath='%s'\n",
                   recentLaunchPath, slash + 1, ok, rompath);
        }
        else
        {
            printf("Recent: no directory separator in path, cannot start\n");
        }
    }

#if FRENS_GFX_MENU
    MenuBrowser::close();
#endif
    ClearScreen(CBLACK); // Removes artifacts from previous screen
                         // Wait until user has released all buttons
    waitForNoButtonPress();
    Frens::f_free(screenBuffer);
#if FRENS_GFX_MENU
    MenuGfx::end();
#endif
#if PICO_RP2350 && FRENS_WAV_IN_PSRAM
    // a WAV may still play when the game comes from the recently played list
    wavplayer::reset();
    setLastWavPath(nullptr);
#endif
    Frens::f_free(recentLaunchPath);
    Frens::f_free(curdir);
    recentLaunchPath = nullptr;
    // Frens::f_free(buffer);

    FrensSettings::savesettings();
     // Reset the screen mode to the original settings
    scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode);
    Frens::Video::marginsRestore(margintop, marginbottom);
    // When PSRAM is not enabled, we need to reboot the system to start the emulator with the selected rom. In this case
    // a reboot is neccessary to avoid lockups.
    // If PSRAM is enabled, the rom is already loaded in PSRAM and the emulator will start the rom directly and we don't need to reboot.
    // skipRebootAfterMenu is the START_FLASHED_ROM_WITHOUT_REBOOT testing path:
    // the rom is already in flash and verified, so there is nothing to program.
    if (!Frens::isPsramEnabled() && !skipRebootAfterMenu)
    {
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
        wiipad_end();
#endif
        // Don't return from this function call, but reboot in order to get avoid several problems with sound and lockups (WII-pad)
        // After reboot the emulator will flash the rom and start the selected game.
        Frens::resetWifi();
        printf("Rebooting to start %s\n", rompath[0] ? rompath : "(rom named in " ROMINFOFILE ")");
        watchdog_enable(1, 1);
        while (1)
        {
            tight_loop_contents();
            // printf("Waiting for reboot...\n");
        };
        // Never return
    }
    menuStreamEnd(); // not earlier: the empty screen stays while the settings are saved
    Frens::restoreScanlines();
    Frens::PaceFrames60fps(true, true); // reset frame pacing
    //Frens::waitForVSync();
}
