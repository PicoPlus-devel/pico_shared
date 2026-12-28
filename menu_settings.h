#pragma once
#include <stdint.h>
// Visibility-controlled menu settings for emulator configuration
// Each index corresponds to an option line when settings menu is opened via SELECT.
// Value 1 in g_option_visibility means the option is shown, 0 means hidden for current emulator.

enum MenuSettingsIndex {
    MOPT_EXIT_GAME = 0,
    MOPT_RESET_GAME,
    MOPT_REBOOT_TO_LOADER,   // Only shown when Frens::isLaunchedFromBootloader(): reboots to the emuLoader picker
    MOPT_SAVE_RESTORE_STATE,
    MOPT_SCREENMODE,
    MOPT_SCANLINES,
    MOPT_SCANLINE_TYPE,
    MOPT_FPS_OVERLAY,
    MOPT_AUDIO_ENABLE,
    MOPT_FRAMESKIP,
    MOPT_DISPLAY_MODE,
    MOPT_EXTERNAL_AUDIO,
    MOPT_FONT_COLOR,
    MOPT_FONT_BACK_COLOR,
    MOPT_FRUITJAM_VUMETER,
   // MOPT_FRUITJAM_INTERNAL_SPEAKER,
    MOPT_VOLUME_CONTROL,     // Volume of the DAC or the PWM output; apps show it with FRENS_VOLUME_CONTROL
    MOPT_DMG_PALETTE,
    MOPT_BORDER_MODE,
    MOPT_RAPID_FIRE_ON_A,
    MOPT_RAPID_FIRE_ON_B,
    MOPT_AUTO_INSERT_FDS_DISK_A, // Auto-insert disk side A at boot (On) or wait for user A press (Off)
    MOPT_AUTO_SWAP_FDS_DISK, // New menu option for automatically swapping FDS disk sides when loading a .fds file
    MOPT_FDS_DISK_SWAP,
    MOPT_OVERCLOCK,          // ROM browser only; 2 offers it in-game as well (games without a browser)
    MOPT_FM_AUDIO,
    MOPT_ENTER_BOOTSEL_MODE,
    MOPT_CONTROLLER_TEST,
    // Keep new options ahead of MOPT_COUNT and append only: every emulator
    // declares its g_settings_visibility_* array as a positional list sized
    // [MOPT_COUNT], so a trailing entry they do not initialise is simply zero
    // (hidden), while inserting in the middle would shift all their values.
    MOPT_RECENT_GAMES,
    MOPT_USB_DRIVE_MODE, // Rom browser only: shows the SD card on a PC over USB
    MOPT_CASSETTE,       // TI-99/4A cassette deck (CS1/CS2): pick a tape, play, record, rewind
    MOPT_DISK,           // TI-99/4A disk drives: mount a .dsk image into DSK1, DSK2 or DSK3
    MOPT_SERIAL_KEYBOARD, // TI-99/4A: type text arriving on the serial console into the machine
    MOPT_SPRITE_LIMIT,    // NES: 8 sprites per scanline limit. Listed below the FDS options, see menu.cpp
    MOPT_MENU_OVERSCAN,   // Blank menu edges for TVs that cut them off. Listed below the menu colors, see menu.cpp
    MOPT_GENESIS_PAD,     // Genesis: present a 3 or 6 button pad (Auto: the cartridge header decides)
    MOPT_NES_PALETTE,     // NES: color palette. Listed after Scanline Type, see menu.cpp
    MOPT_BUTTON_LAYOUT,   // NES: NES B/A on SNES Y/B (SNES) or SNES B/A (NES). Listed before Rapid Fire on A, see menu.cpp
    MOPT_TATE_MODE,       // Vertical arcade games: upright picture or tate for a turned monitor. Listed under Scanline Type, see menu.cpp
    MOPT_DISABLE_PSRAM,   // Testing aid: run as a board without PSRAM. Reboots to apply; 2 offers it in-game as well, see menu.cpp
    MOPT_DATE_TIME,       // Set the real-time clock (FRENS_RTC boards with the chip fitted). Rom browser only, see menu.cpp
    MOPT_TEAR_FREE,       // LCD (FRENS_LCD) only: tear-free display for apps that present their frames (display_sync.h). Listed under Screen Mode, see menu.cpp
    MOPT_REBOOT,          // Restart the board. The last option, always shown but not beside MOPT_REBOOT_TO_LOADER, see menu.cpp; -1 hides it
    MOPT_BOX_ART,         // Graphical menu: box art beside the list or the list alone. The rom browser offers it itself; 1 for a carousel
    MOPT_MENU_TUNE,       // Graphical menu: the tune with the splash screen, see menu.cpp
    MOPT_MENU_CLICKS,     // Graphical menu: a click when a button is pressed, see menu.cpp
    MOPT_SYSTEM_INFO,     // Graphical menu: version and memory. Always shown, before Date & time, see menu.cpp; -1 hides it
#if LCD_ST7789
    MOPT_LCD_INVERT,      // ST7789 LCD only: invert the colors (/lcd.txt). Always shown, under Screen Mode, see menu.cpp.
                          // Only in these builds, so MOPT_COUNT and the tables sized by it stay as they are elsewhere.
#endif
    MOPT_COUNT
};
// Short description (max 40 chars) for each option. Use designated initializers
// so descriptions stay bound to their enum tag — reordering or inserting new
// MOPT_* values cannot silently shift the descriptions out of alignment.
const char* const g_settings_descriptions[MOPT_COUNT] = {
    [MOPT_EXIT_GAME]                = "Exit game and return to main menu",
    [MOPT_RESET_GAME]                = "Reset the currently running game",
    [MOPT_REBOOT_TO_LOADER]          = "Returns to boot loader",
    [MOPT_SAVE_RESTORE_STATE]        = "Save or load emulator state",
    [MOPT_SCREENMODE]                = "Screen scaling & scanline mode",
    [MOPT_SCANLINES]                 = "Toggle scanlines effect",
    [MOPT_SCANLINE_TYPE]             = "Scanline type (CRT/LCD style)",
    [MOPT_FPS_OVERLAY]               = "Show FPS (frame rate)",
    [MOPT_AUDIO_ENABLE]              = "Toggle game audio",
    [MOPT_FRAMESKIP]                 = "Skip frames for speed",
    [MOPT_DISPLAY_MODE]              = "HDMI or DVI",
    [MOPT_EXTERNAL_AUDIO]            = "Play audio over audio line out jack",
    [MOPT_FONT_COLOR]                = "Menu text color (0-63)",
    [MOPT_FONT_BACK_COLOR]           = "Menu background color (0-63)",
    [MOPT_FRUITJAM_VUMETER]          = "RGB LEDs show audio level (VU)",
    [MOPT_VOLUME_CONTROL]            = "Speaker and audio jack volume (dB)",
    [MOPT_DMG_PALETTE]               = "Color Palette for mono / DMG games",
    [MOPT_BORDER_MODE]               = "Select border artwork",
    [MOPT_RAPID_FIRE_ON_A]           = "Enable rapid fire for this button",
    [MOPT_RAPID_FIRE_ON_B]           = "Enable rapid fire for this button",
    [MOPT_AUTO_INSERT_FDS_DISK_A]    = "Insert disk at boot or stay in BIOS",
    [MOPT_AUTO_SWAP_FDS_DISK]        = "Auto swap disk side when game asks",
    [MOPT_FDS_DISK_SWAP]             = "Eject / insert FDS disk side",
    [MOPT_OVERCLOCK]                 = "Run CPU at high clock (reboots to apply)",
    [MOPT_FM_AUDIO]                  = "YM2413 FM sound (SMS, RP2350 only)",
    [MOPT_ENTER_BOOTSEL_MODE]        = "Reboot to BOOTSEL mode for flashing",
    [MOPT_CONTROLLER_TEST]           = "Test buttons on connected controllers",
    [MOPT_RECENT_GAMES]              = "Restart a recently played game",
    [MOPT_USB_DRIVE_MODE]            = "Show SD card on your PC over USB",
    [MOPT_CASSETTE]                  = "Cassette tape: play, record, rewind",
    [MOPT_DISK]                      = "Mount a disk image into DSK1, DSK2 or DSK3",
    [MOPT_SERIAL_KEYBOARD]           = "Type text sent over the serial console",
    [MOPT_SPRITE_LIMIT]              = "Off: less flicker, rare glitches",
    [MOPT_MENU_OVERSCAN]             = "Blank menu edges for TV overscan",
    [MOPT_GENESIS_PAD]               = "3 or 6 button pad (Auto: game decides)",
    [MOPT_NES_PALETTE]               = "Colors used to draw the game",
    [MOPT_BUTTON_LAYOUT]             = "SNES: Y and B are NES B and A in game",
    [MOPT_TATE_MODE]                 = "Picture for a monitor turned on its side",
    [MOPT_DISABLE_PSRAM]             = "Test: run without PSRAM (reboots)",
    [MOPT_DATE_TIME]                 = "Set the date and time of the clock",
    [MOPT_TEAR_FREE]                 = "On: no tearing, but games can run slower",
    [MOPT_REBOOT]                    = "Restart the board",
    [MOPT_BOX_ART]                   = "Off: only the names, over the full width",
    [MOPT_MENU_TUNE]                 = "Plays with the splash screen",
    [MOPT_MENU_CLICKS]               = "A click when a button is pressed",
    [MOPT_SYSTEM_INFO]               = "Version, SD card, flash and PSRAM",
#if LCD_ST7789
    [MOPT_LCD_INVERT]                = "On when the colors look like a negative",
#endif
};

extern const int8_t *g_settings_visibility; // Visibility configuration for options menu


// Available screen modes for selection in settings menu
extern const uint8_t *g_available_screen_modes;
