
#ifndef FRENSHELPERS
#define FRENSHELPERS
#include "frens_display.h" // HSTX, FRENS_LCD, FRENS_HDMI
#define FRAMEBUFFERISPOSSIBLE ( !HSTX && PICO_RP2350 )
#include <string>
#include <algorithm>
#include <memory>
#include <pico/mutex.h>
#include "hardware/vreg.h"
#include "hardware/pll.h"
#include "ff.h"
#include "ffwrappers.h"
#include "tf_card.h"
#include "crc32.h"
#include "FlashParams.h"
#if FRENS_VIDEO_PICODVI
#include "dvi/dvi.h"
#include "dvi_configs.h"
#include "util/exclusive_proc.h"
#elif FRENS_LCD_LINES
#include "lcd_lines.h" // drivers/pico_lcd: the RP2040 LCD back-end
#else
#include "hstx.h"
// #include "mcp4822.h"     // SPI Audio using MCP4822 DAC. Works but not used
#endif

#include "external_audio.h"
#include "pwm_audio.h"

// The Volume setting (settings.volumeLevel, MOPT_VOLUME_CONTROL): on boards with a TLV320 DAC
// (Fruit Jam, Feather TLV320) its digital gain, on boards with PWM audio the gain of that
// output. PWM gets its samples through the HSTX/LCD audio path only, so not on PicoDVI builds.
#define FRENS_VOLUME_CONTROL ((USE_I2S_AUDIO == PICO_AUDIO_I2S_DRIVER_TLV320) || (PWM_AUDIO_IS_ENABLED && (HSTX || FRENS_LCD_LINES)))
#define FRENS_VOLUME_MIN -63     // dB; the PWM output is silent here
#define FRENS_VOLUME_MAX 23      // dB
#define FRENS_VOLUME_DEFAULT 16  // dB; for PWM the output's original level

#ifndef PSRAM_CS_PIN
#define PSRAM_CS_PIN 0 // 0 is no PSRAM
#endif
#include "frens_pixel.h"
#define FILEXTFORSEARCH FRENS_ASSET_EXT // ".444" (PicoDVI) or ".555" (HDMI, LCD)
#ifndef WIIPAD_DELAYED_START
#define WIIPAD_DELAYED_START 0
#endif
enum class ScreenMode
    {
        SCANLINE_8_7,
        NOSCANLINE_8_7,
        SCANLINE_1_1,
        NOSCANLINE_1_1,
        MAX,
    };

enum class ScanlineType : uint8_t
    {
        SIMPLE = 0,
        LCD = 1,
        MAX
    };

#define CBLACK 15
#define CWHITE 48
#define CRED 21
#define CGREEN 0x2A
#define CBLUE 2
#define CLIGHTBLUE 0x11
#define DEFAULT_FGCOLOR CBLACK // 60
#define DEFAULT_BGCOLOR CWHITE

#define ERRORMESSAGESIZE 40
#define GAMESAVEDIR "/SAVES"

#define ROMINFOFILE "/currentloadedrom.txt"
#define SCREENWIDTH 320
#define SCREENHEIGHT 240

#ifndef RETROJAM
#define RETROJAM 0
#endif
#ifndef SGX
#define SGX 0
#endif
#ifndef F_MALLOC_DEBUG
#define F_MALLOC_DEBUG 0
#endif
#ifndef ENABLEDVI
#define ENABLEDVI 0 
#endif
#ifndef BOOTLOADER_BUILD
#define BOOTLOADER_BUILD 0
#endif
#include "attract.h"
// FRENS_ATTRACT_DIRS("/roms/NES"); at file scope in an application's main.cpp
// lets pico-bootLoader's attract mode pick the application, as long as one of
// the '|'-separated paths exists on the card (see attract.h). It expands to
// nothing outside bootloader builds.
// FRENS_ATTRACT_DIRS_PSRAM(...) does the same for an application that cannot
// run without PSRAM: the loader leaves it out on a board that has none.
#if FRENS_ATTRACT_APP
#include "pico/binary_info.h"
#define FRENS_ATTRACT_DIRS(paths) bi_decl(bi_program_feature(FRENS_ATTRACT_FEATURE_PREFIX paths))
#define FRENS_ATTRACT_DIRS_PSRAM(paths) bi_decl(bi_program_feature(FRENS_ATTRACT_FEATURE_PREFIX "@psram|" paths))
#else
#define FRENS_ATTRACT_DIRS(paths)
#define FRENS_ATTRACT_DIRS_PSRAM(paths)
#endif
// Testing aid, off by default. On boards without PSRAM the menu normally
// reboots to start a game, even when the rom is already programmed into flash.
// With this set to 1 the menu returns to the emulator directly in that case,
// which makes the crash-fix-retry cycle on a misbehaving game far quicker.
// It is not the default because the reboot is deliberate: it avoids sound
// problems and Wii-pad lockups (see the comment at the end of menu()).
#ifndef START_FLASHED_ROM_WITHOUT_REBOOT
#define START_FLASHED_ROM_WITHOUT_REBOOT 0
#endif
extern uintptr_t ROM_FILE_ADDR ; //0x10090000
extern int maxRomSize;
// On a PSRAM board the rom browser lists only files that fit in free PSRAM,
// because that is what the menu preloads. An emulator that can run a larger
// rom another way -- pico-genesisPlus runs it from flash -- sets this after
// initAll() to the largest size it can take; the browser then lists files up
// to that size too, and the preload leaves them alone (ROM_FILE_ADDR == 0).
// 0, the default, keeps the listing as it was.
extern int maxOversizeRomSize;
extern char ErrorMessage[];
extern bool scaleMode8_7_;
#if FRENS_VIDEO_PICODVI
extern std::unique_ptr<dvi::DVI> dvi_;
#endif
extern char __flash_binary_start;  // defined in linker script
extern char __flash_binary_end; 
extern int abSwapped;      // defined in hid_app.cpp

struct side_bezel; // drivers/pico_hdmi/side_bezel.h
namespace Frens
{
#if !HSTX && FRAMEBUFFERISPOSSIBLE
    // extern uint8_t *framebuffer1;  // [320 * 240];
    // extern uint8_t *framebuffer2;  // [320 * 240];
    // extern uint8_t *framebufferCore0;
    // extern volatile bool framebuffer1_ready;
    // extern volatile bool framebuffer2_ready;
    // extern volatile bool use_framebuffer1; // Toggle flag
    // extern volatile bool framebuffer1_rendering;
    // extern volatile bool framebuffer2_rendering;
    // // Mutex for synchronization
    // extern mutex_t framebuffer_mutex;
    extern WORD framebuffer[];
#endif  
    bool endsWith(std::string const &str, std::string const &suffix);
    std::string str_tolower(std::string s);

    bool cstr_endswith(const char *string, const char *width);
    char **cstr_split(const char *str, const char *delimiters, int *count);
    void stripextensionfromfilename(char *filename);
    void getextensionfromfilename(const char *filename, char *extension, size_t extSize);
    char *GetfileNameFromFullPath(char *fullPath);
    bool initSDCard();
    // Release / re-acquire the FatFs volume around USB drive mode, which hands
    // the raw card to a PC and so must not leave a cached FAT sector behind.
    // The SPI setup done by initSDCard() stays valid across the pair.
    void unmountSDCard();
    bool remountSDCard();
    // USB drive mode needs a 48 MHz USB clock, but at some CPU clocks HSTX
    // builds repurpose PLL_USB as the 126 MHz TMDS source while USB still
    // depends on it (see setClocksAndStartStdio()). Acquire borrows it back
    // (moving HSTX onto clk_sys) and returns false if the live clk_sys cannot
    // source HSTX; release puts both back. No-ops when USB kept its 48 MHz.
    bool usbDeviceClockAcquire();
    void usbDeviceClockRelease();
    // True when setClocksAndStartStdio() gave PLL_USB to HSTX at a CPU clock
    // from which USB cannot be divided. The built-in USB port then has no
    // 48 MHz clock, so its host stack is never started.
    bool isBuiltinUsbDisabled();
    bool applyScreenMode(ScreenMode screenMode_);
    bool screenMode(int incr);
#if FRENS_LCD
    // True when the app offers 8:7 screen modes: the LCD then offers its own views
    // (settings.lcd.view) in their place.
    bool lcdViewsOffered();
#endif
#if LCD_ST7789
    // Invert Colors (lcd_video_set_invert): one setting per handheld, shared by the loader and
    // every app, in /lcd.txt as "INVERT=0" or "INVERT=1". No file or key: the build default
    // (LCD_INVERT_COLORS). initAll() loads it before the screen starts.
    void loadLcdSettings();
    bool saveLcdSettings();
#endif
    // Flashes the rom named in ROMINFOFILE into the xip flash region, unless
    // the image already there is that same rom (see recentgames.h). Only called
    // on boards without PSRAM. The declaration used to be missing swapbytes,
    // which would not have linked.
    void flashrom(char *selectedRom, bool swapbytes);
    // True when the image already programmed into flash is exactly this rom:
    // checks the record written by the last flash (emulator, load address, byte
    // swap, path, and the file's size and timestamp on the card), then verifies
    // with a crc32 over the memory mapped image itself. On success the rom's
    // crc is restored into the value getCrcOfLoadedRom() reports, so save state
    // and artwork paths resolve as they would after a real flash, and sizeOut
    // (when given) receives the rom size. Always false when PSRAM is enabled.
    bool isRomAlreadyInFlash(const char *fullPath, bool swapbytes, uint32_t *sizeOut = nullptr);
    void __not_in_flash_func(core1_main)();
    // Opt-in line-stream mode for core1 (RP2040 DVI, no framebuffer). When a
    // fill callback is registered, core1 continuously reads a source one line
    // at a time via the callback (filling dst with RGB565) and streams it to
    // the DMA, instead of consuming the validLineQueue. Pass nullptr to return
    // to the default queue model. lineStreamActive() reports whether core1 is
    // currently running the callback loop — used to safely tear down the source
    // buffer before freeing it.
    typedef void (*LineStreamFillFn)(int line, uint16_t *dst);
    void setLineStreamFill(LineStreamFillFn fn);
    bool lineStreamActive();
    // From one line stream to the next without a frame in between: returns when core1 has shown
    // the last line of the one before, whose memory can then be freed.
    LineStreamFillFn getLineStreamFill();
    void replaceLineStreamFill(LineStreamFillFn fn);
    // Stop DVI output and leave core1 idling, so core0 can block for as long as
    // it likes without the picture collapsing. Used by USB drive mode on
    // line-buffer DVI builds. One-way: the caller reboots afterwards. Defined
    // only on !HSTX builds, which are the only ones that run core1_main().
    void parkDisplayCore1();
    int initLed();
    void initVintageControllers(uint32_t CPUFreqKHz);
    void initDVandAudio(int marginTop, int marginBottom);
    void initDVandAudio(int marginTop, int marginBottom, size_t audioBufferSize);
    bool initAll(char *selectedRom, uint32_t CPUFreqKHz, int marginTop, int marginBottom, size_t audiobufferSize = 256, bool swapbytes = false, bool useFrameBuffer = false);
    // Optional task initAll() runs once when the SD card is mounted and the
    // settings are loaded, before the display, audio and USB start: the place to
    // write flash without the display running (the same point where a rom is
    // flashed on boards without PSRAM). Set it before initAll(); nullptr clears it.
    // picoGalagino copies its ROM sets to flash here.
    void setPreVideoInitTask(void (*task)(void));
    void blinkLed(bool on);
    void resetWifi();
    void printbin16(int16_t v);
    uint64_t time_us();
    uint32_t time_ms();
    bool isFrameBufferUsed();
#if HSTX_CUSTOM_FRAME_SIZE
    // Framebuffer layout on both video back-ends (HSTX and the PicoDVI
    // framebuffer). Only built with HSTX_CUSTOM_FRAME_SIZE=1 in the app's CMake.
    // The contract of hstx_setFrameSize(): 320x240 is the default and shows as
    // always; any other size is pixel-doubled and centred, and its rows are
    // scaled to the 480 lines. HSTX blends a line that straddles two rows;
    // PicoDVI shows the nearer row, so a row is on one or two lines, and needs
    // the width to be a multiple of 4. PicoDVI scanlines blank every odd line,
    // which would hide rows, so an app should not offer them with a custom size.
    // HSTX also takes widths above 320 when the app sets HSTX_MAX_FRAME_WIDTH
    // (see hstx_setFrameSize in drivers/pico_hdmi/hstx.h): stretched 3:5.
    // Returns false, and leaves the layout as it was, if the size does not fit.
    bool setFrameSize(int width, int height);
    // A row of the framebuffer, at the stride of the current layout.
    uint16_t *getFrameBufferLine(int row);
#endif
    void getFsInfo(char *fstype, size_t fstypeSize);
#if !HSTX && 0
    
    void markFrameReadyForReendering(bool waitForFrameReady = false);
    typedef void (*ProcessScanLineFunction)(int line, uint8_t *framebuffer, uint16_t *dvibuffer);
    void SetFrameBufferProcessScanLineFunction(ProcessScanLineFunction processScanLineFunction);
#endif
    bool isPsramEnabled();
    // True when the settings menu's "Disable PSRAM" is set (FLASHPARAM_OPT_DISABLE_PSRAM):
    // isPsramEnabled() is then false on a board with PSRAM too.
    bool isPsramDisabledBySetting();
    void *flashromtoPsram(char *selectdRom, bool swapbytes, uint32_t &crc, int crcOffset);
    // Waits for the next frame. HSTX and LCD: 59.83 frames per second, the PC Engine's speed, on a
    // 60 Hz display: one frame in about 344 lasts two pictures. An application that sends 735
    // samples a frame has none for the second one, a gap of 15 ms every 5.7 seconds. So with
    // everyVsync = true: exactly one frame per picture. No difference with PicoDVI.
    void PaceFrames60fps(bool init, bool usePicoDVIvsyncWait = false, bool everyVsync = false);
    // For an application that paces with everyVsync and makes n samples a frame: how many to send
    // for this one, up to 8 more or less, so that the output neither runs dry nor overflows. Send
    // sample i * n / count for i = 0 .. count - 1. Call it, and send, right after
    // PaceFrames60fps(): the level it goes by is that of this moment in the frame. toDac: the
    // samples go to the DAC (EXT_AUDIO_ENQUEUE_SAMPLE), not to hstx_push_audio_sample(). Returns n
    // with PicoDVI, on the RP2040, and where only the PWM output plays, which has its own reserve.
#if HSTX
    int soundFrameSamples(int n, bool toDac);
#else
    inline int soundFrameSamples(int n, bool) { return n; }
#endif
    // Optional task run repeatedly while PaceFrames60fps is waiting out slack
    // before the next frame (framebuffer DVI path only). Lets the otherwise
    // idle wait do useful work — e.g. prefetch CD audio sectors from SD — so it
    // overlaps the wait instead of adding to frame time. Pass nullptr to clear.
    void setVSyncWaitTask(void (*task)(void));
    // Audio-clock pacing (framebuffer DVI path). The query returns the active
    // audio output buffer's fill in permille (0..1000); PaceFrames waits until
    // it drains below ~half, locking the frame rate to audio consumption. This
    // is output-agnostic — the caller's query picks HDMI ring vs I2S ring.
    // Pass nullptr to fall back to plain timer pacing.
    void setAudioPaceQuery(int (*query)(void));
    void toggleScanLines();
    void restoreScanlines();
    void *f_malloc(size_t size);
    void f_free(void *pMem);
    bool fitsInMemory(size_t size); // f_malloc() panics without room: ask this first
    void *f_realloc(void *pMem, const size_t newSize);
    uint GetAvailableMemory();
#if FRENS_GFX_MENU
    // Sizes in KB, for the System info screen
    struct StorageInfo
    {
        uint32_t cardSize, cardFree;   // size 0: the card cannot be read
        uint32_t flashSize, flashFree; // free: the room for a game, also when one is stored there
        uint32_t psramSize, psramFree; // size 0: none, or switched off
        uint32_t sramSize, sramFree;   // free: what malloc() can still give
    };
    void getStorageInfo(StorageInfo &info);
#endif
    void dumpHeapStats(const char *tag);
    // Claims all heap RAM once so malloc never needs sbrk again (see FrensHelpers.cpp).
    // initAll() does it on every board, so an emulator does not need to call it.
    void claimHeap();
    int GetUnUsedDMAChan(int startChannel);
    char *get_tag_text(const char *xml, const char *tag, char *buffer, size_t bufsize);
    void waitForVSync();
    bool romIsByteSwapped();
    const char* ms_to_d_hhmmss(uint64_t ms, char* buf, size_t bufSize);
    void setClocksAndStartStdio(uint32_t cpuFreqKHz, vreg_voltage voltage);
    uint32_t storage_get_flash_jedec_id();
    const char *storage_get_flash_manufacturer_name(uint8_t manufacturerId);
    uint32_t getFlashClockHz();
    // Use instead of flash_range_erase()/flash_range_program(): these keep the
    // flash timing chosen at startup, which the SDK versions reset by re-running
    // boot2. They disable interrupts around the operation themselves.
    void flashEraseSafe(uint32_t flashOffset, size_t count);
    void flashProgramSafe(uint32_t flashOffset, const uint8_t *data, size_t count);
#if FRENS_GFX_MENU
    // How long the video has been running. A monitor shows nothing for the first seconds.
    uint64_t videoRunningUs();
#endif
    // A progress screen for a write into flash before the game starts: the rom
    // in flashrom(), an arcade port's ROM set in its flash cache. HSTX and the
    // RP2040 LCD only: their scan-out (HSTX) or line engine (LCD) runs from
    // SRAM and the picture stays through every erase and program. Elsewhere
    // these do nothing.
    // Begin starts the video when initAll() has not done that yet, clears the
    // screen and shows title, name, "Do not power off." and the bar at 0%.
    // Update takes the bytes written so far and the total. End shows 100% and
    // "Done" when ok, until at least 4.5 s after Begin started the video (a
    // monitor needs that long to show the new signal), then clears the screen,
    // so nothing is left around the game picture. compact: rows 97 to 189 only,
    // for flashstore.cpp, whose copy uses the others (the graphical menu's box;
    // the text screen always fits).
    // Call them between flashEraseSafe()/flashProgramSafe() calls, never from
    // inside one.
#if HSTX || FRENS_LCD_LINES
    void flashProgressBegin(const char *title, const char *name, bool compact = false);
    void flashProgressUpdate(uint32_t done, uint32_t total);
    void flashProgressEnd(bool ok);
#else
    inline void flashProgressBegin(const char *, const char *, bool = false) {}
    inline void flashProgressUpdate(uint32_t, uint32_t) {}
    inline void flashProgressEnd(bool) {}
#endif
    //extern volatile ProcessScanLineFunction processScanLineFunction;
    void loadOverLay(const char *filename, const char *overlay, const struct side_bezel *sideBezel = nullptr);
    void clearOverLay();
    FRESULT pick_random_file_fullpath(const char *path, char *chosen, size_t bufsize);
    uint32_t getCrcOfLoadedRom();
    bool fileExists(const char *filename);
    float read_onboard_temperature(const char unit);

     void pollHeadPhoneJack();
     bool isHeadPhoneJackConnected();
     // Sets the volume of the DAC and of the PWM output, whichever the board has
     // (FRENS_VOLUME_CONTROL). level is clamped to FRENS_VOLUME_MIN..FRENS_VOLUME_MAX.
     void setVolume(int level);

    // pico_emuLoader bootloader<->emulator handshake (see FrensHelpers.cpp).
    // Built on watchdog scratch registers, which survive watchdog_reboot but
    // are cleared by cold reset -- so the "launched from bootloader" semantic
    // resets correctly on power-cycle or after a BOOTSEL flash.
    //
    // Emulator side:
    //   isLaunchedFromBootloader() -- true if this image was started by the
    //       resident bootloader (rather than flashed standalone via BOOTSEL).
    //   rebootToBootloader() -- ask the bootloader to skip its resume path
    //       on the next boot (so it shows the picker) and watchdog-reboot.
    //       Does not return on success.
    // Bootloader side:
    //   markLaunchedFromBootloader() -- call right before app_launch_run() so
    //       the launched image sees isLaunchedFromBootloader() == true.
    //   consumeReturnToBootloaderRequest() -- in the resume path: returns
    //       true and clears the request if the emulator asked to return to
    //       the picker; the bootloader should then skip its resume jump.
    bool isLaunchedFromBootloader();
    void rebootToBootloader();
    // Restarts the board as after power on: the splash screen and the menu, under pico-bootLoader its picker.
    void reboot();
    void markLaunchedFromBootloader();
    bool consumeReturnToBootloaderRequest();

#if FRENS_ATTRACT_APP
    // pico-bootLoader attract mode, application side (see attract.h). Bootloader
    // builds only. pollHeadPhoneJack(), which every application calls once a
    // frame, ends attract mode at the first input and hands back to the loader
    // when the game time is over; menu() starts a random game instead of
    // showing the rom browser.
    //   attractActive()         -- started by the loader's attract mode, and
    //                              nobody has touched a control since.
    //   attractTakeover()       -- a player took over: attract mode off.
    //   attractNext()           -- back to the loader, which picks the next
    //                              application. Does not return.
    //   attractGameStarted() / attractSetGameStarted() -- the game has been
    //                              started; kept across the restart a board
    //                              without PSRAM makes to load a rom.
    //   attractAllowExtensions(".cue .chd") -- lets menu() pick files it leaves
    //                              out by default (disc images, see menu.cpp);
    //                              for an emulator that starts them unattended.
    bool attractActive();
    void attractTakeover();
    [[noreturn]] void attractNext();
    bool attractGameStarted();
    void attractSetGameStarted();
    void attractAllowExtensions(const char *extensions);
    const char *attractAllowedExtensions();
#endif

} // namespace Frens


// The display layer (Frens::Video, Frens::getFrameCount): inline helpers only, see the header.
#include "frens_video.h"
#endif
