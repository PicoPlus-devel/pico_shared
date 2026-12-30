#ifndef ROMSELECT
#define ROMSELECT
#include <stdint.h>
#include <stddef.h>
#define SWVERSION "VX.X"

#if PICO_RP2350
#if __riscv
#define PICOHWNAME_ "rp2350-riscv"
#else
#define PICOHWNAME_ "rp2350-arm"
#endif
#else
#define PICOHWNAME_ "rp2040"
#endif

// The menu draws an 8x8 font on the 320x240 screen: a grid of 40 x 30 characters.
// Use these to size buffers.
#define MAX_SCREEN_COLS 40
#define MAX_SCREEN_ROWS 30
// The part of that grid the menu lays out on. It is smaller when the "Overscan in menu"
// setting leaves the edge rows (and columns) blank for TVs that cut them off; the
// renderer puts it in the middle of the screen and paints the edges.
extern int8_t menuScreenCols;
extern int8_t menuScreenRows;
#define SCREEN_COLS (menuScreenCols)
#define SCREEN_ROWS (menuScreenRows)

#define STARTROW 3
#define ENDROW (SCREEN_ROWS - 5)
#define PAGESIZE (ENDROW - STARTROW + 1)

#define VISIBLEPATHSIZE (SCREEN_COLS - 3)   
struct charCell
{
    uint8_t fgcolor;
    uint8_t bgcolor;
    char charvalue;
};
// Maximum number of save state slots
#define MAXSAVESTATESLOTS 6
#define SAVESTATEDIR "/SAVESTATES"
#define SLOTFORMAT SAVESTATEDIR "/%s/%08X/slot%d.sta"
#define QUICKSAVEFILEFORMAT SAVESTATEDIR "/%s/%08X/slot%d.sta"
#define AUTOSAVEFILEISCONFIGUREDFORMAT SAVESTATEDIR "/%s/%08X/AUTO.cfg"
#define AUTOSAVEFILEFORMAT SAVESTATEDIR "/%s/%08X/auto.sta"
enum SaveStateTypes { NONE, SAVE, LOAD, SAVE_AND_EXIT, LOAD_AND_START };
extern charCell *screenBuffer;
#define screenbufferSize  (sizeof(charCell) * MAX_SCREEN_COLS * MAX_SCREEN_ROWS)
// 0 = full screen, 1 = leave the top and bottom row blank, 2 = also the first and last column.
// Takes effect on the next ClearScreen() and redraw.
void menuApplyOverscan(int mode);
void menu(const char *title, char *errorMessage, bool isFatalError, bool showSplash, const char *allowedExtensions, char *rompath);
void ClearScreen(int color);
void putText(int x, int y, const char *text, int fgcolor, int bgcolor, bool wraplines = false, int offset = 0);
void splash();  // is emulator specific
// The splash screen, for an application that does not call menu(): the video and the sound run
// already. Returns when it is over or a button is pressed; its page stays on the screen.
void showSplashScreen();
#if FRENS_GFX_MENU
// The button clicks, for a list of the application's own: once per frame, with what was pressed in
// it. Nothing else may give sound to the output meanwhile.
void menuClicks(bool direction, bool button);
#endif
int showSettingsMenu(bool calledFromGame = false);

// Optional FDS disk-swap hooks. The NES emulator wires these up to its
// FDS implementation at startup; other emulators leave it null and the
// menu hides the option via g_settings_visibility[MOPT_FDS_DISK_SWAP].
//
// The same entry serves any removable medium: the Genesis emulator uses it
// to change the disc of a multi-disc Sega CD game. The two trailing fields
// are optional; an emulator that leaves them out (as the NES one does, with
// its four-member initializer) gets the FDS wording.
struct MenuFdsHooks
{
    int  (*get_swap_value)();          // 0..NumSides-1 for "Side N", NumSides for "Ejected"
    int  (*get_num_sides)();           // total disk sides
    void (*request_swap)(int newSide); // schedule eject + insert with newSide
    void (*request_eject)();           // hold disk ejected
    const char *label;                 // row label, nullptr: "Select disk"
    void (*choice_name)(int choice, char *buf, int size); // nullptr: "Side A", "Side B", ...
};
void menuSetFdsHooks(const MenuFdsHooks *hooks);

// Optional cassette-deck hooks, same idea as MenuFdsHooks above. The TI-99/4A emulator
// wires these to its CS1/CS2 implementation; other emulators leave it null and the menu
// hides the option via g_settings_visibility[MOPT_CASSETTE].
//
// A tape carries no name of its own - SAVE CS1 supplies only the device - so recording
// asks for a label, which is what default_name / name_exists are for.
struct MenuCassetteHooks
{
    int  (*get_num_tapes)();                    // tapes found in the tape folder
    const char *(*get_tape_name)(int index);    // display name for 0..num-1
    int  (*get_selected)();                     // loaded tape, or -1 for none
    int  (*get_mode)();                         // 0 empty, 1 play, 2 record WAV, 3 record CAS
    void (*default_name)(char *buf, size_t n);  // pre-fills the label field
    int  (*name_exists)(const char *name, int mode);   // drives the overwrite confirm
    int  (*commit)(int index, int mode, const char *name);  // name only for record modes
    void (*rewind)();
    void (*refresh)();                          // rescan the tape folder

    // Optional, for machines other than the TI (null: the TI's wording). Appended, so a
    // nine-member initializer leaves them out.
    const char *record_label;                   // one record entry, mode 3 (the machine's own
                                                // format): "Record (TAP)"; null: WAV and CAS
    const char *folder;                         // where the tapes are, for "No tapes found in"
};
void menuSetCassetteHooks(const MenuCassetteHooks *hooks);

// Longest tape label the menu will show or let you type, plus the terminator.
#define TAPE_LABEL_MAX 25

// Optional disk-drive hooks, same contract as the two above: null unless an emulator
// registers them, and the menu shows the option as "N/A" in that case. Written for the
// TI-99/4A's DSK1-3, where a drive holds one sector image at a time and swapping one in
// mid-session is normal. Images are addressed by their index in the list get_image_name()
// walks, so the menu never has to know where they live on the card.
struct MenuDiskHooks
{
    int  (*get_num_drives)();                   // drives offered, DSK1..DSKn
    int  (*get_num_images)();                   // images found in the disk folder
    const char *(*get_image_name)(int index);   // display name for 0..num-1
    const char *(*get_mounted_name)(int drive); // image in that drive, or NULL when empty
    int  (*mount)(int drive, int index);        // index -1 unmounts; 0 on success
    void (*refresh)();                          // rescan the disk folder

    // Making a blank disk. A new image has no name of its own, so the menu asks for one -
    // the same problem, and the same answer, as labelling a tape before recording.
    void (*default_name)(char *buf, size_t n);  // pre-fills the name field
    int  (*name_exists)(const char *name);      // drives the overwrite confirm
    int  (*create)(const char *name);           // formats it, rescans, returns its index or -1

    // Optional, for machines other than the TI (null / 0: the TI's wording). Appended,
    // so a nine-member initializer leaves them out.
    const char *(*drive_label)(int drive);      // row label and list title: "Drive 8"; null: "DSK1".."DSKn"
    const char *folder;                         // where the images are, for "No disk images found in"
    int name_max;                               // longest name create() takes; 0: DISK_LABEL_MAX - 1
};
void menuSetDiskHooks(const MenuDiskHooks *hooks);

// A TI volume name is ten characters, and the image is named to match, so the field is
// capped there rather than at the length of a filename.
#define DISK_LABEL_MAX 11

// Optional list of color palettes, offered as the Palette option (MOPT_NES_PALETTE).
// Null unless an emulator registers one; the option is then hidden. The menu only
// stores the chosen index in settings.flags.nesPalette - applying it is up to the
// emulator. Descriptions are drawn word-wrapped in 4 rows of at most 38 columns.
struct MenuPaletteList
{
    int count;                       // entries, at most 16 (settings.flags.nesPalette is 4 bits)
    const char *const *names;        // shown as the option value
    const char *const *descriptions; // shown below the options while it is highlighted
};
void menuSetPaletteList(const MenuPaletteList *list);

// Optional: extensions of the files an emulator reads from the SD card itself, such as
// disk and tape images, separated by spaces (".d64 .tap"). The menu starts such a file
// without loading it into flash or PSRAM first - and on a board without PSRAM without
// the reboot that would program it into flash. Null (the default): every file is loaded.
void menuSetStreamedExtensions(const char *extensions);

// Optional settings of the emulator's own (the C64's fast disk load and joystick port,
// say), listed in the settings menu after the shared ones, before Controller Test. Null
// unless an emulator registers them. As with the shared settings the menu edits a copy:
// set() is called for every option on SAVE only (graphical menu: when the settings are closed
// with something changed), CANCEL or UNDO discards the changes and DEFAULT
// selects default_choice. Keeping them is up to the emulator (a file of its own), so
// struct settings - and every emulator's saved settings file - stay as they are.
struct MenuEmulatorOption
{
    const char *label;               // row label
    const char *description;         // help line, at most 40 characters
    int count;                       // choices 0..count-1
    const char *const *choice_names; // shown as the value; nullptr: OFF / ON (count 2)
    int default_choice;              // what DEFAULT selects
    int (*get)(void);                // the choice in effect
    void (*set)(int choice);         // the choice to keep
};
#define MENU_MAX_EMULATOR_OPTIONS 12 // RoboCop 2 has 12 DIP switches
// The graphical menu lists them under "Emulator specific". An arcade port defines
// FRENS_DIP_SWITCHES in its CMakeLists.txt: 1 when they are DIP switches and a change
// restarts the game, 2 when other options are among them. Its panel is a little wider.
#ifndef FRENS_DIP_SWITCHES
#define FRENS_DIP_SWITCHES 0
#endif
// restartRows: bit k is set when a change of row k restarts the game. The graphical menu asks
// first, as its settings are kept without SAVE.
void menuSetEmulatorOptions(const MenuEmulatorOption *options, int count,
                            uint32_t restartRows = FRENS_DIP_SWITCHES == 1 ? ~0u : 0);

// Put a tape in the deck because the console just asked for one. Called from the
// emulator's frame loop, not from the menu: SAVE CS1 / OLD CS1 name no file, so the
// choice can only be made at the moment the DSR starts reading or writing. Pass 1 to
// record (prompts for a label) or 0 to play (offers the tapes on the card). Allocates
// and frees screenBuffer itself, like showSettingsMenu(true).
bool menuCassettePrompt(int wantRecord);

// Prompts usable from a running game, after menu() has returned. Both allocate
// their own screen buffer. menuConfirmPrompt returns true for Yes (A), false
// for No (B). menuNoticeScreen renders and returns with the text still on
// screen, for a caller that then draws a progress bar over it.
bool menuConfirmPrompt(const char *line1, const char *line2, const char *line3);
void menuNoticeScreen(const char *line1, const char *line2,
                      const char *line3, const char *line4);

// Modal single-line text entry, driven from the USB keyboard. `buf` is pre-filled with a
// default and edited in place; returns true if the user confirmed with ENTER, false if
// they cancelled with ESC. Requires a keyboard: callers should check
// io::getCurrentKeyboardState().connected first and fall back to the default if absent.
bool showTextEntry(const char *prompt, char *buf, size_t bufsize);

void menuPumpBlankFrames(int count);
bool showSaveStateMenu(int (*savestatefunc)(const char *path), int (*loadstatefunc)(const char *path), const char *extraMessage, SaveStateTypes quickSave);
// The names that player 1's controller has for A (label 1) and B (label 2), one letter each: O and
// X on a DualShock. For the captions; read them again while a screen stands, as a controller may
// be connected or changed.
void getButtonLabels(char *buttonLabel1, char *buttonLabel2);
#if FRENS_GFX_MENU
const char *getSelectLabel(); // the same for SELECT: "SELECT", "MODE" or "C"
#endif
void getQuickSavePath(char *path, size_t pathsize);
void getSaveStatePath(char *path, size_t pathsize, int slot);
void getAutoSaveStatePath(char *path, size_t pathsize);
bool isAutoSaveStateConfigured();
#endif