#ifndef SETTINGS
#define SETTINGS
#include "ff.h"
#include "FrensHelpers.h"
#include <stdint.h>


extern struct settings settings;
#define SETTINGS_VERSION 115

// settings.lcd.view: how an LCD shows a game whose picture is 256 pixels wide (the apps that offer
// 8:7 screen modes). The menus are always shown 1:1.
enum class LcdView
{
    ORIGINAL,   // 1:1, square pixels, with the side borders
    ASPECT_8_7, // 288 pixels wide, as HDMI's 8:7 modes show it
    FULL_WIDTH, // 320 pixels wide, the whole screen
    COUNT,
};

struct settings
{
    unsigned short version = SETTINGS_VERSION; // version of settings structure

    ScreenMode screenMode;
    short firstVisibleRowINDEX;
    short selectedRow;
    short horzontalScrollIndex;
    unsigned short fgcolor;
    unsigned short bgcolor;
    // int reserved[3];
    char currentDir[FF_MAX_LFN];
    int8_t volumeLevel; // Volume setting in dB steps, FRENS_VOLUME_MIN..FRENS_VOLUME_MAX: the TLV320 DAC (Fruit Jam) or the PWM output (16 = its original level)
    uint8_t scanlineType;
    // The display options of an LCD (FRENS_LCD builds; other builds keep them as the file has
    // them). This byte used to be the padding in front of flags, which the code always left at 0,
    // so the file keeps its size and version and an older file reads as Original, tear-free off.
    struct
    {
        uint8_t view : 2;        // LcdView: how the game picture fills the screen
        uint8_t tearFree : 1;    // 1 = games that present their frames (display_sync.h) wait for
                                 // the screen, so the picture cannot tear but they run slower;
                                 // 0 = the screen is refreshed continuously (SNES: 60 fps instead
                                 // of 40 with frame skip off, no tearing seen on the Touch Deck)
        uint8_t menuNoTune : 1;  // not of the LCD: 1 = the graphical menu starts without its tune
        uint8_t menuClicks : 1;  // not of the LCD: 1 = the graphical menu clicks when a button is
                                 // pressed. The spare bits (0) of older saved files keep the tune
                                 // and select no clicks.
        uint8_t menuHideArt : 1; // not of the LCD: 1 = the graphical rom browser shows the list over
                                 // the full width, without the box art. The other builds keep it as
                                 // the file has it, as menuTheme.
        uint8_t menuTheme : 2;   // not of the LCD: the colors of the graphical menu (menu_gfx.h),
                                 // 0 = dark. The other builds keep it as the file has it.
    } lcd;
    // 32-bit bitfield container: keeps the bits packed into a single storage
    // unit so adding new flags doesn't change layout per-bit. 16 bits used,
    // 16 spare. Bumping SETTINGS_VERSION above invalidates older saved files
    // whose layout used the 16-bit container.
    struct
    {
        uint32_t useExtAudio : 1;      // 0 = use DVIAudio, 1 = use external Audio
        uint32_t enableVUMeter : 1;    // 0 = disable VU meter, 1 = enable VU meter
        uint32_t borderMode : 2;       // BorderMode enum (2 bits)
        uint32_t dmgLCDPalette : 2;    // DMG LCD Palette (2 bits) 0=Green 1=Color 2=B&W
        uint32_t audioEnabled : 1;     // 1 = audio on, 0 = audio muted
        uint32_t displayFrameRate : 1; // 1 = show FPS overlay, 0 = do not show
        uint32_t frameSkip : 1;        // 1 = enable frame skipping, 0 = disable frame skipping
        uint32_t scanlineOn : 1;       // 1 = scanlines on, 0 = scanlines off
       // uint32_t fruitJamEnableInternalSpeaker : 1; // 1 = enable Fruit Jam internal speaker, 0 = disable
        uint32_t rapidFireOnA : 1;     // 1 = rapid fire on A button, 0 = off
        uint32_t rapidFireOnB : 1;     // 1 = rapid fire on B button, 0 = off
        uint32_t useDVIModeForHDMI : 1; // 1 = use DVI mode for HDMI output (lower latency, but no audio), 0 = use HDMI mode (required for audio, but slightly higher latency)
        uint32_t autoSwapFDS : 1;      // 1 = automatically swap FDS disk sides when loading a .fds file, 0 = do not auto swap (user must manually select "FDS Disk Swap" in settings menu to swap sides). Default to on, because it's less confusing for users if the correct disk side is automatically loaded.
        uint32_t autoInsertDiskA : 1;  // 1 = disk side A is pre-inserted at boot, 0 = disk starts ejected (user presses A to insert, allowing BIOS Mario/Luigi animation to play)
        uint32_t overclock : 1;        // 1 = boot/run at FLASHPARAM_MAX_FREQ_KHZ, 0 = FLASHPARAM_MIN_FREQ_KHZ
        uint32_t useFM : 1;            // SMS-only: 1 = YM2413 FM sound on (RP2350 only); 0 = PSG only
        uint32_t serialKeyboard : 1;   // TI-99/4A only: 1 = type characters arriving on the serial console into the machine. Off by default: an unconnected RX pin would otherwise frame noise into the emulated keyboard.
        uint32_t removeSpriteLimit : 1; // NES only: 1 = draw every sprite on a scanline (less flicker), 0 = hardware limit of 8. Inverted so that the spare bit (0) in older saved files keeps the limit on.
        uint32_t menuOverscan : 2;     // 0 = menu uses the whole screen, 1 = top and bottom text row blank, 2 = also first and last column blank. For TVs that cut off the edges.
        uint32_t genesisPad : 2;       // Genesis only: 0 = Auto (6 buttons when the cartridge header lists a 6-button pad), 1 = 3-button pad, 2 = 6-button pad
        uint32_t nesPalette : 4;       // NES only: index of the selected color palette. 0 = the board's default, which the spare bits (0) of older saved files select.
        uint32_t unusedVideoClockFix : 1; // Retired with 384 MHz: was the Video Clock Fix (HSTX from PLL_USB). Older saved files may hold 1 here, so reuse it only with a SETTINGS_VERSION bump.
        uint32_t snesButtonLayout : 1; // NES only, in game (not the menu or hotkeys): 1 = SNES layout, NES B/A on the left/bottom face button (SNES Y/B) of a pad with four, 0 = NES layout (SNES B/A). The spare bits (0) of older saved files select NES.
        uint32_t tateMode : 2;         // Vertical arcade games: 0 = Off, picture turned upright for a normal monitor; 1 = Bottom left, tate for a monitor turned clockwise (its bottom edge on the left); 2 = Bottom right, tate for a monitor turned counter-clockwise. The spare bits (0) of older saved files select 0.
        uint32_t reserved : 1;         // spare bits for future flags; reset to 0
    } flags; // 31 bits used + 1 reserved = full 32-bit container

};
// The settings file is this struct byte for byte. A change of its size must come with a
// SETTINGS_VERSION bump (and an update of this check).
static_assert(sizeof(struct settings) == 280, "settings layout changed: bump SETTINGS_VERSION");
namespace FrensSettings
{
   
    // Border rendering mode enumeration
    enum BorderMode
    {
        DEFAULTBORDER = 0, // Use default static border
        RANDOMBORDER = 1,  // Pick a random border each time (implementation dependent)
        THEMEDBORDER = 2,  // Use a border that matches current theme/game
        NOBORDER = 3       // No border: black around the game. The last value that fits in borderMode
    };
    typedef enum {
        NES = 0,
        SMS = 1,
        GAMEBOY = 2,
        GENESIS = 3,
        MULTI = 4,
        PCE = 5,
        O2EM = 6,
        SNES = 7,
        TI99 = 8,
        ARCADE = 9, // every arcade game (OutRun, Phoenix, Moon Cresta, Galagino, ...): one settings file, /settings_ARC.dat
        C64 = 10,   // Commodore 64 (and C128): pico-c64
        NGP = 11    // Neo Geo Pocket and Neo Geo Pocket Color: pico-ngpPlus
    } emulators;
    static emulators emulatorType = NES;
    void initSettings(emulators emu) ;
    void setEmulatorType(const char * fileextension);
    void savesettings();
    void loadsettings();
    void resetsettings(struct settings *settings = nullptr);
    emulators getEmulatorType();
    const char *getEmulatorTypeString(bool forSettings = false);
    emulators getEmulatorTypeForSettings();
#if FRENS_ATTRACT_APP
    // The folder resetsettings() starts the rom browser in: /roms/<type>, or
    // /roms/arcade. Attract mode picks its game there.
    void getDefaultRomDir(char *buf, size_t size);
#endif
}
extern const int8_t *g_settings_visibility;
extern const uint8_t *g_available_screen_modes;
// Non-const so the FDS disk-swap entry can be flipped on at runtime
// when a .fds image is loaded (see main.cpp).
extern int8_t g_settings_visibility_nes[];
extern const int8_t g_settings_visibility_gb[];
extern const int8_t g_settings_visibility_sms[];
extern const int8_t g_settings_visibility_md[];
extern const int8_t g_settings_visibility_pce[];
extern const int8_t g_settings_visibility_o2em[];
extern int8_t g_settings_visibility_snes[];
extern const int8_t g_settings_visibility_ti99[];
extern const int8_t g_settings_visibility_main[];
#endif