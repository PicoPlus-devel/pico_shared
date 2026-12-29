#include <stdio.h>
#include <cstring>
#include <strings.h> // strncasecmp
#include <malloc.h>
#include <unistd.h>
#include <climits>
#include "pico.h"
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/rand.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#if PICO_RP2350
#include "hardware/structs/qmi.h"
#else
#include "hardware/structs/ssi.h"
#endif
#include "util/exclusive_proc.h"
#include "FrensHelpers.h"
#if CFG_TUH_RPI_PIO_USB && PICO_RP2350
#include "bsp/board_api.h"
// No TinyUSB bsp "board.h": the PIO USB D+ pin comes from the board header or
// PIO_DP_PLUS_PIN, the 5V switch from PIO_USB_VBUSEN_PIN (BoardConfigs.cmake).
#include "pio_usb.h"
#include "pio_usb_frame.h"
#endif
#include "tusb.h"
#include "hardware/dma.h"
#include "hardware/adc.h"

#include "nespad.h"
#include "wiipad.h"
#include "i2c_bus_recovery.h"
#include "settings.h"
#include "recentgames.h"
#include "menu_settings.h" // for g_available_screen_modes visibility

#include "PicoPlusPsram.h"
#include "vumeter.h"
#include "gpio_gamepad.h"
#include "pwm_audio.h"
#include "rtc.h"
#if HSTX || FRENS_LCD_LINES
#include "progress_bar.h"
#include "menu_gfx.h"
#endif
#if FRENS_LCD_FB
#include "lcd_video_ext.h"
#endif
#if HSTX && HSTX_ZOOM
#include "side_bezel.h"
#endif

// Pico W devices use a GPIO on the WIFI chip for the LED,
// so when building for Pico W, CYW43_WL_GPIO_LED_PIN will be defined
// NOTE: Building for Pico2 W makes the emulator not work: ioctl timeouts and red flicker
#ifdef CYW43_WL_GPIO_LED_PIN
#include "pico/cyw43_arch.h"
#endif

// Valid values arr:
//  44100
//  48000
#ifndef DVIAUDIOFREQ
#define DVIAUDIOFREQ 44100
#endif
// see setPreVideoInitTask()
static void (*preVideoInitTask)(void) = nullptr;
#if HSTX
// Set once hstx_init() has run: normally by initDVandAudio(), earlier by
// flashProgressBegin() when a write into flash needs the screen first.
static bool hstxStarted = false;
#endif
#if FRENS_LCD_LINES
// The panel and core1's line engine: started by initDVandAudio(), or earlier by
// flashProgressBegin() when a write into flash needs the screen first. initAll()
// records its margins and audio buffer size before that can happen.
static bool lcdLinesStarted = false;
static int lcdMarginTop = 0, lcdMarginBottom = 0;
static size_t lcdAudioSamples = 256;
#endif
#if FRENS_VIDEO_PICODVI
std::unique_ptr<dvi::DVI> dvi_;
util::ExclusiveProc exclProc_;
#endif
#if !HSTX
static volatile bool vsync = false;
static void (*vsyncWaitTask)(void) = nullptr;
// Returns the active audio output buffer's fill level in permille (0..1000).
// When set, PaceFrames locks the frame rate to that buffer draining to ~half,
// i.e. to the audio-consumption clock. nullptr → fall back to timer pacing.
static int (*audioFillQuery)(void) = nullptr;
static bool paceTimerInited = false;
// Opt-in line-stream mode (see FrensHelpers.h). When lineStreamFill_ is set,
// core1 reads each line via the callback into lineStreamScratch_ and streams it
// to the DMA instead of consuming the validLineQueue. lineStreamActive_ lets
// the producer know core1 is in the callback loop before it tears down the
// source buffer. Default null → unchanged queue behaviour (menu, other ports).
// The scratch line is allocated by initDVandAudio() where the text menu needs it
// anyway, and elsewhere on demand by setLineStreamFill(), so projects that never
// use line-streaming pay no SRAM for it.
static volatile Frens::LineStreamFillFn lineStreamFill_ = nullptr;
static volatile bool lineStreamActive_ = false;
static volatile Frens::LineStreamFillFn lineStreamNow_ = nullptr; // the one core1 is using for this frame
// Display park, for USB drive mode on line-buffer DVI builds (RP2040). Core0
// cannot both feed the DVI line queue and block on SD transfers - five line
// buffers give it about 317us of slack and a single 512-byte SD read already
// costs ~205us - so the picture collapses into TMDS error symbols while the
// host reads the card. Parking core1 stops the serialisers instead, which is
// an honest black screen rather than a broken one. There is no unpark: the
// caller reboots when the user is done. Two bools, no buffers.
static volatile bool displayParkRequested_ = false;
static volatile bool displayParked_ = false;
static uint16_t *lineStreamScratch_ = nullptr;
#endif
char ErrorMessage[ERRORMESSAGESIZE];
bool scaleMode8_7_ = true;
uintptr_t ROM_FILE_ADDR = 0;
int maxRomSize = 0;
int maxOversizeRomSize = 0; // see FrensHelpers.h
extern char __StackLimit; // end of the heap region (linker script)

// malloc() as it was before the SDK wrapped it: nullptr without room, no panic
extern "C" void *__real_malloc(size_t size);

namespace Frens
{
    static uint32_t crcOfRom = 0;
#if FRENS_FS_IN_PSRAM
    // The FatFs volume object (~850 B, including its 512 B sector window) is
    // only touched by mounts, opens and cluster-chain walks, none of them hot,
    // so an emulator that is short on SRAM can opt in to keeping it in PSRAM.
    // Allocated on first use; initSDCard() runs after initPsram().
    static FATFS *fsPsram = nullptr;
    static FATFS &sdFs()
    {
        if (!fsPsram)
        {
            fsPsram = (FATFS *)f_malloc(sizeof(FATFS));
            if (!fsPsram)
            {
                panic("Cannot allocate the FatFs volume object\n");
            }
            memset(fsPsram, 0, sizeof(FATFS));
        }
        return *fsPsram;
    }
#else
    static FATFS fs;
    static FATFS &sdFs() { return fs; }
#endif
    static bool fatfsUsesPioSpi = false;
    static DWORD totalSpace = 0;
    static DWORD freeSpace = 0;
    static bool extSpeakerEnabled = false;

    // pico_emuLoader bootloader handshake. Two watchdog scratch registers
    // carry one-direction signals between the resident bootloader and the
    // emulator app it launched. Both survive watchdog_reboot (since
    // watchdog_reboot(0,0,0) only clobbers scratch[4]) and are cleared by a
    // cold reset, so the "launched from bootloader" semantic resets correctly
    // when the user power-cycles or flashes a stand-alone image via BOOTSEL.
    //
    //   scratch[6]: bootloader -> emulator. Set to LOADER_LAUNCH_MAGIC by
    //               main.cpp right before app_launch_run(). Read by
    //               isLaunchedFromBootloader().
    //   scratch[7]: emulator -> bootloader. Set to LOADER_RETURN_MAGIC by
    //               rebootToBootloader() right before watchdog_reboot(). The
    //               bootloader checks and clears it in its resume path; if
    //               present, the resume jump is skipped and the picker is
    //               shown instead.
    static constexpr uint32_t LOADER_LAUNCH_MAGIC = 0xB007ED01u;
    static constexpr uint32_t LOADER_RETURN_MAGIC = 0xB007BACEu;
    static constexpr int LOADER_LAUNCH_SCRATCH = 6;
    static constexpr int LOADER_RETURN_SCRATCH = 7;

    bool isLaunchedFromBootloader()
    {
        return watchdog_hw->scratch[LOADER_LAUNCH_SCRATCH] == LOADER_LAUNCH_MAGIC;
    }

    void rebootToBootloader()
    {
        watchdog_hw->scratch[LOADER_RETURN_SCRATCH] = LOADER_RETURN_MAGIC;
        watchdog_reboot(0, 0, 0);
        for (;;) tight_loop_contents();
    }

    void reboot()
    {
        resetWifi();
        // Not watchdog_enable(): that one marks a restart to start the game in flash
        watchdog_reboot(0, 0, 0);
        for (;;) tight_loop_contents();
    }

    void markLaunchedFromBootloader()
    {
        watchdog_hw->scratch[LOADER_LAUNCH_SCRATCH] = LOADER_LAUNCH_MAGIC;
    }

    bool consumeReturnToBootloaderRequest()
    {
        if (watchdog_hw->scratch[LOADER_RETURN_SCRATCH] == LOADER_RETURN_MAGIC) {
            watchdog_hw->scratch[LOADER_RETURN_SCRATCH] = 0;
            return true;
        }
        return false;
    }

#if FRENS_ATTRACT_APP
    // pico-bootLoader attract mode, application side. The word in scratch[7]
    // is the whole state (attract.h); nothing is kept in RAM, so it holds across
    // the restarts the application makes itself.
    bool attractActive()
    {
        return isLaunchedFromBootloader() &&
               frens_attract_word_valid(watchdog_hw->scratch[FRENS_ATTRACT_SCRATCH]);
    }

    void attractTakeover()
    {
        watchdog_hw->scratch[FRENS_ATTRACT_SCRATCH] = 0;
        printf("Attract mode: a player took over, attract mode off\n");
    }

    void attractNext()
    {
        // scratch[7] keeps the attract word: the loader picks the next one.
        printf("Attract mode: time is up, back to the loader for the next application\n");
        watchdog_reboot(0, 0, 0);
        for (;;)
            tight_loop_contents();
    }

    bool attractGameStarted()
    {
        return attractActive() &&
               (watchdog_hw->scratch[FRENS_ATTRACT_SCRATCH] & FRENS_ATTRACT_FLAG_STARTED) != 0;
    }

    void attractSetGameStarted()
    {
        if (attractActive())
            watchdog_hw->scratch[FRENS_ATTRACT_SCRATCH] |= FRENS_ATTRACT_FLAG_STARTED;
    }

    // Space-separated, as menu() takes its extensions.
    static const char *attractAllowed = "";

    void attractAllowExtensions(const char *extensions)
    {
        attractAllowed = extensions ? extensions : "";
    }

    const char *attractAllowedExtensions()
    {
        return attractAllowed;
    }

    // Once a frame (from pollHeadPhoneJack()). Any control in use ends attract
    // mode; otherwise the application hands back once the game time is over,
    // counted from this boot. It runs between frames in the main loop, so no
    // write to the card is cut short. Controls are read from the state the
    // input drivers already keep, without polling a device.
    static void attractPoll()
    {
        if (!attractActive())
            return;
        uint32_t in = io::getCurrentGamePadState(0).buttons | io::getCurrentGamePadState(1).buttons | io::readGpioGamePad();
        const io::KeyboardState &kb = io::getCurrentKeyboardState();
        in |= kb.modifier;
        for (int i = 0; i < 6; i++)
            in |= kb.keycode[i];
        const io::MouseState &mouse = io::getCurrentMouseState();
        in |= mouse.buttons;
        if (mouse.dx > 8 || mouse.dx < -8 || mouse.dy > 8 || mouse.dy < -8)
            in |= 1;
        in |= nespad_states_ext[0] | nespad_states_ext[1];
#if WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
        in |= wiipad_last_read();
#endif
        if (in)
        {
            attractTakeover();
            return;
        }
        const uint32_t minutes = watchdog_hw->scratch[FRENS_ATTRACT_SCRATCH] & FRENS_ATTRACT_MINUTES_MASK;
        if (time_us_64() >= (uint64_t)minutes * 60u * 1000000u)
            attractNext();
    }
#endif
#if !HSTX && FRAMEBUFFERISPOSSIBLE
    // uint8_t *framebuffer1; // [320 * 240];
    // uint8_t *framebuffer2; // [320 * 240];
    //  uint8_t *framebufferCore0;

    // Shared state
    // volatile bool framebuffer1_ready = false;
    // volatile bool framebuffer2_ready = false;
    // volatile bool use_framebuffer1 = true; // Toggle flag
    // volatile bool framebuffer1_rendering = false;
    // volatile bool framebuffer2_rendering = false;
    // volatile ProcessScanLineFunction processScanLineFunction;
    // // Mutex for synchronization
     // Word-aligned: the 8:7 scale encoder (encodeTMDS_RGB444_Scaled16_7)
     // casts this buffer to uint32_t* and reads it with ldmia, which hard-faults
     // on Cortex-M if the base is not 4-byte aligned. Plain uint16_t arrays only
     // get 2-byte alignment, so the fault depends on .bss layout (HW_CONFIG).
     alignas(uint32_t) WORD framebuffer[SCREENWIDTH * SCREENHEIGHT];
#endif
   
   
    static bool usingFramebuffer = false;
    bool psRamEnabled = false;
    size_t psramMemorySize = 0;
    static bool byteSwapped = false;

    /* Choose 'C' for Celsius or 'F' for Fahrenheit. */
#define TEMPERATURE_UNITS 'C'

    /* References for this implementation:
     * raspberry-pi-pico-c-sdk.pdf, Section '4.1.1. hardware_adc'
     * pico-examples/adc/adc_console/adc_console.c */
    float read_onboard_temperature(const char unit)
    {
        static bool adc_initialized = false;
        if (!adc_initialized)
        {
            printf("Initializing ADC for temperature sensor...\n");
            adc_init();
            adc_set_temp_sensor_enabled(true);
            adc_select_input(8); 
            adc_initialized = true;    
        }

        /* 12-bit conversion, assume max value == ADC_VREF == 3.3 V */
        const float conversionFactor = 3.3f / (1 << 12);

        float adc = (float)adc_read() * conversionFactor;
        float tempC = 27.0f - (adc - 0.706f) / 0.001721f;

        if (unit == 'C')
        {
            return tempC;
        }
        else if (unit == 'F')
        {
            return tempC * 9 / 5 + 32;
        }

        return -1.0f;
    }
    bool romIsByteSwapped()
    {

        return (FrensSettings::getEmulatorType() == FrensSettings::emulators::GENESIS);
        return false;
    }

    bool isPsramEnabled()
    {
        return psRamEnabled;
    }

    bool isPsramDisabledBySetting()
    {
        // Not on HW_CONFIG 7 and 16: the settings menu cannot write FlashParams there,
        // so it could not be turned off again.
#if PICO_RP2350 && PSRAM_CS_PIN && HW_CONFIG != 7 && HW_CONFIG != 16
        return (getFlashParamsOptions() & FLASHPARAM_OPT_DISABLE_PSRAM) != 0;
#else
        return false;
#endif
    }

    bool initPsram()
    {
        psRamEnabled = false;
        psramMemorySize = 0;
        // Initialize PSRAM if available
#if PICO_RP2350 && PSRAM_CS_PIN
        if (isPsramDisabledBySetting())
        {
            printf("PSRAM disabled in the settings menu. Games will be loaded into flash.\n");
            return false;
        }
        printf("GetInstance...\n");
        PicoPlusPsram &psram_ = PicoPlusPsram::getInstance();
        if (psram_.GetMemorySize() > 0)
        {
            psRamEnabled = true;
            psramMemorySize = psram_.GetMemorySize();
            printf("PSRAM initialized.\n");
        }
        else
        {
            psRamEnabled = false;
            psramMemorySize = 0;
            printf("PSRAM initialization failed or not present. Games will be loaded into flash.\n");
        }
#else
        printf("PSRAM not available. Games will be loaded into flash.\n");
#endif
        return psRamEnabled;
    }

    bool __not_in_flash_func(isFrameBufferUsed)()
    {
#if !HSTX
        return usingFramebuffer;
#else
        return true; // HSTX always uses framebuffer
#endif
    }

#if HSTX_CUSTOM_FRAME_SIZE
#if FRAMEBUFFERISPOSSIBLE
    // The PicoDVI framebuffer layout, width | height << 16; see setFrameSize().
    // One word, so core1 never sees half a change.
    static constexpr uint32_t defaultFrameSize = SCREENWIDTH | SCREENHEIGHT << 16;
    static volatile uint32_t frameSizeDVI = defaultFrameSize;
#endif

    bool setFrameSize(int width, int height)
    {
#if HSTX
        return hstx_setFrameSize(width, height);
#elif FRAMEBUFFERISPOSSIBLE
        // the TMDS encoder works in groups of 4 pixels
        if (width <= 0 || height <= 0 || (width & 3) || width > SCREENWIDTH || height > 2 * SCREENHEIGHT ||
            width * height > SCREENWIDTH * SCREENHEIGHT)
            return false;
        frameSizeDVI = (uint32_t)width | (uint32_t)height << 16;
        return true;
#else
        return width == SCREENWIDTH && height == SCREENHEIGHT;
#endif
    }

    uint16_t *__not_in_flash_func(getFrameBufferLine)(int row)
    {
#if HSTX
        return hstx_getlineFromFramebuffer(row);
#elif FRAMEBUFFERISPOSSIBLE
        return &framebuffer[row * (frameSizeDVI & 0xFFFF)];
#else
        return nullptr; // no framebuffer
#endif
    }
#endif

#define STORAGE_CMD_DUMMY_BYTES 1
#define STORAGE_CMD_DATA_BYTES 3
#define STORAGE_CMD_TOTAL_BYTES (STORAGE_CMD_DUMMY_BYTES + STORAGE_CMD_DATA_BYTES)
static uint32_t flashJedecId = 0;
uint __not_in_flash_func(storage_get_flash_capacity)()
{
    // This function needs to be called before any overclock settings are applied,
    // this may crash when PSRAM is also on the board.
    static uint capacity = 0;
    if (capacity != 0)
    {
        return capacity;
    }
    uint8_t txbuf[STORAGE_CMD_TOTAL_BYTES] = {0x9f};
    uint8_t rxbuf[STORAGE_CMD_TOTAL_BYTES] = {0};
    auto irq = save_and_disable_interrupts();
    flash_do_cmd(txbuf, rxbuf, STORAGE_CMD_TOTAL_BYTES);
    restore_interrupts(irq);
    // rxbuf[0] is clocked out while the command byte goes in; the ID follows.
    flashJedecId = (rxbuf[1] << 16) | (rxbuf[2] << 8) | rxbuf[3];
    capacity = 1 << rxbuf[3];
    return capacity;
}

// Full JEDEC (0x9F) ID as 0xMMTTCC: manufacturer, type, capacity exponent.
// Which flash part a board carries decides how far it can be overclocked, so
// this is the first thing to ask for in a "crashes only on my board" report.
uint32_t storage_get_flash_jedec_id()
{
    storage_get_flash_capacity(); // no-op once cached; does the read on first call
    return flashJedecId;
}

// JEDEC manufacturer IDs seen on Picos and Pico-compatible clones. Genuine
// boards are Winbond; anything else is a clone and likely a slower part.
const char *storage_get_flash_manufacturer_name(uint8_t manufacturerId)
{
    switch (manufacturerId)
    {
    case 0xEF: return "Winbond";
    case 0xC8: return "GigaDevice";
    case 0x5E: return "Zbit";
    case 0x0B: return "XTX";
    case 0x68: return "Boya";
    case 0x85: return "Puya";
    case 0xC2: return "Macronix";
    case 0x1F: return "Adesto/Atmel";
    case 0x20: return "Micron";
    default: return "unknown";
    }
}
#if !HSTX
    /// @brief Wait for vertical sync
    void setVSyncWaitTask(void (*task)(void))
    {
        vsyncWaitTask = task;
    }

    void setAudioPaceQuery(int (*query)(void))
    {
        audioFillQuery = query;
        paceTimerInited = false;
    }
#endif
    void waitForVSync()
    {
#if !HSTX
        // Framebuffer path and line-stream path both drive `vsync` from core1
        // at frame boundaries; wait for it so core0 stays frame-locked.
        if (Frens::isFrameBufferUsed() || lineStreamActive_)
        {
            while (vsync == false)
            {
                // busy wait
                tight_loop_contents();
            }
        }
#else
        hstx_waitForVSync();
#endif
    }
#if 1
    /// @brief Poor way to pace frames to 60fps
    /// @param init
    void PaceFrames60fps(bool init, bool usePicoDVIvsyncWait, bool everyVsync)
    {
#if !HSTX
#if USE_PCE_FRAMEBUFFER_PACING
        // Buffer pacing for pico-pcePlus
        // Not used in other emulators for now.
        // Caused some line artifacts in pico-infonesPlus
        if (Frens::isFrameBufferUsed())
        {
            // must be set to true when called from menu
            // otherwise sreensaver will run too fast.
            if (usePicoDVIvsyncWait)
            {
                while (vsync == false)
                {
                    // busy wait
                    tight_loop_contents();
                }
                return;
            }
            // CD games prefetch a sector every frame, regardless of which
            // pacing path runs below, so the CD audio ring never starves.
            if (vsyncWaitTask)
                vsyncWaitTask();

            if (audioFillQuery)
            {
                // Pace to the audio-consumption clock: wait until the active
                // output buffer (HDMI ring or I2S ring — the caller's query
                // abstracts which) drains back to ~half full. This locks the
                // emulator to the exact 60.00fps audio rate so production
                // matches consumption with no drift (a fixed 16667us timer is
                // 59.998fps, which slowly drained the buffer and caused
                // periodic refill-burst artifacts). The half-full buffer
                // cushions brief sub-60fps dips; the >60fps catch-up refills it.
                while (audioFillQuery() > 500)
                {
                    if (vsyncWaitTask)
                        vsyncWaitTask();
                    else
                        tight_loop_contents();
                }
            }
            else
            {
                // Menu / non-CD: slack-aware timer pacing (no continuous audio
                // stream to lock onto). Resync on overrun so a slow frame can't
                // harmonic-lock the loop to 30fps.
                static absolute_time_t next_frame;
                // True PCE NTSC frame period: 1/59.826 ≈ 16715 µs (not 60 Hz).
                if (init || !paceTimerInited)
                {
                    next_frame = make_timeout_time_us(16715);
                    paceTimerInited = true;
                }
                if (time_reached(next_frame))
                {
                    next_frame = make_timeout_time_us(16715);
                }
                else
                {
                    while (!time_reached(next_frame))
                    {
                        if (vsyncWaitTask)
                            vsyncWaitTask(); // keep prefetching CD audio
                        else
                            tight_loop_contents();
                    }
                    next_frame = delayed_by_us(next_frame, 16715);
                }
            }
        }
#else
        if (Frens::isFrameBufferUsed())
        {
            while (vsync == false)
            {
                // busy wait
                tight_loop_contents();
            }
        }
#endif
#else
        if (everyVsync)
            hstx_paceVsync(init);
        else
            hstx_paceFrame(init);
#endif
    }
#endif
#if HSTX
    int soundFrameSamples(int n, bool toDac)
    {
        int level, target; // samples not played yet, and how many there should be
#if EXT_AUDIO_IS_ENABLED
        if (toDac || FRENS_LCD) // an LCD board plays hstx_push_audio_sample() on its DAC
        {
            // At least a block of the DMA has to be there when it ends, and the n samples have to
            // fit while a block that is nearly played still takes its place in the ring.
            level = EXT_AUDIO_GET_QUEUED();
            target = (I2S_AUDIO_RING_SIZE - n) / 2;
        }
        else
#endif
        {
#if FRENS_LCD
            return n;
#else
            level = (int)hstx_di_queue_get_level() * 4;
            target = (HSTX_AUDIO_DI_HIGH_WATERMARK * 4 - n) / 2;
#endif
        }
        if (level < 0)
            return n; // unknown
        const int d = std::max(target, 0) - level;
        // Both clocks come from the same crystal: once the level is right, it stays so.
        return d > -12 && d < 12 ? n : n + std::clamp(d / 8, -8, 8);
    }
#endif
    //
    //
    // test if string ends with suffix
    //
    bool endsWith(std::string const &str, std::string const &suffix)
    {
        if (str.length() < suffix.length())
        {
            return false;
        }
        return str.compare(str.length() - suffix.length(), suffix.length(), suffix) == 0;
    }
    //
    // returns lowercase of string s
    //
    std::string str_tolower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c)
                       { return std::tolower(c); } // correct
        );
        return s;
    }

    // Check whether a string ends with a given suffix
    bool cstr_endswith(const char *string, const char *width)
    {
        int lstring = strlen(string);
        int wlen = strlen(width);
        if (wlen >= lstring)
        {
            return false;
        }
        int pos = lstring - wlen;
        return (strcmp(string + pos, width) == 0);
    }

    uint64_t time_us()
    {
        absolute_time_t t = get_absolute_time();
        return to_us_since_boot(t);
    }

    uint32_t time_ms()
    {
        absolute_time_t t = get_absolute_time();
        return to_ms_since_boot(t);
    }

    const char *ms_to_d_hhmmss(uint64_t ms, char *buf, size_t bufSize)
    {
        if (!buf || bufSize < 9)
            return nullptr; // at least space for "HH:MM:SS"
        uint64_t total_sec = ms / 1000;
        uint64_t s = total_sec % 60;
        uint64_t total_min = total_sec / 60;
        uint64_t m = total_min % 60;
        uint64_t total_hours = total_min / 60;
        uint64_t h = total_hours % 24;
        uint64_t d = total_hours / 24;

        if (d == 0)
        {
            // HH:MM:SS
            if (snprintf(buf, bufSize, "%02llu:%02llu:%02llu",
                         (unsigned long long)h,
                         (unsigned long long)m,
                         (unsigned long long)s) >= (int)bufSize)
                return nullptr;
        }
        else
        {
            // D:HH:MM:SS (days not zero-padded, hours still zero-padded)
            if (snprintf(buf, bufSize, "%llu:%02llu:%02llu:%02llu",
                         (unsigned long long)d,
                         (unsigned long long)h,
                         (unsigned long long)m,
                         (unsigned long long)s) >= (int)bufSize)
                return nullptr;
        }
        return buf;
    }

#define INITIAL_CAPACITY 10
    // Split a string into tokens using the specified delimiters
    // The result is an array of dynamically allocated strings
    char **cstr_split(const char *str, const char *delimiters, int *count)
    {
        if (str == NULL || delimiters == NULL)
        {
            *count = 0;
            return NULL;
        }

        // Create a modifiable copy of the input string, panics when out of memory
        char *str_copy = (char *)Frens::f_malloc(strlen(str) + 1);
        strcpy(str_copy, str);

        // Initial memory allocation for the result array, panics when out of memory
        int capacity = INITIAL_CAPACITY;
        char **result = (char **)Frens::f_malloc(capacity * sizeof(char *));

        *count = 0;
        char *token = strtok(str_copy, delimiters);
        while (token != NULL)
        {
            // Skip empty tokens
            if (*token != '\0')
            {
                // Reallocate if necessary, panics when out of memory
                if (*count >= capacity)
                {
                    capacity *= 2;
                    char **temp = (char **)Frens::f_realloc(result, capacity * sizeof(char *));
                    result = temp;
                }

                // Allocate memory for the token and copy it, panics when out of memory
                result[*count] = (char *)Frens::f_malloc(strlen(token) + 1);
                strcpy(result[*count], token);
                (*count)++;
            }
            token = strtok(NULL, delimiters);
        }
        Frens::f_free(str_copy);
        return result;
    }

    // Get the file name from a full path
    char *GetfileNameFromFullPath(char *fullPath)
    {
        char *fileName = fullPath;
        char *ptr = fullPath;
        while (*ptr)
        {
            if (*ptr == '/')
            {
                fileName = ptr + 1;
            }
            ptr++;
        }
        return fileName;
    }
    char *get_tag_text(const char *xml, const char *tag, char *buffer, size_t bufsize)
    {
        char openTag[64];
        snprintf(openTag, sizeof(openTag), "<%s", tag); // match tag start (can have attributes)

        const char *start = strstr(xml, openTag);
        if (!start)
            return NULL;

        start = strchr(start, '>'); // find '>' after <tag or <tag attr=...>
        if (!start)
            return NULL;
        start++; // move past '>'

        char closeTag[64];
        snprintf(closeTag, sizeof(closeTag), "</%s>", tag);

        const char *end = strstr(start, closeTag);
        if (!end)
            return NULL;

        size_t len = end - start;
        if (len >= bufsize)
            len = bufsize - 1; // truncate if needed
        memcpy(buffer, start, len);
        buffer[len] = '\0';

        return buffer;
    }
    // Strip the extension from a file name
    void stripextensionfromfilename(char *filename)
    {
        char *ptr = filename;
        char *lastdot = filename;
        while (*ptr)
        {
            if (*ptr == '.')
            {
                lastdot = ptr;
            }
            ptr++;
        }
        *lastdot = 0;
    }

    void getextensionfromfilename(const char *filename, char *extension, size_t extSize)
    {
        const char *ptr = filename;
        const char *lastdot = nullptr;
        while (*ptr)
        {
            if (*ptr == '.')
            {
                lastdot = ptr;
            }
            ptr++;
        }
        if (lastdot)
        {
            strncpy(extension, lastdot, extSize);
            extension[extSize - 1] = 0; // ensure null termination
        }
        else
        {
            extension[0] = 0; // no extension found
        }
    }

    // print an int16 as binary
    void printbin16(int16_t v)
    {
        for (int i = 15; i >= 0; i--)
        {
            printf("%d", (v >> i) & 1);
        }
    }

    void getFsInfo(char *fstype, size_t fstypeSize)
    {
        const char *base;
        switch (sdFs().fs_type)
        {
        case FS_FAT12:
            base = "FAT12";
            break;
        case FS_FAT16:
            base = "FAT16";
            break;
        case FS_FAT32:
            base = "FAT32";
            break;
        case FS_EXFAT:
            base = "EXFAT";
            break;
        default:
            base = "Unknown";
            break;
        }
        snprintf(fstype, fstypeSize, "%s %sSPI %7.2fGB Free:%7.2fGB", base, fatfsUsesPioSpi ? "PIO " : "", totalSpace / 1024.0 / 1024.0, freeSpace / 1024.0 / 1024.0);
    }

#if FRENS_GFX_MENU
    void getStorageInfo(StorageInfo &info)
    {
        FATFS *card;
        DWORD clusters;
        info = {};
        // FatFs keeps the count up to date once it is known, so this does not read the card again
        if (f_getfree("", &clusters, &card) == FR_OK)
        {
            info.cardSize = (uint32_t)((uint64_t)(card->n_fatent - 2) * card->csize / 2);
            info.cardFree = (uint32_t)((uint64_t)clusters * card->csize / 2);
        }
        // As initAll() does for a board without PSRAM: a game goes behind the program and FlashParams
        const uint32_t flash = storage_get_flash_capacity();
        const uint32_t used = FLASHPARAM_ADDRESS + FLASH_SECTOR_SIZE - XIP_BASE + FLASH_RESERVED_TOP;
        info.flashSize = flash / 1024;
        info.flashFree = flash > used ? (flash - used) / 1024 : 0;
        if (isPsramEnabled())
        {
            info.psramSize = psramMemorySize / 1024;
            info.psramFree = GetAvailableMemory() / 1024;
        }
        info.sramSize = (SRAM_END - SRAM_BASE) / 1024;
        info.sramFree = mallinfo().fordblks / 1024; // claimHeap() took all of the heap's room
    }
#endif

    // Initialize the SD card
    bool initSDCard()
    {
        FRESULT fr;
        TCHAR str[40];
        // sleep_ms(1000);

        printf("Mounting SDcard ");
#if FRENS_LCD_LINES
        // The LCD and any other device on its bus must not take the card's commands for theirs.
        gpio_init(LCD_PIN_CS);
        gpio_put(LCD_PIN_CS, 1);
        gpio_set_dir(LCD_PIN_CS, GPIO_OUT);
#if LCD_PIN_HOLD_HIGH >= 0
        gpio_init(LCD_PIN_HOLD_HIGH);
        gpio_put(LCD_PIN_HOLD_HIGH, 1);
        gpio_set_dir(LCD_PIN_HOLD_HIGH, GPIO_OUT);
#endif
#endif

        static pico_fatfs_spi_config_t config = {
            SDCARD_SPI,
            CLK_SLOW_DEFAULT,
            CLK_FAST_DEFAULT_PIO,
            SDCARD_PIN_MISO,
            SDCARD_PIN_CS,
            SDCARD_PIN_SCK,
            SDCARD_PIN_MOSI,
            true // use internal pullup
        };
        bool spi_configured = pico_fatfs_set_config(&config);
        // Try first using SPI
        if (spi_configured)
        {
            printf("using SPI...");
            fatfsUsesPioSpi = false;
        }
        else
        {
            // fall back to PIO SPI
            pico_fatfs_config_spi_pio(SDCARD_PIO, pio_claim_unused_sm(SDCARD_PIO, true));
            printf("using SPI PIO...");
            fatfsUsesPioSpi = true;
        }

        fr = f_mount(&sdFs(), "", 1);
#ifdef SDCARD_ALT_PIN_SCK
        if (fr != FR_OK)
        {
            // Not found: try the board's other card wiring (HW_CONFIG 21: jumpers on B), by PIO SPI
            static pico_fatfs_spi_config_t alt = {
                nullptr,
                CLK_SLOW_DEFAULT,
                CLK_FAST_DEFAULT_PIO,
                SDCARD_ALT_PIN_MISO,
                SDCARD_ALT_PIN_CS,
                SDCARD_ALT_PIN_SCK,
                SDCARD_ALT_PIN_MOSI,
                true // use internal pullup
            };
            printf("error %d, trying SCK %d, MOSI %d, MISO %d, CS %d...", fr, SDCARD_ALT_PIN_SCK,
                   SDCARD_ALT_PIN_MOSI, SDCARD_ALT_PIN_MISO, SDCARD_ALT_PIN_CS);
            if (pico_fatfs_set_config(&alt))
                fatfsUsesPioSpi = false;
            else
            {
                if (!fatfsUsesPioSpi)
                    pico_fatfs_config_spi_pio(SDCARD_PIO, pio_claim_unused_sm(SDCARD_PIO, true));
                fatfsUsesPioSpi = true;
            }
            fr = f_mount(&sdFs(), "", 1);
        }
#endif
        if (fr != FR_OK)
        {
            snprintf(ErrorMessage, ERRORMESSAGESIZE, "SD card mount error: %d", fr);
            printf(" %s\n", ErrorMessage);
            return false;
        }
        printf("\n");
        switch (sdFs().fs_type)
        {
        case FS_FAT12:
            printf("Type is FAT12\n");
            break;
        case FS_FAT16:
            printf("Type is FAT16\n");
            break;
        case FS_FAT32:
            printf("Type is FAT32\n");
            break;
        case FS_EXFAT:
            printf("Type is EXFAT\n");
            break;
        default:
            printf("Type is unknown\n");
            break;
        }
        DWORD fre_clust, fre_sect, tot_sect;
        FATFS *fstemp;
        f_getfree("", &fre_clust, &fstemp);
        /* Get total sectors and free sectors */
        tot_sect = (fstemp->n_fatent - 2) * fstemp->csize;
        fre_sect = fre_clust * fstemp->csize;

        /* Print the free space (assuming 512 bytes/sector) */
        totalSpace = tot_sect / 2;
        freeSpace = fre_sect / 2;
        printf("%10lu KiB (%7.2f GB) total drive space.\n%10lu KiB available.\n", tot_sect / 2, fstemp->csize * fstemp->n_fatent * 512E-9, fre_sect / 2);
        fr = f_chdir("/"); // f_chdir("/");
        if (fr != FR_OK)
        {
            snprintf(ErrorMessage, ERRORMESSAGESIZE, "Cannot change dir to / : %d", fr);
            printf("%s\n", ErrorMessage);
            return false;
        }
        // for f_getcwd to work, set
        //   #define FF_FS_RPATH		2
        // in drivers/fatfs/ffconf.h
        fr = f_getcwd(str, sizeof(str));
        ; // f_getcwd(str, sizeof(str));
        if (fr != FR_OK)
        {
            snprintf(ErrorMessage, ERRORMESSAGESIZE, "Cannot get current dir: %d", fr);
            printf("%s\n", ErrorMessage);
            return false;
        }
        printf("Current directory: %s\n", str);
        printf("Creating directory %s\n", GAMESAVEDIR);
        fr = f_mkdir(GAMESAVEDIR);
        if (fr != FR_OK)
        {
            if (fr == FR_EXIST)
            {
                printf("Directory already exists.\n");
            }
            else
            {
                snprintf(ErrorMessage, ERRORMESSAGESIZE, "Cannot create dir %s: %d", GAMESAVEDIR, fr);
                printf("%s\n", ErrorMessage);
                return false;
            }
        }
        return true;
    }

    // Release the volume so nothing of the filesystem is left cached. Used by
    // USB drive mode before it hands the card to a PC: FatFs keeps a window
    // buffer of the last FAT/directory sector it touched, and that would be
    // stale the moment the host writes.
    void unmountSDCard()
    {
        FRESULT fr = f_mount(nullptr, "", 0);
        if (fr != FR_OK)
        {
            printf("SD card unmount error: %d\n", fr);
        }
    }

    // Mount the card again after USB drive mode and return to the directory the
    // rom browser was in. The SPI/PIO configuration from initSDCard() is still
    // in effect, so only the FatFs side has to be redone. Falls back to the
    // root when the host removed or renamed that directory.
    bool remountSDCard()
    {
        FRESULT fr = f_mount(&sdFs(), "", 1);
        if (fr != FR_OK)
        {
            snprintf(ErrorMessage, ERRORMESSAGESIZE, "SD card mount error: %d", fr);
            printf("%s\n", ErrorMessage);
            return false;
        }
        if (settings.currentDir[0] == 0 || f_chdir(settings.currentDir) != FR_OK)
        {
            f_chdir("/");
            strcpy(settings.currentDir, "/");
        }
        return true;
    }

    bool applyScreenMode(ScreenMode screenMode_)
    {
        bool scanLine = false;
        bool scaleMode8_7_ = false;
        switch (screenMode_)
        {
        case ScreenMode::SCANLINE_1_1:
            scaleMode8_7_ = false;
            scanLine = true;
            printf("ScreenMode::SCANLINE_1_1\n");
            break;

        case ScreenMode::SCANLINE_8_7:
            scaleMode8_7_ = true;
            scanLine = true;
            printf("ScreenMode::SCANLINE_8_7\n");
            break;

        case ScreenMode::NOSCANLINE_1_1:
            scaleMode8_7_ = false;
            scanLine = false;
            printf("ScreenMode::NOSCANLINE_1_1\n");
            break;

        case ScreenMode::NOSCANLINE_8_7:
            scaleMode8_7_ = true;
            scanLine = false;
            printf("ScreenMode::NOSCANLINE_8_7\n");
            break;
        }

#if FRENS_VIDEO_PICODVI
        dvi_->setScanLine(scanLine);
#elif FRENS_LCD_LINES
        // No scanlines on an LCD. The 8:7 modes show the LCD's own view (settings.lcd.view).
        lcd_lines_set_view(!scaleMode8_7_ ? (LCD_ILI9488_SR && lcdViewsOffered() ? LCD_LINES_VIEW_ORIGINAL_256 // the slow bridge: send the picture only
                                                                                  : LCD_LINES_VIEW_ORIGINAL)
                           : settings.lcd.view == (uint8_t)LcdView::FULL_WIDTH ? LCD_LINES_VIEW_FULL
                                                                                : LCD_LINES_VIEW_8_7);
        (void)scanLine;
#else
#if FRENS_LCD
        // The LCD's own settings (settings.lcd): what the 8:7 switch below shows, and whether a
        // game that presents its frames (display_sync.h) gets tear-free sends.
        lcd_video_set_wide(settings.lcd.view == (uint8_t)LcdView::FULL_WIDTH ? LCD_WIDE_FULL : LCD_WIDE_8_7);
        lcd_video_set_tear_free(settings.lcd.tearFree);
#endif
        hstx_setScanLines(scanLine ? 1 : 0);
        hstx_setAspectRatio87(scaleMode8_7_ ? 1 : 0);
        hstx_setScanLineType(settings.scanlineType);
#endif
        return scaleMode8_7_;
    }

#if FRENS_LCD
    // True when the app offers 8:7 screen modes, i.e. it draws a 256 pixel wide picture: only
    // then do the LCD's views differ.
    bool lcdViewsOffered()
    {
        return g_available_screen_modes &&
               (g_available_screen_modes[(int)ScreenMode::SCANLINE_8_7] || g_available_screen_modes[(int)ScreenMode::NOSCANLINE_8_7]);
    }
#endif

#if LCD_ST7789
#define LCD_SETTINGS_FILE "/lcd.txt"

    void loadLcdSettings()
    {
        FIL *fil = (FIL *)f_malloc(sizeof(FIL)); // ~600 bytes: not on the stack
        if (!fil)
            return;
        if (f_open(fil, LCD_SETTINGS_FILE, FA_READ) == FR_OK)
        {
            char line[40];
            while (f_gets(line, sizeof(line), fil))
            {
                const char *p = line;
                while (*p == ' ' || *p == '\t')
                    p++;
                if (strncasecmp(p, "INVERT", 6) != 0)
                    continue;
                p += 6;
                while (*p == ' ' || *p == '\t' || *p == '=')
                    p++;
                if (*p == '0' || *p == '1')
                    lcd_video_set_invert(*p == '1');
            }
            f_close(fil);
        }
        f_free(fil);
        printf("LCD: colors %sinverted (%s)\n", lcd_video_get_invert() ? "" : "not ", LCD_SETTINGS_FILE);
    }

    bool saveLcdSettings()
    {
        FIL *fil = (FIL *)f_malloc(sizeof(FIL));
        if (!fil)
            return false;
        bool ok = false;
        if (f_open(fil, LCD_SETTINGS_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
        {
            ok = f_puts("# Screen settings of this handheld, shared by the loader and every app.\n"
                        "# INVERT=1: invert the colors (PicoPocket 2-inch panel), 0: do not (Royale).\n",
                        fil) >= 0;
            ok = f_puts(lcd_video_get_invert() ? "INVERT=1\n" : "INVERT=0\n", fil) >= 0 && ok;
            ok = f_close(fil) == FR_OK && ok;
        }
        f_free(fil);
        printf("LCD: %s %s\n", ok ? "saved" : "could not save", LCD_SETTINGS_FILE);
        return ok;
    }
#endif

    bool screenMode(int incr)
    {
#if FRENS_LCD
        // On the LCD the hotkey steps through its own views (settings.lcd.view), which the
        // settings file keeps; the screen mode follows from the view (settings.cpp).
        if (!lcdViewsOffered())
            return Frens::applyScreenMode(settings.screenMode);
        constexpr int kViews = (int)LcdView::COUNT;
        settings.lcd.view = (uint8_t)((settings.lcd.view + kViews + (incr < 0 ? -1 : 1)) % kViews);
        settings.screenMode = settings.lcd.view == (uint8_t)LcdView::ORIGINAL ? ScreenMode::NOSCANLINE_1_1 : ScreenMode::NOSCANLINE_8_7;
#else
        constexpr int kModeCount = 4;
        int current = static_cast<int>(settings.screenMode);
        int attempts = 0;
        do
        {
            current = (current + incr) & 3; // wrap 0..3
            attempts++;
            if (g_available_screen_modes[current])
                break;
        } while (attempts < kModeCount);

        if (!g_available_screen_modes[current])
        {
            current = static_cast<int>(settings.screenMode);
        }

        settings.screenMode = static_cast<ScreenMode>(current);
#endif
        bool scaleMode8_7_ = Frens::applyScreenMode(settings.screenMode);
        FrensSettings::savesettings();
        return scaleMode8_7_;
    }

    void toggleScanLines()
    {
#if !HSTX || FRENS_LCD
        // PicoDVI keeps scanlines in the screen mode (Frens::screenMode); an LCD has none.
#else
        switch (settings.screenMode)
        {
        case ScreenMode::SCANLINE_8_7:    settings.screenMode = ScreenMode::NOSCANLINE_8_7; break;
        case ScreenMode::NOSCANLINE_8_7:  settings.screenMode = ScreenMode::SCANLINE_8_7; break;
        case ScreenMode::SCANLINE_1_1:    settings.screenMode = ScreenMode::NOSCANLINE_1_1; break;
        case ScreenMode::NOSCANLINE_1_1:  settings.screenMode = ScreenMode::SCANLINE_1_1; break;
        default: break;
        }
        applyScreenMode(settings.screenMode);
        FrensSettings::savesettings();
#endif
    }
    void restoreScanlines()
    {
#if !HSTX
#else
        applyScreenMode(settings.screenMode);
#endif
    }

    /// @brief Allocates memory from PSRAM if available, otherwise uses malloc
    /// @param size
    /// @return
    void *f_malloc(size_t size)
    {
        if (size == 0)
        {
            return nullptr;
        }
#if PICO_RP2350 && PSRAM_CS_PIN
        if (isPsramEnabled())
        {
            PicoPlusPsram &psram_ = PicoPlusPsram::getInstance();
            void *pMem = psram_.Malloc(size);
            if (!pMem)
            {
                panic("[f_malloc] Cannot allocate %zu bytes in PSRAM\n", size);
            }
#if F_MALLOC_DEBUG
            printf("[f_malloc] Allocated %zu bytes in PSRAM at %p\n", size, pMem);
#endif
            return pMem;
        }
#endif
        // PSRAM not enabled, use malloc
        void *pMem = malloc(size); // panics if unavailable
#if F_MALLOC_DEBUG
        printf("[f_malloc] Allocated %zu bytes in RAM at %p\n", size, pMem);
#endif
        return pMem;
    }

    /// @brief frees memory allocated by f_malloc
    /// @param pMem
    // Whether f_malloc() has room for this many bytes in one piece. Add what is
    // needed after it: box art can take nearly all that a Pico has left.
    bool fitsInMemory(size_t size)
    {
        size += 256;
#if PICO_RP2350 && PSRAM_CS_PIN
        if (isPsramEnabled())
        {
            PicoPlusPsram &psram_ = PicoPlusPsram::getInstance();
            void *pMem = psram_.Malloc(size);
            if (pMem)
                psram_.Free(pMem);
            return pMem != nullptr;
        }
#endif
        void *pMem = __real_malloc(size);
        free(pMem);
        return pMem != nullptr;
    }
    void f_free(void *pMem)
    {
        if (!pMem)
        {
            return;
        }
#if PICO_RP2350 && PSRAM_CS_PIN
        if (isPsramEnabled())
        {
            PicoPlusPsram &psram_ = PicoPlusPsram::getInstance();
            size_t uFreeing = psram_.GetSize(pMem);
#if F_MALLOC_DEBUG
            printf("[f_malloc] Freeing %zu bytes from PSRAM at %p\n", uFreeing, pMem);
#endif
            psram_.Free(pMem);
            return;
        }
#endif
        // PSRAM not enabled, use free
        if (pMem)
        {
#if F_MALLOC_DEBUG
            printf("[f_malloc] Freeing memory at %p\n", pMem);
#endif
            free(pMem);
        }
    }

    void *f_realloc(void *pMem, const size_t newSize)
    {
        void *newMem = nullptr;
        if (!pMem)
        {
            return nullptr;
        }
#if PICO_RP2350 && PSRAM_CS_PIN
        if (isPsramEnabled())
        {
            PicoPlusPsram &psram_ = PicoPlusPsram::getInstance();
            void *newMem = psram_.Realloc(pMem, newSize);
            if (!newMem)
            {
                panic("Cannot allocate %zu bytes in PSRAM\n", newSize);
            }
#if F_MALLOC_DEBUG
            printf("[f_malloc] Re-Allocated %zu bytes in PSRAM at %p\n", newSize, newMem);
#endif
            return newMem;
        }
#endif
        // PSRAM not enabled, use realloc
        newMem = realloc(pMem, newSize);
#if F_MALLOC_DEBUG
        printf("[f_malloc] Re-Allocated memory at %p to %zu bytes\n", pMem, newSize);
#endif
        return newMem;
    }

    uint GetAvailableMemory()
    {
#if PICO_RP2350 && PSRAM_CS_PIN
        if (isPsramEnabled())
        {
            PicoPlusPsram &psram_ = PicoPlusPsram::getInstance();
            return psram_.GetAvailableBytes();
        }
#endif
        return maxRomSize; // return maxRomSize as a fallback
    }

    /* Snapshot both heaps (libc SRAM + lwmem PSRAM) on one line. Cheap
     * enough to call at phase boundaries; mallinfo() walks the freelist
     * but the lists are short on this build. */
    void dumpHeapStats(const char *tag)
    {
        struct mallinfo mi = mallinfo();
        unsigned sram_inuse  = (unsigned)mi.uordblks;
        unsigned sram_free   = (unsigned)mi.fordblks;
        unsigned sram_arena  = (unsigned)mi.arena;
        unsigned sram_keep   = (unsigned)mi.keepcost; /* largest free contig */
#if PICO_RP2350 && PSRAM_CS_PIN
        if (isPsramEnabled())
        {
            PicoPlusPsram &psram_ = PicoPlusPsram::getInstance();
            lwmem_stats_t st;
            lwmem_get_stats_ex(nullptr, &st);
            printf("[heap] %-14s SRAM arena=%uK in=%uK free=%uK largest=%uK | "
                   "PSRAM total=%uK free=%uK minEver=%uK nAlloc=%u nFree=%u\n",
                   tag,
                   sram_arena >> 10, sram_inuse >> 10, sram_free >> 10, sram_keep >> 10,
                   (unsigned)(st.mem_size_bytes >> 10),
                   (unsigned)(st.mem_available_bytes >> 10),
                   (unsigned)(st.minimum_ever_mem_available_bytes >> 10),
                   (unsigned)st.nr_alloc, (unsigned)st.nr_free);
            return;
        }
#endif
        printf("[heap] %-14s SRAM arena=%uK in=%uK free=%uK largest=%uK | PSRAM disabled\n",
               tag,
               sram_arena >> 10, sram_inuse >> 10, sram_free >> 10, sram_keep >> 10);
    }

    void *flashromtoPsram(char *selectdRom, bool swapbytes, uint32_t &crc, int crcOffset)
    {
#if PICO_RP2350 && PSRAM_CS_PIN
        // Get filesize of rom
        FIL fil;
        FRESULT fr;
        size_t tmpSize;
        bool ok = false;
        printf("Reading current game from %s and starting emulator\n", selectdRom);
        if (swapbytes)
        {
            printf("Rom will be byteswapped.\n");
        }
        // calculate the CRC32 checksum of the rom
        // uint32_t crc;
        // if (compute_crc32(selectdRom, &crc) == 0)
        // {
        //     printf("CRC32 checksum of %s: %08X\n", selectdRom, crc);
        // }
        fr = f_open(&fil, selectdRom, FA_READ);
        if (fr != FR_OK)
        {
            snprintf(ErrorMessage, 40, "Cannot open %s:%d\n", selectdRom, fr);
            printf("%s\n", ErrorMessage);
            selectdRom[0] = 0;
            return nullptr;
        }
        FSIZE_t filesize = f_size(&fil);

        // Large-disc-image fast path: when the file is bigger than what fits
        // in available PSRAM (the .chd images for CD games can be hundreds
        // of MB), we can't preload it. Instead read the first 4 KB into a
        // stack buffer, CRC that as a stable savestate-folder key, and
        // return without allocating. The caller (main.cpp) detects this
        // via ROM_FILE_ADDR == 0 and routes straight to the disc-image
        // opener (LoadDisc) which streams the file from SD.
        {
            uint availMem = Frens::GetAvailableMemory();
            // Leave ~512 KB margin for libchdr / FS buffers / lwmem overhead.
            const FSIZE_t margin = 512 * 1024;
            if (availMem > margin && filesize > (availMem - margin))
            {
                // 4 KB scratch lives in PSRAM via f_malloc + f_free,
                // NOT on the stack. The menu → loadRomInPsRam →
                // flashromtoPsram → f_read → disk_read → rcvr_datablock
                // → rcvr_spi_multi call chain already runs close to
                // PICO_STACK_SIZE (3 KB); a 4 KB local array overflowed
                // into adjacent .bss / framebuffer state. Observed
                // symptom: PicoDVI core1 hardfault in the TMDS encoder
                // while core0 was deep in SD I/O on game select. PSRAM
                // is the right place — it's a one-shot read+CRC and the
                // buffer is freed before we return.
                uint8_t *head = (uint8_t *)Frens::f_malloc(4096);
                if (!head)
                {
                    // PSRAM exhausted (extreme; the size guard above
                    // already implies we're tight). Bail and let the
                    // caller report no rom loaded.
                    f_close(&fil);
                    selectdRom[0] = 0;
                    return nullptr;
                }
                UINT br = 0;
                f_read(&fil, head, 4096, &br);
                f_close(&fil);
                if (br > 0)
                {
                    crc = compute_crc32_buffer(head, br, 0);
                    crcOfRom = crc;
                }
                printf("Skipping PSRAM preload (file %llu bytes > avail %u): "
                       "CRC of first %u bytes = 0x%08X\n",
                       (unsigned long long)filesize, availMem, (unsigned)br, crc);
                Frens::f_free(head);
                return nullptr;
            }
        }

        // Deliberately NOT Frens::f_malloc(): that panics on failure, which
        // makes the error path just below unreachable. A ROM preload is a
        // request for one huge contiguous block (7 MB for the biggest SNES
        // carts) and lwmem allocates next-fit, so after a couple of games the
        // arena can hold plenty of free bytes in total without holding that
        // much in one run -- GetAvailableMemory() reports the sum, not the
        // largest block, so the size check above passes and the allocation
        // still fails. Returning nullptr lets the caller fall back (snesPlus
        // runs such carts from XIP flash instead) rather than panicking.
        void *pMem = PicoPlusPsram::getInstance().Malloc(filesize);
        if (!pMem)
        {
            snprintf(ErrorMessage, 40, "Cannot allocate %llu bytes in PSRAM\n", filesize);
            printf("%s\n", ErrorMessage);
            selectdRom[0] = 0;
            f_close(&fil);
            return nullptr;
        }
        uint availMem = Frens::GetAvailableMemory();
        printf("Available memory: %zu bytes\n", availMem);
        printf("Filesize: %llu bytes (%llu KB)\n",
               (unsigned long long)filesize,
               (unsigned long long)(filesize / 1024));
        // write contents of file into pMem
        size_t r;
        fr = f_read(&fil, pMem, filesize, &r);
        if (fr != FR_OK)
        {
            snprintf(ErrorMessage, 40, "Cannot read %s:%d\n", selectdRom, fr);
            selectdRom[0] = 0;
            printf("%s\n", ErrorMessage);
            Frens::f_free(pMem);
        }
        else
        {
            if (r != filesize)
            {
                snprintf(ErrorMessage, 40, "Read %d bytes, expected %d bytes\n", r, filesize);
                printf("%s\n", ErrorMessage);
                selectdRom[0] = 0;
                Frens::f_free(pMem);
            }
            else
            {
                if ((crc = compute_crc32_buffer(pMem, filesize, crcOffset)) > 0)
                {
                    crcOfRom = crc;
                    printf("CRC32 checksum of %s in PSRAM: %08X\n", selectdRom, crc);
                }
                else
                {
                    printf("Error calculating CRC32 checksum of %s in PSRAM\n", selectdRom);
                }
                if (swapbytes)
                {
                    printf("Rom is byte swapped: Swapping bytes of rom in PSRAM\n");
                    // swap bytes in pMem
                    // A trailing odd byte has no partner: swapping it would read
                    // and write p[filesize], one byte past the allocation, which
                    // lands on the next lwmem block header. Cart images are
                    // always word-sized, so leave a stray byte untouched (the
                    // emulator rejects such files anyway).
                    for (size_t i = 0; i + 1 < filesize; i += 2)
                    {
                        unsigned char *p = (unsigned char *)pMem;
                        unsigned char temp = p[i];
                        p[i] = p[i + 1];
                        p[i + 1] = temp;
                    }
                }
                ok = true;
                printf("Read %d bytes from %s into PSRAM at %p\n", r, selectdRom, pMem);

                selectdRom[0] = 0; //
            }
            f_close(&fil);
        }
        if (ok)
        {

            // Start emulator with rom in PSRAM
            printf("Starting emulator with rom in PSRAM at %p\n", pMem);
            // return pointer to pMem
            return pMem;
        }
        else
        {
            // return nullptr if error
            return nullptr;
        }
#else
        // PSRAM not enabled, return nullptr
        printf("PSRAM not enabled, cannot flash rom to PSRAM\n");
        selectdRom[0] = 0;
        return nullptr;
#endif
    }
    bool isRomAlreadyInFlash(const char *fullPath, bool swapbytes, uint32_t *sizeOut)
    {
        if (isPsramEnabled() || !fullPath || fullPath[0] == 0)
        {
            return false;
        }
        Recent::FlashedRomRecord *rec =
            (Recent::FlashedRomRecord *)f_malloc(sizeof(Recent::FlashedRomRecord));
        if (!rec)
        {
            return false;
        }
        bool ok = false;
        if (Recent::readFlashedRomRecord(rec) &&
            Recent::flashedRomMatches(rec, fullPath, swapbytes))
        {
            printf("Flash already holds %s (%u bytes), verifying image...\n",
                   fullPath, (unsigned)rec->size);
            // The cheap fields cannot catch the case that matters: under the
            // emuLoader bootloader another emulator's binary shifts
            // ROM_FILE_ADDR and may have overwritten this region while the
            // record still describes it perfectly. Only reading the bytes back
            // settles it, and at ~30 ms per 512 KB that is far cheaper than the
            // erase and program it avoids.
            uint32_t live = update_crc32(0, (const uint8_t *)rec->romFileAddr, rec->size);
            if (live == rec->crcFlashImage)
            {
                // Restore the crc of the rom as read from the card. Without it
                // every save state and artwork path would key off 00000000 and
                // the user would lose sight of their saves for this game.
                crcOfRom = rec->crcPreSwap;
                if (sizeOut)
                {
                    *sizeOut = rec->size;
                }
                printf("Flash image verified (crc %08X).\n", (unsigned)live);
                ok = true;
            }
            else
            {
                printf("Flash image crc mismatch (live %08X, recorded %08X).\n",
                       (unsigned)live, (unsigned)rec->crcFlashImage);
            }
        }
        f_free(rec);
        return ok;
    }

    void flashrom(char *selectedRom, bool swapbytes)
    {
        // Determine loaded rom
        printf("Rebooted by menu\n");
        FIL fil;
        FRESULT fr;
        size_t tmpSize;
        printf("Reading current game from %s and starting emulator\n", ROMINFOFILE);
        if (swapbytes)
        {
            printf("Rom will be byteswapped.\n");
        }
        fr = f_open(&fil, ROMINFOFILE, FA_READ);
        if (fr == FR_OK)
        {
            size_t r;
            fr = f_read(&fil, selectedRom, FF_MAX_LFN, &r);

            if (fr != FR_OK)
            {
                snprintf(ErrorMessage, 40, "Cannot read %s:%d\n", ROMINFOFILE, fr);
                selectedRom[0] = 0;
                printf(ErrorMessage);
            }
            else
            {
                selectedRom[r] = 0;
            }
            f_close(&fil);
        }
        else
        {
            if (fr != FR_NO_FILE)
            {
                snprintf(ErrorMessage, 40, "Cannot open %s:%d\n", ROMINFOFILE, fr);
                printf(ErrorMessage);
            }
        }

        if (selectedRom[0] != 0)
        {
            printf("Starting (%d) %s\n", strlen(selectedRom), selectedRom);
            int crcOffsetUsed = FrensSettings::getEmulatorType() == FrensSettings::emulators::NES ? 16 : 0;
            crcOfRom = 0;

            // Is the image already in flash the one being asked for? Same check
            // the menu uses for START_FLASHED_ROM_WITHOUT_REBOOT, and it
            // restores crcOfRom on success.
            uint32_t flashedSize = 0;
            if (isRomAlreadyInFlash(selectedRom, swapbytes, &flashedSize))
            {
                printf("Not reflashing.\n");
                Recent::add(selectedRom, FrensSettings::getEmulatorTypeString(),
                            crcOfRom, flashedSize);
                return;
            }

            Recent::FlashedRomRecord *rec =
                (Recent::FlashedRomRecord *)f_malloc(sizeof(Recent::FlashedRomRecord));
            {
                printf("Flashing rom.\n");
                // Drop the record before the first erase, so a record that
                // survives always describes complete flash content - a power
                // cut halfway through can never leave one that lies.
                Recent::invalidateFlashedRomRecord();
#if PICO_RP2040
                size_t bufsize = 64 * 1024;
#else
                size_t bufsize = 128 * 1024;
#endif
                BYTE *buffer = nullptr;
                auto ofs = ROM_FILE_ADDR - XIP_BASE;
                printf("Writing rom %s to flash %x\n", selectedRom, ofs);
                UINT totalBytes = 0;
#if 0
                int blockCount=0;
#endif
                fr = f_open(&fil, selectedRom, FA_READ);
                bool onOff = true;
                bool flashOK = false;
                UINT bytesRead;
                int crcOffset = crcOffsetUsed;
                if (fr == FR_OK)
                {
                    FSIZE_t filesize = f_size(&fil);
                    printf("Filesize: %llu bytes (%llu KB)\n",
                           (unsigned long long)filesize,
                           (unsigned long long)(filesize / 1024));
                    if (filesize < maxRomSize)
                    {
                        bool readError = false;
                        // HSTX: a screen with a progress bar while it writes.
                        flashProgressBegin("Writing game to flash memory",
                                           GetfileNameFromFullPath(selectedRom));
                        // Not before the video has started: that takes memory it keeps, which
                        // would come after this block and split the free SRAM in two for good.
                        buffer = (BYTE *)f_malloc(bufsize);
                        for (;;)
                        {
                            fr = f_read(&fil, buffer, bufsize, &bytesRead);
                            if (fr == FR_OK)
                            {
                                if (bytesRead == 0)
                                {
                                    break;
                                }
                                crcOfRom = update_crc32(crcOfRom, buffer + crcOffset, bytesRead - crcOffset);
                                crcOffset = 0; // only offset for first block
                                if (swapbytes)
                                {
                                    // Stop before a trailing odd byte: it has no
                                    // partner, and buffer[bytesRead] still holds
                                    // stale data from the previous block.
                                    for (UINT i = 0; i + 1 < bytesRead; i += 2)
                                    {
                                        const unsigned char temp = buffer[i];
                                        buffer[i] = buffer[i + 1];
                                        buffer[i + 1] = temp;
                                    }
                                }
                                blinkLed(onOff);
                                onOff = !onOff;
#if 0
                                printf("Writing block %d (%d bytes) to flash at %x\n", blockCount++, bytesRead, ofs);
#endif
                                // Erase and flash. These disable interrupts around the
                                // operation and preserve the startup flash timing.
                                // The last block only as far as the rom goes: a whole one
                                // can pass the end of the flash, back into the program.
                                const uint32_t count = (bytesRead + FLASH_SECTOR_SIZE - 1) & ~(FLASH_SECTOR_SIZE - 1);
                                flashEraseSafe(ofs, count);
                                flashProgramSafe(ofs, buffer, count);
                                ofs += count;
                                totalBytes += bytesRead;
                                printf("%u/%llu bytes flashed\n", totalBytes,
                                       (unsigned long long)filesize);
                                flashProgressUpdate(totalBytes, (uint32_t)filesize);
                                // keep the usb stack running
                                tuh_task();
                            }
                            else
                            {
                                readError = true;
                                snprintf(ErrorMessage, 40, "Error reading rom: %d", fr);
                                printf("Error reading rom: %d: %d/%u bytes read\n", fr, totalBytes, (unsigned)filesize);
                                selectedRom[0] = 0;
                                break;
                            }
                        }
                        if (!readError)
                        {
                            // Flash freq is reported again here because erase/program
                            // re-run boot2, which resets the divisor chosen at startup.
                            // This must match the value printed in the startup banner.
                            printf("Wrote %d bytes to flash (flash freq: %d kHz)\n",
                                   totalBytes, getFlashClockHz() / 1000);
                            if (totalBytes != filesize)
                            {
                                snprintf(ErrorMessage, 40, "Size mismatch: %d != %u", totalBytes, (unsigned)filesize);
                                printf("%s\n", ErrorMessage);
                                selectedRom[0] = 0;
                            }
                            else
                            {
                                flashOK = true;
                            }
                        }
                        flashProgressEnd(flashOK);
                    }
                    else
                    {
                        // A file size has 64 bits, which %d does not take
                        snprintf(ErrorMessage, 40, "ROM too large: %u KB > %u KB",
                                 (unsigned)((filesize + 1023) / 1024), (unsigned)maxRomSize / 1024);
                        printf("%s\n", ErrorMessage);
                        selectedRom[0] = 0;
                    }
                    f_close(&fil);
                }
                else
                {
                    snprintf(ErrorMessage, 40, "Cannot open rom %d", fr);
                    printf("%s\n", ErrorMessage);
                    selectedRom[0] = 0;
                }
                // Release the 128 KB block buffer before allocating the much
                // smaller recent-list structures, so the two never overlap.
                if (buffer)
                    f_free(buffer);
                printf("Flashing done\n");

                if (flashOK && rec)
                {
                    // Describe what is now in flash, so the next launch of this
                    // same game can skip everything above.
                    FILINFO *fno = (FILINFO *)f_malloc(sizeof(FILINFO));
                    memset(rec, 0, sizeof(Recent::FlashedRomRecord));
                    rec->romFileAddr = (uint32_t)ROM_FILE_ADDR;
                    rec->size = totalBytes;
                    rec->crcPreSwap = crcOfRom;
                    // Covers exactly the rom bytes: the loop programs a full
                    // block even for the last partial one, so anything past
                    // size is stale buffer content.
                    rec->crcFlashImage = update_crc32(0, (const uint8_t *)ROM_FILE_ADDR, totalBytes);
                    if (fno && f_stat(selectedRom, fno) == FR_OK)
                    {
                        rec->fdate = fno->fdate;
                        rec->ftime = fno->ftime;
                    }
                    f_free(fno);
                    rec->byteSwapped = swapbytes ? 1 : 0;
                    rec->crcOffset = (uint8_t)crcOffsetUsed;
                    strncpy(rec->emu, FrensSettings::getEmulatorTypeString(true), sizeof(rec->emu) - 1);
                    strncpy(rec->path, selectedRom, sizeof(rec->path) - 1);
                    Recent::writeFlashedRomRecord(rec);
                    Recent::add(selectedRom, FrensSettings::getEmulatorTypeString(),
                                crcOfRom, totalBytes);
                }
            }
            f_free(rec);
        }
    }
#if FRENS_VIDEO_PICODVI
    /// @brief Render function in core1 to render line by line
    /// @param
    /// @return
    void __not_in_flash_func(core1_main)()
    {
        while (true)
        {
            dvi_->registerIRQThisCore();
            // Line-stream mode has no producer queue to wait on; only the
            // default queue model needs a first valid line before starting.
            if (!lineStreamFill_)
                dvi_->waitForValidLine();

            dvi_->start();
            while (!exclProc_.isExist() && !displayParkRequested_)
            {
                Frens::LineStreamFillFn fn = lineStreamFill_;
                if (fn)
                {
                    // Line-stream mode: read each line via the callback into the
                    // scratch buffer and stream it straight to the DMA. The
                    // convertScanBuffer12bpp(line,...) call blocks on the free
                    // TMDS queue, so this loop is paced to the DMA's 60Hz.
                    // Raise vsync at frame start so the producer (core0) can
                    // phase-lock its render to this read pass (waitForVSync) and
                    // stay ahead of the read -> no crawling tear seam.
                    lineStreamNow_ = fn;
                    lineStreamActive_ = true;
                    vsync = false;
                    for (int line = 0; line < SCREENHEIGHT; ++line)
                    {
                        fn(line, lineStreamScratch_);
                        dvi_->convertScanBuffer12bpp(line, lineStreamScratch_, 640);
                    }
                    vsync = true;
                }
                else if (scaleMode8_7_)
                {
                    lineStreamActive_ = false;
                    // Default
                    dvi_->convertScanBuffer12bppScaled16_7(34, 32, 288 * 2);
                    // dvi_->convertScanBuffer12bppScaled16_7(0,0 , 320 * 2);
                    //  34 + 252 + 34
                    //  32 + 576 + 32
                }
                else
                {
                    lineStreamActive_ = false;
                    //
                    dvi_->convertScanBuffer12bpp();
                }
            }

            dvi_->unregisterIRQThisCore();
            dvi_->stop();

            // Parked: dvi_->stop() above disabled the serialisers, so stay out
            // of the loop rather than restarting them. Only a reboot leaves.
            while (displayParkRequested_)
            {
                displayParked_ = true;
                tight_loop_contents();
            }
            displayParked_ = false;

            exclProc_.processOrWaitIfExist();
        }
    }

    // The line core1 draws in line-stream mode (SRAM, for fast core1 reads). Kept allocated and
    // reused across games: freeing it would race core1 still finishing a frame.
    static void allocateLineStreamScratch()
    {
        if (!lineStreamScratch_)
            lineStreamScratch_ = (uint16_t *)malloc(640 * sizeof(uint16_t));
    }

    // Stop the DVI output and leave core1 idling. Returns once core1 has
    // acknowledged, so the caller knows the serialisers are really off. No-op
    // where core1 does not drive a line-buffer display.
    void parkDisplayCore1()
    {
        if (displayParkRequested_)
        {
            return;
        }
        displayParkRequested_ = true;
        // Core1 finishes the frame it is on before checking, so give it time.
        absolute_time_t deadline = make_timeout_time_ms(200);
        while (!displayParked_ && !time_reached(deadline))
        {
            tight_loop_contents();
        }
        printf("Display parked for USB drive mode (core1 idle, DVI stopped)\n");
    }

    void setLineStreamFill(LineStreamFillFn fn)
    {
        if (fn)
            allocateLineStreamScratch();
        if (fn && !lineStreamScratch_)
            return; // allocation failed: stay in queue mode rather than deref null
        lineStreamFill_ = fn;
    }

    LineStreamFillFn getLineStreamFill()
    {
        return lineStreamFill_;
    }

    void replaceLineStreamFill(LineStreamFillFn fn)
    {
        const LineStreamFillFn before = lineStreamFill_;
        setLineStreamFill(fn);
        while (lineStreamNow_ == before)
            tight_loop_contents();
    }

    bool lineStreamActive()
    {
        return lineStreamActive_;
    }

    static WORD *buffer;

#if HSTX_CUSTOM_FRAME_SIZE && FRAMEBUFFERISPOSSIBLE
    /// Core1: one frame of a framebuffer that is not 320x240 (setFrameSize()).
    /// Each output line shows the row under its centre, so every row is on one
    /// or two of the 480 lines, and each row is encoded once: one TMDS encode
    /// per row. HSTX blends the lines between two rows instead; on PicoDVI that
    /// would need an encode per line, which core1 cannot do at 252 MHz.
    static void __not_in_flash_func(encodeScaledFrame)(const WORD *fb, uint32_t size)
    {
        const uint32_t w = size & 0xFFFF, h = size >> 16;
        const uint32_t lines = 2 * SCREENHEIGHT;
        uint32_t line = 0;
        while (line < lines)
        {
            const uint32_t row = (2 * line + 1) * h / (2 * lines);
            uint32_t end = line + 1;
            while (end < lines && (2 * end + 1) * h / (2 * lines) == row)
                end++;
            dvi_->convertScanBuffer12bppRows(line, end - line, fb + row * w, w);
            line = end;
        }
    }
#endif

    /// @brief Render function in core1 to render the framebuffers
    /// @param
    /// @return
    void __not_in_flash_func(coreFB_main)()
    {
#if FRAMEBUFFERISPOSSIBLE
        WORD *framebufferCore1 = framebuffer;
        dvi_->registerIRQThisCore();
        dvi_->start();
        int fb1 = 0;
        int fb2 = 0;

        while (true)
        {
            vsync = false;
#if HSTX_CUSTOM_FRAME_SIZE
            // read once: a change takes effect at the next frame
            const uint32_t size = frameSizeDVI;
            if (size != defaultFrameSize)
            {
                encodeScaledFrame(framebufferCore1, size);
                vsync = true;
                continue;
            }
#endif
            for (int line = 0; line < SCREENHEIGHT; ++line)
            {
                // processScanLineFunction(line - startLine, framebufferCore1, buffer);
                // point buffer to correct scanline
                buffer = &framebufferCore1[line * SCREENWIDTH];
                if (scaleMode8_7_)
                {
                    // printf("8_7 Scaling\n");
                    dvi_->convertScanBuffer12bppScaled16_7(34, 32, 288 * 2, line, buffer, 640);
                    // 34 + 252 + 34
                    // 32 + 576 + 32
                }
                else
                {
                    // printf("line: %d\n", line);
                    dvi_->convertScanBuffer12bpp(line, buffer, 640);
                }
            }
            vsync = true;
        }
#endif
    }
#if 0
    void SetFrameBufferProcessScanLineFunction(ProcessScanLineFunction processScanLineFunction)
    {
        if (isFrameBufferUsed())
        {
            mutex_enter_blocking(&framebuffer_mutex);
            Frens::processScanLineFunction = processScanLineFunction;
            memset(framebuffer1, 255, SCREENWIDTH * SCREENHEIGHT);
            memset(framebuffer2, 255, SCREENWIDTH * SCREENHEIGHT);
            mutex_exit(&framebuffer_mutex);
        }
    }
#endif
#endif // DVI

    void blinkLed(bool on)
    {
#if LED_GPIO_PIN > -1
#if LED_GPIO_PIN > 0
        gpio_put(LED_GPIO_PIN, on);
#elif defined(PICO_DEFAULT_LED_PIN)
        gpio_put(PICO_DEFAULT_LED_PIN, on);
#elif defined(CYW43_WL_GPIO_LED_PIN) // && !USE_I2S_AUDIO https://github.com/fhoedemakers/pico-infonesPlus/issues/132 Solved?
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
#else
        // No LED pin defined
        (void)on; // Suppress unused parameter warning
#endif
#else
        (void)on; // Suppress unused parameter warning
#endif
    }

    // Initialize the LED
    // Note that activationg the LED on the PICO W makes the board unstable and
    // completely unresponsive. This is why building for PICO W is not recommended. Use Pico build instead.
    // LED_GPIO_PIN -1 : No Onboard LED
    // LED_GPIO_PIN 0  : Onboard LED
    // LED_GPIO_PIN > 0: Onboard LED on GPIO pin LED_GPIO_PIN. (Feather DVI as a different onboard led pin)
    int initLed()
    {
#ifdef FRENS_INACTIVE_LED_PIN
        gpio_init(FRENS_INACTIVE_LED_PIN);
        gpio_put(FRENS_INACTIVE_LED_PIN, 1);
        gpio_set_dir(FRENS_INACTIVE_LED_PIN, GPIO_OUT);
#endif
#if LED_GPIO_PIN > -1
#if LED_GPIO_PIN > 0
        gpio_init(LED_GPIO_PIN);
        gpio_set_dir(LED_GPIO_PIN, GPIO_OUT);
        gpio_put(LED_GPIO_PIN, 1);
#elif defined(PICO_DEFAULT_LED_PIN)
        gpio_init(PICO_DEFAULT_LED_PIN);
        gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
        gpio_put(PICO_DEFAULT_LED_PIN, 1);
#elif defined(CYW43_WL_GPIO_LED_PIN) //  && !USE_I2S_AUDIO https://github.com/fhoedemakers/pico-infonesPlus/issues/132 Solved?
        return cyw43_arch_init();
#endif
#endif
        return PICO_OK;
    }

    /// @brief Finds an unused DMA channel.
    /// This function iterates through the available DMA channels (0-11) and returns the first unused channel.
    /// If no unused channel is found, it will panic.
    /// @param startChannel The channel to start searching from. If -1, it starts from 0.
    /// @return the number of the unused DMA channel (0-11).
    int GetUnUsedDMAChan(int startChannel)
    {
        // Get an unused DMA channel
        int dma_chan = -1;
        int startChan;

        if (startChannel == -1)
        {
#if !HSTX
            startChan = 0;
#else
            startChan = 2; // HSTX uses DMA channel 0 (DMACHPING) and 1 (DMACHPONG) on core1, avoid this core claiming them
#endif
        }
        else
        {
            startChan = startChannel; // Use the provided start channel
        }
        printf("Searching for unused DMA channel starting from %d...", startChan);
        for (int i = startChan; i < 12; i++)
        {
            if (!dma_channel_is_claimed(i))
            {
                dma_chan = i;
                printf(" found DMA channel %d\n", dma_chan);
                break;
            }
        }
        if (dma_chan == -1)
        {
            panic("No unused DMA channel found");
        }
        return dma_chan;
    }

    void initVintageControllers(uint32_t CPUFreqKHz)
    {
        io::initGpioGamePad();
#if NES_PIN_CLK != -1
        nespad_begin(0, CPUFreqKHz, NES_PIN_CLK, NES_PIN_DATA, NES_PIN_LAT, NES_PIO);
#endif
#if NES_PIN_CLK_1 != -1
        nespad_begin(1, CPUFreqKHz, NES_PIN_CLK_1, NES_PIN_DATA_1, NES_PIN_LAT_1, NES_PIO_1);
#endif
        // Initialize the Wii Pad, but only if the pins are defined and WIIPAD_DELAYED_START is not set
        // This allows for delayed initialization if needed to avoid conflicts with other I2C devices
        // like the DAC on Fruit Jam.
        // https://github.com/fhoedemakers/pico-genesisPlus/issues/10
#if !WIIPAD_DELAYED_START and WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0
        wiipad_begin();
#elif WII_PIN_SDA >= 0 and WII_PIN_SCL >= 0 and (USE_I2S_AUDIO == PICO_AUDIO_I2S_DRIVER_TLV320)
        // The TLV320 DAC (initialized right after this via EXT_AUDIO_SETUP)
        // shares the I2C bus with the Wii-extension port. An uninitialized
        // SNES-classic-mini pad attached at power-on wedges the bus and makes
        // every DAC transaction time out (res=-2). Recover the bus and give an
        // attached pad its extension-init so it goes quiet before the DAC
        // driver takes over. The DAC is held in reset meanwhile so it cannot
        // observe the pad traffic (tlv320_hardware_reset() releases it later).
        gpio_init(PICO_AUDIO_I2S_RESET_PIN);
        gpio_put(PICO_AUDIO_I2S_RESET_PIN, 0);
        gpio_set_dir(PICO_AUDIO_I2S_RESET_PIN, GPIO_OUT);
        i2c_bus_clear(WII_PIN_SDA, WII_PIN_SCL, "pad-preinit");
        wiipad_begin(); // fast NACK, no delays, when no pad is attached
        i2c_bus_clear(WII_PIN_SDA, WII_PIN_SCL, "pre-DAC");
#endif
    }

    // Initialize the PIO USB board
    // replaces board_init() in $PICO_SDK_PATH/lib/tinyusb/src/hw/bsp/rp2040/family.c
    void pio_usb_board_init(void)
    {
#if PICO_RP2350
#if (CFG_TUH_ENABLED && CFG_TUH_RPI_PIO_USB) || (CFG_TUD_ENABLED && CFG_TUD_RPI_PIO_USB)
        // power on the PIO USB VBUSEN pin if needed. FRENS_PIO_USB_VBUSEN_PIN comes from
        // BoardConfigs.cmake (PIO_USB_VBUSEN_PIN, -1: no switch), not from TinyUSB's
        // PICO_DEFAULT_PIO_USB_VBUSEN_PIN, which TinyUSB 0.18.0's generic bsp board.h sets
        // to GPIO 22 on boards that have no such switch.
#if defined(FRENS_PIO_USB_VBUSEN_PIN) && FRENS_PIO_USB_VBUSEN_PIN >= 0
        gpio_init(FRENS_PIO_USB_VBUSEN_PIN);
        gpio_set_dir(FRENS_PIO_USB_VBUSEN_PIN, GPIO_OUT);
        gpio_put(FRENS_PIO_USB_VBUSEN_PIN, 1);
#endif

        // rp2040 use pico-pio-usb for host tuh_configure() can be used to passed pio configuration to the host stack
        // Note: tuh_configure() must be called before tuh_init()
        pio_usb_configuration_t pio_cfg = PIO_USB_DEFAULT_CONFIG;
        // find an unused DMA channel
        pio_cfg.tx_ch = GetUnUsedDMAChan(-1); // -1 find the first unused DMA channel
        //
        pio_cfg.pio_rx_num = PIO_USB_USE_PIO;
        pio_cfg.pio_tx_num = PIO_USB_USE_PIO;
        pio_cfg.pin_dp = PICO_DEFAULT_PIO_USB_DP_PIN;
        pio_cfg.skip_alarm_pool = true; // pio_usb_frame.c runs the 1 ms frame (RP2350-E9 workaround)
        tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &pio_cfg);
#endif
#endif
    }
#if FRENS_LCD_LINES
    // Bring up the RP2040 LCD: the panel, then core1's line engine. Once only: a second call
    // (initDVandAudio() after flashProgressBegin()) just sets the margins the game wants.
    static void startLcdLines(int marginTop, int marginBottom, size_t audioBufferSize)
    {
        if (lcdLinesStarted)
        {
            lcd_lines_set_margins(marginTop, marginBottom);
            return;
        }
        lcd_lines_config_t c = {};
        c.panel.spi = LCD_SPI;
        c.panel.pin_sck = LCD_PIN_SCK;
        c.panel.pin_mosi = LCD_PIN_MOSI;
        c.panel.pin_miso = LCD_PIN_MISO;
        c.panel.pin_cs = LCD_PIN_CS;
        c.panel.pin_dc = LCD_PIN_DC;
        c.panel.pin_rst = LCD_PIN_RST;
        c.panel.pin_bl = LCD_PIN_BL;
        c.panel.pin_hold_high = LCD_PIN_HOLD_HIGH;
        c.panel.write_hz = LCD_SPI_MAX_HZ;
        c.panel.read_hz = 6000000;
        c.panel.spi_mode = 3; // no gap between pixel frames
        c.panel.flip_x = LCD_FLIP_X;
        c.panel.flip_y = LCD_FLIP_Y;
        // the card on the panel's bus (HW_CONFIG 21 with its jumpers on A)
        c.sd_on_bus = !fatfsUsesPioSpi && SDCARD_SPI == LCD_SPI;
        c.margin_top = marginTop;
        c.margin_bottom = marginBottom;
        c.audio_rate = DVIAUDIOFREQ;
        c.audio_samples = audioBufferSize;
        if (!lcd_lines_init(&c))
            printf("LCD: the panel does not answer\n");
        printf("LCD: line engine, SD card %s the LCD's bus\n", c.sd_on_bus ? "on" : "not on");
        static uint32_t core1_stack[512 / sizeof(uint32_t)];
        multicore_launch_core1_with_stack(lcd_lines_core1_main, core1_stack, sizeof(core1_stack));
        lcdLinesStarted = true;
    }
#endif

#if FRENS_GFX_MENU
    static uint64_t videoStartUs = 0; // 0: not running yet
    uint64_t videoRunningUs() { return videoStartUs ? time_us_64() - videoStartUs : 0; }
#endif

    void initDVandAudio(int marginTop, int marginBottom, size_t audioBufferSize)
    {
#if FRENS_GFX_MENU
        if (!videoStartUs)
            videoStartUs = time_us_64();
#endif
#if FRENS_LCD_LINES
        // The RP2040 LCD: the panel and core1 come up here, unless a write into flash
        // (flashProgressBegin()) started them already.
        startLcdLines(marginTop, marginBottom, audioBufferSize);
#elif FRENS_VIDEO_PICODVI
        dvi_ = std::make_unique<dvi::DVI>(pio0, &DVICONFIG,
                                          dvi::getTiming640x480p60Hz());

//    dvi_->setAudioFreq(48000, 25200, 6144);
#if 0
#if DVIAUDIOFREQ == 53280
        dvi_->setAudioFreq(DVIAUDIOFREQ, 22708, 6144);
#else
        dvi_->setAudioFreq(DVIAUDIOFREQ, 28000, 6272);
         //    dvi_->setAudioFreq(48000, 25200, 6144);
#endif
#else
        // Switch to standard 48 kHz HDMI audio timing.
        // For 25.2 MHz pixel clock (640x480p60), a common standard tuple is N=6144, CTS=25200 giving exactly 48 kHz.
        // Pass CTS=0 to auto compute correct CTS for current (possibly overclocked) pixel clock
        dvi_->setAudioFreq(DVIAUDIOFREQ, 0, 6144);
#endif
        dvi_->allocateAudioBuffer(audioBufferSize);
        //    dvi_->setExclusiveProc(&exclProc_);

        dvi_->getBlankSettings().top = marginTop * 2;
        dvi_->getBlankSettings().bottom = marginBottom * 2;
        // dvi_->setScanLine(true);
        // 空サンプル詰めとく
        dvi_->getAudioRingBuffer().advanceWritePointer(255);
#if !FRENS_VIDEO_FB_RUNTIME
        // The text menu always needs this line. Taken here it lies below all that comes and goes;
        // taken by the first game it would stay behind in the middle of the free memory.
        allocateLineStreamScratch();
#endif
#else
        // Already running when a write into flash showed its progress screen.
        if (!hstxStarted)
        {
            hstx_init(settings.flags.useDVIModeForHDMI);
            hstxStarted = true;
        }
#if 0
        // For now use an MCP4822 DAC for audio output
        // https://ww1.microchip.com/downloads/aemDocuments/documents/OTH/ProductDocuments/DataSheets/20002249B.pdf
        // This is only used for HSTX, not for DVI.
        // The MCP4822 is a dual channel 12-bit DAC.
        // The DAC must be connected to the correct GPIO pins and must have an audio Jack connected.
        // see drivers/pico_audio_mcp4822/mcp4822.h for the pin definitions.
        mcp4822_init();
#endif
#endif
    }

    /// @brief Init dv and audio with default audio buffer size of 256
    /// @param marginTop
    /// @param marginBottom
    void initDVandAudio(int marginTop, int marginBottom)
    {
        initDVandAudio(marginTop, marginBottom, 256);
    }

#if HSTX
    // Progress screen for a write into flash, see FrensHelpers.h. Layout and
    // colours follow pico-bootLoader's flash screen: three message lines at the
    // menu's text rows 12/14/16, then the status line, bar and percentage of
    // progress_bar.cpp below them. RGB555.
    static constexpr uint16_t FP_COL_BG = 0x7FFF;   // white
    static constexpr uint16_t FP_COL_TEXT = 0x0000; // black, also the bar border
    static constexpr uint16_t FP_COL_FILL = 0x03E0; // green
    static constexpr int FP_SCREEN_PIXELS = 320 * 240;
    // A monitor needs a few seconds to lock onto the signal flashProgressBegin()
    // starts right after a restart, so a short write (most NES roms, an arcade
    // copy) is over before any picture appears. After a successful write the
    // screen therefore stays up until this long after the video started, and
    // always shows "Done" for FP_DONE_MIN_US. Measured on HW_CONFIG 2: the
    // monitor showed the screen within 4.7 s, not within 1.9 s.
    static constexpr uint64_t FP_MONITOR_LOCK_US = 4500 * 1000;
    static constexpr uint64_t FP_DONE_MIN_US = 300 * 1000;
    static bool flashProgressShown = false;
    static uint64_t flashProgressVideoStartUs = 0; // 0: the video was already running

    static void flashProgressFill(uint16_t colour)
    {
        uint16_t *fb = (uint16_t *)hstx_getframebuffer();
        for (int i = 0; i < FP_SCREEN_PIXELS; i++)
            fb[i] = colour;
    }

#if FRENS_GFX_MENU
    static bool flashProgressCompact = false;

    // The line the drawing needs is taken for one drawing at a time, and not from f_malloc(),
    // which panics: a game may have filled PSRAM by now. The screen then stays as it is.
    static void flashProgressDraw(MenuGfx::Progress p, bool all)
    {
        p.compact = flashProgressCompact;
        const size_t size = MenuGfx::WIDTH * sizeof(frens_pixel_t);
        const bool menuOpen = MenuGfx::isOpen();
        frens_pixel_t *line = nullptr;
        if (!menuOpen)
        {
#if PSRAM_CS_PIN
            line = (frens_pixel_t *)(isPsramEnabled() ? PicoPlusPsram::getInstance().Malloc(size) : malloc(size));
#else
            line = (frens_pixel_t *)malloc(size);
#endif
            if (!line)
                return;
        }
        MenuGfx::begin([](int y) { return Video::fbLine(y); }, settings.lcd.menuTheme, 0, 0, line);
        MenuGfx::drawProgress(p, all);
        if (!menuOpen)
        {
            MenuGfx::end();
            f_free(line);
        }
    }
#endif

    void flashProgressBegin(const char *title, const char *name, bool compact)
    {
        // Inside initAll() the video normally starts after the flash write;
        // start it now. The settings are loaded by then, so it comes up in the
        // saved HDMI/DVI mode, and initDVandAudio() then leaves it running.
        flashProgressVideoStartUs = 0;
        if (!hstxStarted)
        {
            hstx_init(settings.flags.useDVIModeForHDMI);
            hstxStarted = true;
            flashProgressVideoStartUs = time_us_64();
#if FRENS_GFX_MENU
            videoStartUs = flashProgressVideoStartUs;
#endif
        }
        flashProgressShown = true;
#if FRENS_GFX_MENU
        flashProgressCompact = compact;
        flashProgressDraw({title, name, 0, 0, false}, true);
#else
        flashProgressFill(FP_COL_BG);
        progress_bar_draw_text(96, title, FP_COL_TEXT, FP_COL_BG);
        progress_bar_draw_text(112, name, FP_COL_TEXT, FP_COL_BG);
        progress_bar_draw_text(128, "Do not power off.", FP_COL_TEXT, FP_COL_BG);
        progress_bar_draw(0, 100, FP_COL_FILL, FP_COL_BG, FP_COL_TEXT);
#endif
    }

    void flashProgressUpdate(uint32_t done, uint32_t total)
    {
        if (!flashProgressShown)
            return;
#if FRENS_GFX_MENU
        flashProgressDraw({nullptr, nullptr, done, total, false}, false);
#else
        char st[40];
        snprintf(st, sizeof(st), "Writing %lu/%lu KB", (unsigned long)(done / 1024),
                 (unsigned long)((total + 1023) / 1024));
        progress_bar_draw_status(st, FP_COL_TEXT, FP_COL_BG);
        progress_bar_draw(done, total, FP_COL_FILL, FP_COL_BG, FP_COL_TEXT);
#endif
    }

    void flashProgressEnd(bool ok)
    {
        if (!flashProgressShown)
            return;
        if (ok)
        {
            // An arcade cache counts the bytes it programs against the size of
            // the slot it erased, which ends a little short of 100%.
#if FRENS_GFX_MENU
            flashProgressDraw({nullptr, nullptr, 0, 0, true}, false);
#else
            progress_bar_draw_status("Done", FP_COL_TEXT, FP_COL_BG);
            progress_bar_draw(1, 1, FP_COL_FILL, FP_COL_BG, FP_COL_TEXT);
#endif
            uint64_t until = time_us_64() + FP_DONE_MIN_US;
#if FRENS_HDMI // an LCD shows the screen at once
            if (flashProgressVideoStartUs != 0 &&
                until < flashProgressVideoStartUs + FP_MONITOR_LOCK_US)
                until = flashProgressVideoStartUs + FP_MONITOR_LOCK_US;
#endif
            sleep_until(from_us_since_boot(until));
        }
        flashProgressFill(0);
        flashProgressShown = false;
    }
#elif FRENS_LCD_LINES
    // The same progress screen on the RP2040 LCD, see FrensHelpers.h and the HSTX version
    // above. The LCD has no framebuffer: every change sends the whole screen, 240 rows,
    // through the line engine, which flashProgressBegin() starts when initAll() has not
    // done that yet. The panel keeps the picture between sends; core1 runs from RAM, so
    // the erases and programs do not stop it, and the card reads in between go through
    // the bus hand-over as in the menu. RGB444.
    static constexpr uint16_t FP_COL_BG = 0x0FFF;   // white
    static constexpr uint16_t FP_COL_TEXT = 0x0000; // black, also the bar border
    static constexpr uint16_t FP_COL_FILL = 0x00F0; // green
    static constexpr uint32_t FP_DONE_MIN_MS = 300;
    static bool flashProgressShown = false;
    static char fpTitle[48], fpName[48], fpStatus[40];
    static progress_bar_screen_t fpScreen;

    static void flashProgressSend(bool blank)
    {
        for (int y = 0; y < LCD_LINES_HEIGHT; y++)
        {
            uint16_t *px = lcd_lines_get();
            if (blank)
                memset(px, 0, LCD_LINES_WIDTH * sizeof(uint16_t));
            else
                progress_bar_render_row(px, y, &fpScreen);
            lcd_lines_put(y, px);
        }
    }

    void flashProgressBegin(const char *title, const char *name, bool)
    {
        startLcdLines(lcdMarginTop, lcdMarginBottom, lcdAudioSamples);
        lcd_lines_set_margins(0, 0); // the whole screen, the game's margins come back at the end
        snprintf(fpTitle, sizeof(fpTitle), "%s", title ? title : "");
        snprintf(fpName, sizeof(fpName), "%s", name ? name : "");
        fpStatus[0] = 0;
        fpScreen = {};
        fpScreen.text[0] = fpTitle;
        fpScreen.text[1] = fpName;
        fpScreen.text[2] = "Do not power off.";
        fpScreen.text_y[0] = 96;
        fpScreen.text_y[1] = 112;
        fpScreen.text_y[2] = 128;
        fpScreen.status = fpStatus;
        fpScreen.numer = 0;
        fpScreen.denom = 100;
        fpScreen.col_bg = FP_COL_BG;
        fpScreen.col_text = FP_COL_TEXT;
        fpScreen.col_fill = FP_COL_FILL;
        flashProgressShown = true;
        flashProgressSend(false);
    }

    void flashProgressUpdate(uint32_t done, uint32_t total)
    {
        if (!flashProgressShown)
            return;
        snprintf(fpStatus, sizeof(fpStatus), "Writing %lu/%lu KB", (unsigned long)(done / 1024),
                 (unsigned long)((total + 1023) / 1024));
        fpScreen.numer = done;
        fpScreen.denom = total;
        flashProgressSend(false);
    }

    void flashProgressEnd(bool ok)
    {
        if (!flashProgressShown)
            return;
        if (ok)
        {
            // An arcade cache counts the bytes it programs against the size of
            // the slot it erased, which ends a little short of 100%.
            snprintf(fpStatus, sizeof(fpStatus), "Done");
            fpScreen.numer = fpScreen.denom = 1;
            flashProgressSend(false);
            sleep_ms(FP_DONE_MIN_MS);
        }
        lcd_lines_set_margins(lcdMarginTop, lcdMarginBottom);
        flashProgressSend(true);
        flashProgressShown = false;
    }
#endif

    // newlib's malloc grows the heap by sbrk'ing the *whole* request, even when the
    // free block at the top of the heap already holds most of it. Near the end of
    // RAM a big block then fails with enough memory free. Whether it does depends on
    // how far earlier allocations happened to grow the heap: on an RP2040 without
    // PSRAM an NES MMC5 game started right after flashing ran (flashrom's buffer had
    // grown it), but the same game started again, with nothing to flash, panicked
    // with "Out of memory".
    // Claiming all heap RAM once at boot, and keeping free() from handing it back,
    // means malloc never needs sbrk again and every allocation sees all free memory.
    // initAll() does it on every board, with PSRAM too: there, an SRAM buffer the
    // emulator allocates itself (an audio ring, a SRAM-first buffer with a PSRAM
    // fallback) could otherwise fail with enough SRAM free.
    void claimHeap()
    {
        mallopt(M_TRIM_THRESHOLD, INT_MAX);
        // sbrk requests are rounded up to 4KB pages, so ask for a little less than
        // whole pages: the rounding still takes the heap right up to the limit.
        size_t room = (size_t)(&__StackLimit - (char *)sbrk(0)) & ~(size_t)4095;
        if (room > 4096)
        {
            void *volatile block = malloc(room - 256);
            free(block);
        }
    }

    /// @brief Initialize SD Card, Audio, Video etc...
    /// @param selectedRom   The user selected rom
    /// @param CPUFreqKHz    Clock frequency in kHz of the cpu
    /// @param marginTop     Top Margin in lines.    (ignored when framebuffer is used)
    /// @param marginBottom  Bottom Margin in lines. (Ignored when framebuffer is used)
    /// @param audiobufferSize Size of the audio buffer
    /// @param swapbytes Swap bytes when loading Roms (Master System, Game Gear)
    /// @param useFrameBuffer Use framebuffer when possible
    /// @return
    void setPreVideoInitTask(void (*task)(void))
    {
        preVideoInitTask = task;
    }

    bool initAll(char *selectedRom, uint32_t CPUFreqKHz, int marginTop, int marginBottom, size_t audiobufferSize, bool swapbytes, bool useFrameBuffer)

    {
        dumpHeapStats("initAll/enter");
        byteSwapped = swapbytes;
#if FRENS_LCD_LINES
        // for startLcdLines() when flashProgressBegin() needs the screen before initDVandAudio()
        lcdMarginTop = marginTop;
        lcdMarginBottom = marginBottom;
        lcdAudioSamples = audiobufferSize;
#endif
        bool ok = false;
        int rc = initLed();
        dumpHeapStats("initAll/initLed");
        if (rc != PICO_OK)
        {
            printf("Error initializing LED: %d\n", rc);
        }
       
        dumpHeapStats("initAll/preInitPsram");
        claimHeap();
        dumpHeapStats("initAll/claimHeap");
        if (initPsram() == false)
        {       
            printf("PSRAM not enabled, using flash for rom storage\n");
            auto flashcap = storage_get_flash_capacity();
            printf("Flash capacity: %d bytes (%d Kbytes)\n", flashcap, flashcap / 1024);
            // Calculate the address in flash where roms will be stored
            printf("Flash binary start    : 0x%08x\n", &__flash_binary_start);
            printf("Flash binary end      : 0x%08x\n", &__flash_binary_end);
            // printf("Flash size in bytes   :   %8d (%d)Kbytes\n", PICO_FLASH_SIZE_BYTES, PICO_FLASH_SIZE_BYTES / 1024);
            printf("Flash size in bytes   :   %8d (%d Kbytes)\n", flashcap, flashcap / 1024);
            // uint8_t *flash_end = (uint8_t *)&__flash_binary_start + PICO_FLASH_SIZE_BYTES - 1;
            // Count from XIP_BASE, not &__flash_binary_start: a bootloader build is
            // linked at 0x10080000, which would put flash_end 512 KB past the chip
            // and let a ROM that is too large wrap around over the bootloader.
            // FLASH_RESERVED_TOP: bytes at the end of flash that belong to
            // something else (pico-launcher on the Olimex PICO-PC).
            uint8_t *flash_end = (uint8_t *)XIP_BASE + flashcap - FLASH_RESERVED_TOP - 1;
            printf("Flash end             : 0x%08x\n", flash_end);
            printf("Size program in flash :   %8d bytes (%d) Kbytes\n", &__flash_binary_end - &__flash_binary_start, (&__flash_binary_end - &__flash_binary_start) / 1024);
            // Place ROM one full flash sector above FlashParams so the sector
            // holding FlashParams is never erased when (re)flashing a ROM.
            ROM_FILE_ADDR = FLASHPARAM_ADDRESS + FLASH_SECTOR_SIZE;
            // ROM_FILE_ADDR =  0x1004a000;
            //  calculate max rom size
            maxRomSize = flash_end - (uint8_t *)ROM_FILE_ADDR;
            printf("ROM_FILE_ADDR         : 0x%08x\n", ROM_FILE_ADDR);
            printf("Max ROM size          :   %8d bytes (%d) KBytes\n", maxRomSize, maxRomSize / 1024);
        }
        else
        {
            maxRomSize = psramMemorySize;
            printf("  PSRAM size            :   %8zu bytes (%zu) KBytes\n", psramMemorySize, psramMemorySize / 1024);
            printf("  Max ROM size          :   %8zu bytes (%zu) KBytes\n", maxRomSize, maxRomSize / 1024);
        }
        // auto cap = storage_get_flash_capacity();
        // printf("Total flash size: %d bytes (%d Kbytes)\n", cap,cap/ 1024);
        // reset settings to default in case SD card could not be mounted
        FrensSettings::resetsettings();
        dumpHeapStats("initAll/preInitSD");
        if (initSDCard())
        {
            ok = true;
            dumpHeapStats("initAll/postInitSD");
            FrensSettings::loadsettings();
            dumpHeapStats("initAll/postLoadSettings");
#if LCD_ST7789
            // before anything starts the screen (flashrom's progress screen included)
            loadLcdSettings();
#endif
            // May reboot, see the function.
            reconcileSettingsWithFlashParams();
            // When a game is started from the menu, the menu will reboot the device.
            // After reboot the emulator will start the selected game.
            // The watchdog timer is used to detect if the reboot was caused by the menu.
            // Use watchdog_enable_caused_reboot in stead of watchdog_caused_reboot because
            // when reset is pressed while in game, the watchdog will also be triggered.
            if (watchdog_enable_caused_reboot() && !isPsramEnabled())
            {
                // If the watchdog was triggered, we assume that the menu started the game.
                // So we flash the rom to flash memory.
                printf("Rebooted by menu, flashing rom.\n");
                flashrom(selectedRom, byteSwapped);
            }
            if (preVideoInitTask)
                preVideoInitTask();
        }
#if !HSTX && FRAMEBUFFERISPOSSIBLE
        usingFramebuffer = useFrameBuffer;
        if (usingFramebuffer)
        {
            // always allocate framebuffer in SRAM
            //printf("Allocating %d bytes for framebuffer in SRAM\n", SCREENWIDTH * SCREENHEIGHT * sizeof(WORD));
            //framebuffer = (WORD *)malloc(SCREENWIDTH * SCREENHEIGHT * sizeof(WORD));
            memset(framebuffer, 0, SCREENWIDTH * SCREENHEIGHT * sizeof(WORD));
            marginTop = marginBottom = 0; // ignore margins when using framebuffer
        }
#endif // DVI
        dumpHeapStats("initAll/preDVandAudio");
        initDVandAudio(marginTop, marginBottom, audiobufferSize);
        dumpHeapStats("initAll/postDVandAudio");
        // init USB driver
        // USB driver is initalized after display driver to prevent the display driver
        // from using the PIO state machines already claimed by the USB driver.
        // This is only needed for the PIO USB driver.
#if CFG_TUH_RPI_PIO_USB && PICO_RP2350
        printf("Using PIO USB.\n");
        dumpHeapStats("initAll/preUSB");
        pio_usb_board_init();
        dumpHeapStats("initAll/postPioUsbBoard");
        tusb_rhport_init_t host_init = {
            .role = TUSB_ROLE_HOST,
            .speed = TUSB_SPEED_AUTO};
        tusb_init(BOARD_TUH_RHPORT, &host_init);
        pio_usb_frame_start();
        dumpHeapStats("initAll/postTusbInit");

        if (board_init_after_tusb)
        {
            board_init_after_tusb();
        }
        dumpHeapStats("initAll/postBoardAfterTusb");
#else
        dumpHeapStats("initAll/preUSB");
        if (isBuiltinUsbDisabled())
        {
            // PLL_USB is the HSTX clock, so the USB hardware is not running at
            // 48 MHz: do not start a host on it. tuh_task() returns at once
            // while the host stack is not initialised.
            printf("Built-in USB port off: PLL_USB clocks HSTX at %lu kHz.\n",
                   (unsigned long)(clock_get_hz(clk_sys) / 1000));
        }
        else
        {
#if FRENS_USB_CDC_STDIO
            // Without PIO USB the console has the native port (a bring-up build, tusb_config.h):
            // no USB host then. tuh_task() returns at once while the host stack is not started.
            printf("Built-in USB port is the console: no USB host.\n");
#else
            printf("Using internal USB.\n");
#if FRENS_USB_MSC
            // The argument-less tusb_init() brings up every enabled stack, and with
            // USB drive mode compiled in that includes the device stack. Only the
            // host is wanted at boot: the device side is started on demand by
            // Frens::usbMscBegin() and stopped again on the way out.
            tusb_rhport_init_t host_init = {
                .role = TUSB_ROLE_HOST,
                .speed = TUSB_SPEED_AUTO};
            tusb_init(BOARD_TUH_RHPORT, &host_init);
#else
            tusb_init();
#endif
#endif // FRENS_USB_CDC_STDIO
        }
        dumpHeapStats("initAll/postTusbInit");
#endif
#if FRENS_LCD_LINES
        // core1 runs the line engine since initDVandAudio(), see startLcdLines()
#elif !HSTX
        // Add a small stack for core1
        static uint32_t core1_stack[512 / sizeof(uint32_t)];
#if FRAMEBUFFERISPOSSIBLE
      
        if (usingFramebuffer)
        {   
            multicore_launch_core1_with_stack(coreFB_main,  core1_stack, sizeof(core1_stack));
        }
        else
        {
            multicore_launch_core1_with_stack(core1_main,  core1_stack, sizeof(core1_stack));
        }
#else
        multicore_launch_core1_with_stack(core1_main,  core1_stack, sizeof(core1_stack));
#endif
#endif // DVI
        initVintageControllers(CPUFreqKHz);
        // TODO: DMA chan 1-3 are used for PIO0, chan 4-7 for PIO1, Assuming PIO1 is used for audio.
        EXT_AUDIO_SETUP(USE_I2S_AUDIO, DVIAUDIOFREQ, GetUnUsedDMAChan(4)); // Initialize external audio if needed
        pwm_audio_init(DVIAUDIOFREQ);                                      // PWM audio jack, if the board has one
        setVolume(settings.volumeLevel);                                   // the saved Volume, from boot on (DAC and PWM)
        frens_rtc_init();                                                  // Real-time clock, if fitted: sets time(). After the DAC: shares its I2C bus
        srand(get_rand_32());                                              // Seed the random number generator with a random value
#if ENABLE_VU_METER
        initializeNeoPixelStrip();
#endif
        return ok;
    }
#if !HSTX && 0
    void markFrameReadyForReendering(bool waitForFrameReady)
    {
        // switch framebuffers
        // Lock the mutex only to update shared state
        mutex_enter_blocking(&framebuffer_mutex);
        if (use_framebuffer1)
        {
            framebuffer1_ready = true;
            framebuffer2_ready = false;
        }
        else
        {
            framebuffer1_ready = false;
            framebuffer2_ready = true;
        }
        use_framebuffer1 = !use_framebuffer1; // Toggle the framebuffer
        framebufferCore0 = use_framebuffer1 ? framebuffer1 : framebuffer2;
        mutex_exit(&framebuffer_mutex);
        // Wait if core1 is still rendering the framebuffer whe just switched to
#if 0
        int start = time_us_64();
#endif
        if (waitForFrameReady)
        {
            while ((use_framebuffer1 && framebuffer1_rendering) || (!use_framebuffer1 && framebuffer2_rendering))
            {
                tight_loop_contents();
            }
        }
#if 0
        int end = time_us_64();
        printf("Core 0: Switching framebuffers took %ld us\n", end - start);
#endif
        // continue processing next frame while the other core renders the framebuffer
    }
#endif // DVI
    void resetWifi()
    {
#if defined(CYW43_WL_GPIO_LED_PIN)
        printf("Deinitializing CYW43\n");
        cyw43_arch_deinit();
#endif
    }

#if !PICO_RP2350
    // Divisor relaxFlashTimingForClock() installed, or 0 if it left boot2's choice
    // alone. Anything that re-runs boot2 undoes it, so we need to know what to
    // put back -- see flashEraseSafe()/flashProgramSafe() below.
    static uint32_t appliedFlashDivisor = 0;

    // Write the XIP SSI baud rate divisor. BAUDR is only writable while the SSI is
    // disabled, and XIP is dead for that window, so this must execute from RAM and
    // must not be interrupted. Core1 is not running yet when this is called.
    static void __no_inline_not_in_flash_func(setFlashDivisor)(uint32_t div)
    {
        ssi_hw->ssienr = 0;
        ssi_hw->baudr = div;
        ssi_hw->ssienr = 1;
        (void)ssi_hw->ssienr; // let the enable land before we return to XIP
    }

    // How fast the fitted flash part may be clocked, by JEDEC manufacturer.
    static uint32_t flashMaxClockKHz(uint8_t manufacturerId)
    {
        switch (manufacturerId)
        {
        case 0xEF:
            // Winbond W25Q, what genuine Picos ship. Rated 133 MHz, and Raspberry Pi
            // validated clk_sys/2 against it, so leave those boards exactly as they
            // have always run: 126 MHz at a 252 MHz overclock.
            return 133000;
        default:
            // Clone parts are typically rated 100-108 MHz (the BoyaMicro BY25Q16 that
            // prompted this is 108). Stay below the slowest of them. Also covers a
            // failed/absent JEDEC read, which reports manufacturer 0.
            return 94500;
        }
    }

    /*
     * RP2040 counterpart of the RP2350 QMI timing fix below.
     *
     * boot2 drives the flash at clk_sys / PICO_FLASH_SPI_CLKDIV, and boards/pico.h
     * overrides the SDK's generic default of 4 with 2 because a genuine Pico carries a
     * 133 MHz W25Q16JV. Clone boards commonly carry a ~104 MHz part instead, so at
     * 252 MHz clk_sys the flash would be clocked at 126 MHz. Beyond spec the reads do
     * not fault, they return garbage: the very first instruction fetched after the
     * clk_sys mux switches decodes to nonsense and the core hard-faults inside
     * clock_configure(), which looks like a crash in set_sys_clock_khz() itself.
     *
     * So pick the smallest (even) divisor that keeps the flash within what the fitted
     * part is rated for, and apply it *before* raising clk_sys. A genuine Winbond board
     * lands back on the divisor boot2 already programmed and is left untouched; the
     * Boya clone gets divisor 4, i.e. 63 MHz instead of 126.
     *
     * This only ever slows the flash down. If boot2 chose a more conservative divisor
     * than we compute -- board headers know things we do not -- we defer to it.
     */
    static void relaxFlashTimingForClock(uint32_t cpuFreqKHz)
    {
        uint8_t manufacturer = (storage_get_flash_jedec_id() >> 16) & 0xff;
        uint32_t max_flash_khz = flashMaxClockKHz(manufacturer);
        uint32_t div = (cpuFreqKHz + max_flash_khz - 1) / max_flash_khz;
        div = (div + 1) & ~1u; // BAUDR must be even
        if (div < 2)
        {
            div = 2;
        }
        if (div <= ssi_hw->baudr)
        {
            return; // already at or below the rate this part can take
        }
        uint32_t irq = save_and_disable_interrupts();
        setFlashDivisor(div);
        appliedFlashDivisor = div;
        restore_interrupts(irq);
    }

    // Put our divisor back after something has re-run boot2. Must itself live in
    // RAM: the caller may not touch XIP between the boot2 re-run and this call.
    static void __no_inline_not_in_flash_func(restoreFlashDivisor)()
    {
        if (appliedFlashDivisor != 0 && ssi_hw->baudr != appliedFlashDivisor)
        {
            setFlashDivisor(appliedFlashDivisor);
        }
    }
#endif

    /*
     * flash_range_erase() and flash_range_program() finish by calling
     * flash_enable_xip_via_boot2(), which re-runs boot2 and reprograms BAUDR to
     * PICO_FLASH_SPI_CLKDIV -- silently undoing relaxFlashTimingForClock(). The
     * SDK's flash_restore_hardware_state() does not cover this: on RP2040 it
     * saves the QSPI pads and nothing else.
     *
     * Left alone, a clone board would boot safely and then be put back to
     * clk_sys/2 by the first ROM write, for the rest of the session.
     *
     * Restoring the divisor after these calls return is not enough -- execution
     * returns to XIP immediately, so the fetch of the very next instruction
     * already happens at the unsafe rate. These wrappers run from RAM so the
     * divisor is back in place before any flash access can occur.
     *
     * RP2350 has the same problem in a worse form. The operations end in the
     * bootrom's flash_enter_cmd_xip(), which resets QMI window 0 to a plain 03h
     * serial read at CLKDIV 4, RXDELAY 0; the SDK saves and restores only window
     * 1 (PSRAM). At 378 MHz that is a 94.5 MHz 03h read with no sample delay,
     * at 504 MHz 126 MHz -- far outside what the flash takes. flashrom() streams
     * a ROM through these wrappers before the emulator starts: at 504 MHz the
     * FatFs/SD code between two blocks already faulted, at 378 MHz the game
     * then ran on corrupt instruction fetches and crashed, sooner or later.
     * So window 0 is captured on the way in and put back on the way out, in the
     * same interrupts-off RAM window (romflash.cpp in pico-genesisPlus restores
     * the same three registers after its own writes).
     */
#if PICO_RP2350
    struct QmiM0State
    {
        uint32_t timing, rfmt, rcmd;
    };

    static inline __attribute__((always_inline)) QmiM0State saveQmiM0()
    {
        return {qmi_hw->m[0].timing, qmi_hw->m[0].rfmt, qmi_hw->m[0].rcmd};
    }

    static inline __attribute__((always_inline)) void restoreQmiM0(const QmiM0State &s)
    {
        qmi_hw->m[0].rfmt = s.rfmt;
        qmi_hw->m[0].rcmd = s.rcmd;
        qmi_hw->m[0].timing = s.timing;
        __compiler_memory_barrier();
    }
#endif

    void __no_inline_not_in_flash_func(flashEraseSafe)(uint32_t flashOffset, size_t count)
    {
        uint32_t irq = save_and_disable_interrupts();
#if PICO_RP2350
        const QmiM0State m0 = saveQmiM0();
        flash_range_erase(flashOffset, count);
        restoreQmiM0(m0);
#else
        flash_range_erase(flashOffset, count);
        restoreFlashDivisor();
#endif
        restore_interrupts(irq);
    }

    void __no_inline_not_in_flash_func(flashProgramSafe)(uint32_t flashOffset, const uint8_t *data, size_t count)
    {
        uint32_t irq = save_and_disable_interrupts();
#if PICO_RP2350
        const QmiM0State m0 = saveQmiM0();
        flash_range_program(flashOffset, data, count);
        restoreQmiM0(m0);
#else
        flash_range_program(flashOffset, data, count);
        restoreFlashDivisor();
#endif
        restore_interrupts(irq);
    }

    // Rate the QSPI flash is actually being clocked at, i.e. clk_sys divided by
    // whatever the flash interface is programmed to. Reported at startup so a bug
    // report shows straight away whether the flash is being driven out of spec.
    uint32_t getFlashClockHz()
    {
#if PICO_RP2350
        uint32_t div = qmi_hw->m[0].timing & QMI_M0_TIMING_CLKDIV_BITS;
#else
        uint32_t div = ssi_hw->baudr;
#endif
        return div ? clock_get_hz(clk_sys) / div : 0;
    }

    // Set CPU clock to desired speed
    // Set HSTX clock to 126 MHz if HSTX is used so the HSTX display driver can output at no more than 60Hz
    // True when setClocksAndStartStdio() repurposed PLL_USB as the 126 MHz
    // HSTX source while USB still depends on it, which leaves the built-in
    // USB port without its 48 MHz. USB drive mode has to borrow PLL_USB back
    // for the duration.
    static bool pllUsbTakenForHstx = false;
    static bool usbClockBorrowed = false;

    bool isBuiltinUsbDisabled()
    {
        return pllUsbTakenForHstx;
    }

    // Give the native USB controller a valid 48 MHz clock.
    //
    // Only needed at a clk_sys for which setClocksAndStartStdio() found no
    // clean HSTX route other than PLL_USB (neither a multiple of 48 MHz nor
    // 126, 252 or 504 MHz, see there). clk_usb then runs at 126 MHz instead
    // of 48, which is why a PC reports "USB device not recognized": the
    // device attaches but cannot enumerate.
    //
    // When clk_sys is a whole multiple of 126 MHz (378 MHz, divide by 3),
    // HSTX can be moved onto clk_sys for the duration and PLL_USB handed back
    // to USB. The picture stays up; the dots of the odd divider are of no
    // consequence for a static text screen. Returns false if the live clk_sys
    // cannot source HSTX, in which case the caller must not enter USB drive
    // mode.
    bool usbDeviceClockAcquire()
    {
#if FRENS_HDMI
        if (!pllUsbTakenForHstx || usbClockBorrowed)
        {
            return true; // PLL_USB is already at 48 MHz
        }
        const uint32_t hstx_hz = 126000000u;
        uint32_t sys_hz = clock_get_hz(clk_sys);
        if (sys_hz == 0 || (sys_hz % hstx_hz) != 0)
        {
            printf("usbDeviceClockAcquire: clk_sys %lu is not a multiple of 126 MHz\n",
                   (unsigned long)sys_hz);
            return false;
        }
        // Move HSTX off PLL_USB first so the display never loses its clock.
        if (!clock_configure(clk_hstx, 0,
                             CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS,
                             sys_hz, hstx_hz))
        {
            printf("usbDeviceClockAcquire: cannot source HSTX from clk_sys\n");
            return false;
        }
        // PLL_USB is free now: put back the 48 MHz the USB hardware needs.
        pll_deinit(pll_usb);
        pll_init(pll_usb, PLL_USB_REFDIV, PLL_USB_VCO_FREQ_HZ,
                 PLL_USB_POSTDIV1, PLL_USB_POSTDIV2);
        clock_configure(clk_usb, 0,
                        CLOCKS_CLK_USB_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB,
                        USB_CLK_HZ, USB_CLK_HZ);
        usbClockBorrowed = true;
        printf("USB drive mode: PLL_USB back to 48 MHz, HSTX now on clk_sys %lu\n",
               (unsigned long)sys_hz);
#endif
        return true;
    }

    // Undo usbDeviceClockAcquire(): PLL_USB returns to 126 MHz and HSTX goes
    // back onto it, restoring the low-jitter TMDS clock the emulator wants.
    void usbDeviceClockRelease()
    {
#if FRENS_HDMI
        if (!usbClockBorrowed)
        {
            return;
        }
        const uint32_t hstx_hz = 126000000u;
        pll_deinit(pll_usb);
        pll_init(pll_usb, 1, 756000000, 6, 1); // 756 / (6*1) = 126 MHz
        clock_configure(clk_hstx, 0,
                        CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB,
                        hstx_hz, hstx_hz);
        usbClockBorrowed = false;
        printf("USB drive mode ended: HSTX back on PLL_USB at 126 MHz\n");
#endif
    }

    void setClocksAndStartStdio(uint32_t cpuFreqKHz, vreg_voltage voltage)
    {
        // Call this function before setting the clock to a higher frequency.
        // This will ensure that consecutive calls to   storage_get_flash_capacity();
        // will not crash the board when the clock is set to a higher frequency than the default 125 MHz.
        storage_get_flash_capacity();
        // Set voltage and clock frequency
        vreg_disable_voltage_limit();
        vreg_set_voltage(voltage);
        // Let the core rail reach the new voltage before asking the chip to run at
        // an overclocked speed. PicoDVI's examples do the same before their 252 MHz
        // switch; without it the whole chip, flash interface included, is briefly
        // running fast at the old voltage. The HSTX path below already waits.
        sleep_ms(10);
#if !HSTX
#if !PICO_RP2350
        // Slow the flash down before clk_sys goes up, or clone boards with a 104 MHz
        // QSPI part hard-fault on the first instruction fetched at the new clock.
        relaxFlashTimingForClock(cpuFreqKHz);
#endif
        set_sys_clock_khz(cpuFreqKHz, true);
        sleep_ms(100);
#if FRENS_LCD_LINES
        // The SDK leaves clk_peri at 48 MHz from PLL_USB on the RP2040, which caps the LCD's SPI
        // clock at 24 MHz. From clk_sys it is clk_sys / 4: 63 MHz at 252 MHz.
        clock_configure(clk_peri, 0, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS,
                        clock_get_hz(clk_sys), clock_get_hz(clk_sys));
#endif
#else
        if (cpuFreqKHz >= 378000)
        {
            /*
             * When overclocking above ~378 MHz we must slow down and relax the execute-in-place
             * (XIP) external flash access timings to stay within the flash device's max SPI
             * frequency and preserve reliable instruction fetches.
             *
             * qmi_hw->m[0].timing directly programs the QMI (Quad/Octal Memory Interface) timing
             * register for XIP region 0.
             *
             * Value 0x60007304 (fields per RP2350 datasheet):
             *   0x3004  : core base latency / data strobe/sample delay settings
             *   0x0070  : additional dummy cycles + turnaround adjustments
             *   0x60000000 : sets a higher clock divisor (4x flash divisor path enabled)
             *
             * In short: this applies a safer (slower) flash access profile so the very high
             * system clock does not overdrive the flash. Without this, random faults or hard
             * crashes can occur when fetching code/data from XIP at these frequencies.
             */
            /*
             * Frequency-aware divisor. The old fixed 0x60007304 hard-coded
             * CLKDIV=4, so the flash clock tracked clk_sys: fine at 378 MHz
             * (94.5 MHz flash) but 432/480/504 gave 108/120/126 MHz, past
             * what the QSPI part will sample reliably — and XIP traffic
             * peaks under emulator load, so that shows up as a hard fault
             * seconds in rather than at boot.
             *
             * Pick the smallest divisor that keeps flash <= 96 MHz (94.5 MHz
             * is the rate proven at 378 MHz; 96 lets 384 MHz keep divisor 4),
             * and scale RXDELAY so the read sample point stays at roughly the
             * same absolute delay in ns (3 sys cycles @ 378 MHz = 7.9 ns). At
             * 378 this reproduces the old constant exactly (div 4, rxdelay 3
             * -> 0x60007304), so nothing changes for existing builds; at 504
             * it gives div 6 (84 MHz flash) and rxdelay 4.
             *
             * Field layout (RP2350 QMI M0_TIMING): COOLDOWN[31:30]=1,
             * PAGEBREAK[29:28]=2 (1024), MAX_SELECT[21:16]=0,
             * MIN_DESELECT[15:11]=14, RXDELAY[10:8], CLKDIV[7:0].
             */
            const uint32_t max_flash_khz = 96000;
            uint32_t flash_div = (cpuFreqKHz + max_flash_khz - 1) / max_flash_khz;
            if (flash_div < 4)
                flash_div = 4;
            uint32_t rxdelay = (3 * cpuFreqKHz + 189000) / 378000; // 3 @378, 4 @504
            if (rxdelay > 7)
                rxdelay = 7; // RXDELAY is 3 bits
            qmi_hw->m[0].timing = 0x60000000u | (14u << 11) | (rxdelay << 8) | flash_div;
        }

        sleep_ms(100);
        set_sys_clock_khz(cpuFreqKHz, true);
        sleep_ms(100);
        // Reconfigure HSTX clock to 126 MHz, so display can run at 60Hz.
        //
        // Deriving clk_hstx from clk_sys with an odd divider (378 MHz / 3)
        // produces dots / short dotted lines on strict HDMI receivers
        // (eye-pattern closure). The cause is the divider, not PLL_SYS jitter:
        // clk_hstx has no duty-cycle correction for odd divisors (DC50 is
        // GPOUT only), and HSTX shifts out a bit on both clock edges, so
        // alternate TMDS bits come out about 2.6 and 5.3 ns long instead of
        // 4.0. Even divisors are clean: 252 / 2 and 504 / 4 from clk_sys show
        // no dots on a display that does show them at 378 / 3. PLL_USB at a
        // fixed 126 MHz needs no divider at all.
        //
        // The route follows from the clock alone, the same on every board:
        // 1. clk_sys a whole multiple of 48 MHz (336, 384, 432, 480 MHz): USB
        //    and ADC are divided from PLL_SYS, which leaves PLL_USB free to be
        //    the HSTX clock at no cost.
        // 2. clk_sys 126, 252 or 504 MHz: HSTX from clk_sys / 1, 2 or 4, and
        //    PLL_USB keeps its 48 MHz for USB.
        // 3. Any other clock (378 MHz, or one that is no multiple of 126 MHz):
        //    HSTX from PLL_USB, so the built-in USB port has no 48 MHz.
        //    initAll() then does not start a USB host on it, and USB drive
        //    mode borrows PLL_USB back (usbDeviceClockAcquire()).
        const uint32_t sys_hz = cpuFreqKHz * 1000;
#if FRENS_HDMI
        bool hstx_ok;
        const uint32_t target_hstx_hz = 126000000u;
        const uint32_t hstx_div = sys_hz / target_hstx_hz;
        const bool usbOnPllSys = (sys_hz % USB_CLK_HZ) == 0 && sys_hz / USB_CLK_HZ <= 16;
        const bool hstxOnClkSys = !usbOnPllSys && (sys_hz % target_hstx_hz) == 0 &&
                                  (hstx_div == 1 || hstx_div == 2 || hstx_div == 4);
        if (hstxOnClkSys)
        {
            // DO NOT touch pll_usb: keep its 48 MHz for USB.
            hstx_ok = clock_configure(clk_hstx,
                                      0,
                                      CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS,
                                      sys_hz,
                                      target_hstx_hz);
        }
        else
        {
            if (usbOnPllSys)
            {
                // Move USB and ADC off PLL_USB before it is retuned below, so
                // that neither ever sees it change. Both get an exact integer
                // divider; the ADC wants the same 48 MHz as USB.
                clock_configure(clk_usb, 0,
                                CLOCKS_CLK_USB_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS,
                                sys_hz, USB_CLK_HZ);
                clock_configure(clk_adc, 0,
                                CLOCKS_CLK_ADC_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS,
                                sys_hz, USB_CLK_HZ);
            }
            // (Re)configure PLL_USB for 126 MHz HSTX source.
            pll_deinit(pll_usb);
            pll_init(pll_usb, 1, 756000000, 6, 1); // 756 / (6*1) = 126 MHz
            // Remember whether USB lost its 48 MHz with it. If so, the native
            // USB host is not started and USB drive mode needs PLL_USB back
            // before the device controller can enumerate.
            pllUsbTakenForHstx = !usbOnPllSys;
            hstx_ok = clock_configure(clk_hstx,
                                      0,
                                      CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLKSRC_PLL_USB,
                                      target_hstx_hz,
                                      target_hstx_hz);
        }
#endif // FRENS_HDMI: an LCD (FRENS_LCD) has no HSTX clock, and PLL_USB keeps its 48 MHz for USB
        // Keep clk_peri sourced from PLL_SYS at sys_hz. Re-routing clk_peri
        // during clock init (which an earlier revision did) caused a boot
        // loop. Peripheral drivers read clock_get_hz(clk_peri) for their own
        // dividers, so they adapt to whatever clk_peri ends up at.
        clock_configure(clk_peri,
                        0,
                        CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS,
                        sys_hz,
                        sys_hz);
#endif

#if FRENS_USB_CDC_STDIO
        // The console is a USB CDC port on the native connector (tusb_config.h). The device stack
        // must be up before stdio_init_all(): stdio_usb then pumps it from a low-priority
        // interrupt, on this core, for the rest of the run.
        {
            tusb_rhport_init_t dev_init = {
                .role = TUSB_ROLE_DEVICE,
                .speed = TUSB_SPEED_AUTO};
            tusb_init(BOARD_TUD_RHPORT, &dev_init);
        }
#endif
        stdio_init_all();
#if FRENS_USB_CDC_STDIO && defined(PICO_STDIO_USB_LOW_PRIORITY_IRQ)
        // stdio_usb leaves its "low priority" interrupt at the default priority, the same as
        // the PIO USB 1 ms frame timer (pio_usb_frame.c), which then cannot interrupt it. In USB
        // drive mode that interrupt serves the computer's SD card reads and writes, which take
        // milliseconds: the frames stop, the hub and the controllers behind it suspend after
        // 3 ms, and their transfers fail for good. At the lowest priority every other interrupt
        // comes first. (A printf from an interrupt that preempts it while it holds the stdio
        // mutex is dropped at once: mutex_try_enter_block_until sees the same core as owner.)
        irq_set_priority(PICO_STDIO_USB_LOW_PRIORITY_IRQ, PICO_LOWEST_IRQ_PRIORITY);
#endif
        sleep_ms(50); // wait for UART to settle
#if FRENS_HDMI
        if (!hstx_ok)
        {
            printf("HSTX clock configure failed\n");
        }
#endif
    }

    FRESULT pick_random_file_fullpath(const char *dirpath, char *out_path, size_t out_size)
    {
        static const int MAX_ITER = 504;
        FRESULT fr;
        DIR dir;
        FILINFO fno;
        UINT file_count = 0;
        int iter = 0;
        *out_path = 0;

        fr = f_opendir(&dir, dirpath);
        if (fr != FR_OK)
        {
            printf("Error: Unable to open directory: %s, error code: %d\n", dirpath, fr);
            return fr;
        }

        while (1)
        {

            fr = f_readdir(&dir, &fno);
            if (fr != FR_OK || fno.fname[0] == 0)
                break; // End or error
            if (fno.fattrib & AM_DIR)
                continue; // Skip directories
                          // skip files with wrong extension
            // skip hidden files
            if (fno.fattrib & AM_HID || fno.fname[0] == '.')
                continue;
            // Bail out if f_readdir loops too many. Can be caused by bad sd card?
            if (++iter > MAX_ITER)
            {
                printf("Error: Too many files in directory, aborting search.\n");
                f_closedir(&dir);
                return FR_INT_ERR;
            }
            // Check file extension
            int l = strlen(fno.fname);
            if (l > 4 && strcmp(&fno.fname[l - 4], FILEXTFORSEARCH) == 0)
            {
                // Found a file with the correct extension
            }
            else
            {
                continue;
            }
            file_count++;

            // Reservoir sampling: replace current choice with probability 1/file_count
            if ((rand() % file_count) == 0)
            {
                const char *name = fno.fname;
                // Build full path: "<dirpath>/<filename>"
                size_t dir_len = strlen(dirpath);
                if (dir_len + 1 + strlen(name) + 1 > out_size)
                {
                    // Output buffer too small, skip this file and continue
                    printf("Output buffer too small for path: %s/%s\n", dirpath, name);
                    continue;
                }

                strcpy(out_path, dirpath);
                if (dirpath[dir_len - 1] != '/' && dirpath[dir_len - 1] != '\\')
                {
                    strcat(out_path, "/");
                }
                strcat(out_path, name);
            }
        }
        if (file_count > 0)
        {
            // strcpy(out_path, "/Metadata/SMS/Images/160/0/00C34D94.444"); // For testing only
            // strcpy(out_path, "/Metadata/SMS/Images/160/0/0B1BA87F.444"); //
            printf("Picked random file: %s\n", out_path);
        }
        else
        {
            printf("No files found in directory: %s\n", dirpath);
        }
        f_closedir(&dir);

        return (file_count > 0) ? FR_OK : FR_NO_FILE;
    }

    /// @brief Load an overlay from file or from memory
    /// The overlay file must be a binary file with a 4 byte header followed by
    /// SCREENWIDTH * SCREENHEIGHT * 2 bytes of pixel data in 16 bit 555 or 444 format.
    /// The first two bytes of the header is the width (little endian)
    /// The next two bytes of the header is the height (little endian)
    /// The overlay is loaded into the framebuffer.
    /// If the file cannot be loaded, the overlay is loaded from memory.
    /// The overlay in memory must have the same format as the file.
    /// If both file and memory overlay are not available, no overlay is loaded.
    /// @param filename
    /// @param overlay
    /// @param sideBezel shown in place of overlay while the picture is magnified (hstx_setZoom, side_bezel.h)
    void loadOverLay(const char *filename, const char *overlay, const struct side_bezel *sideBezel)
    {
#if PICO_RP2350
        // Only possible when using framebuffer
        if (!Frens::isFrameBufferUsed())
        {
            return;
        }
#if FRENS_LCD_FB && HSTX_ZOOM
        struct Around // beside a magnified picture the LCD shows the new bezel, whichever is loaded
        {
            ~Around() { lcd_video_around_changed(); }
        } around;
#endif
#if HSTX && HSTX_ZOOM
        // A magnified picture leaves only the edge of the bezel visible
        int x0, y0, x1, y1;
        const bool isZoomed = hstx_zoomArea(&x0, &y0, &x1, &y1);
#endif

        if (filename != nullptr)
        {
            FIL fil;
            FRESULT fr;
            size_t filesize;
            fr = f_open(&fil, filename, FA_READ);
            if (fr == FR_OK)
            {

                filesize = f_size(&fil);
                if (filesize < (4 + SCREENWIDTH * SCREENHEIGHT * sizeof(WORD)))
                {
                    printf("Overlay file %s too small: %d bytes\n", filename, filesize);
                    f_close(&fil);
                    return;
                }
                // Go past the 4 byte header
                f_lseek(&fil, 4);
                UINT br;
                fr = f_read(&fil, Video::fbBase(), filesize - 4, &br);

                if (fr != FR_OK || br != filesize - 4)
                {
                    printf("Cannot read overlay file %s: %d/%d bytes read\n", filename, fr, br);
                    f_close(&fil);
                    return;
                }
                f_close(&fil);
                printf("Loaded overlay file %s: %d bytes\n", filename, br + 4);
#if HSTX && HSTX_ZOOM
                if (isZoomed)
                    side_bezel_finish(Video::fbBase(), x0, y0, x1, y1);
#endif
                return;
            }
            else
            {
                printf("Cannot open overlay file %s: %d\n", filename, fr);
            }
        }
#if HSTX && HSTX_ZOOM
        if (isZoomed && sideBezel != nullptr)
        {
            side_bezel_draw(Video::fbBase(), x0, y0, x1, y1, sideBezel);
            return;
        }
#endif
        if (overlay == nullptr)
        {
            printf("No overlay data provided\n");
            return;
        }
        // If we get here, we failed to load the overlay from file, try to load from memory
        uint16_t width = *((uint16_t *)overlay);
        // next two bytes is height
        uint16_t height = *((uint16_t *)(overlay + 2));
        if (width != SCREENWIDTH || height != SCREENHEIGHT)
        {
            printf("Overlay size %dx%d does not match screen size %dx%d\n", width, height, SCREENWIDTH, SCREENHEIGHT);
            return;
        }
        printf("Loading default overlay %dx%d\n", width, height);
        memcpy(Video::fbBase(), overlay + 4, width * height * sizeof(WORD));
#endif
    }

    /// @brief No overlay: the framebuffer black, for the border setting Off
    void clearOverLay()
    {
#if PICO_RP2350
        if (!Frens::isFrameBufferUsed())
        {
            return;
        }
        memset(Video::fbBase(), 0, SCREENWIDTH * SCREENHEIGHT * sizeof(WORD));
#if FRENS_LCD_FB && HSTX_ZOOM
        lcd_video_around_changed();
#endif
#endif
    }
    uint32_t getCrcOfLoadedRom()
    {
        return crcOfRom;
    }

    /// @brief Check if a file exists
    /// @param filepath
    /// @return
    bool fileExists(const char *filepath)
    {
        FILINFO fno;
        return (f_stat(filepath, &fno) == FR_OK);
    }

    void pollHeadPhoneJack()
    {
#if EXT_AUDIO_IS_ENABLED
        auto hpToggle = EXT_AUDIO_POLL_HEADPHONE();
        if (hpToggle != HP_TOGGLE_NONE)
        {
            extSpeakerEnabled = (hpToggle == HP_TOGGLE_CONNECT) ? true : false;
            // printf("Headphone toggle detected. Headphones %s\n", extSpeakerEnabled ? "unplugged, using speakers" : "plugged in, using headphones");
        }
#endif
#if FRENS_ATTRACT_APP
        // Every application calls this once a frame, which makes it the one
        // place attract mode can watch the controls and the clock.
        attractPoll();
#endif
#if FRENS_LCD_FB
        // the LCD engine's findings (a panel found reset) on the console
        lcd_video_poll_log();
#endif
    }

    bool isHeadPhoneJackConnected()
    {
        return extSpeakerEnabled;
    }

    void setVolume(int level)
    {
        level = std::clamp(level, FRENS_VOLUME_MIN, FRENS_VOLUME_MAX);
        EXT_AUDIO_SETVOLUME(level);  // TLV320 DAC; no-op without one
        pwm_audio_set_volume(level); // PWM output; no-op without one
    }
}
// C-compatible wrappers
extern "C"
{
    void *frens_f_malloc(size_t size)
    {
        return Frens::f_malloc(size);
    }

    void frens_f_free(void *ptr)
    {
        Frens::f_free(ptr);
    }

    void *frens_f_realloc(void *ptr, size_t newSize)
    {
        // Frens::f_realloc returns nullptr / panics when ptr is null, so handle
        // the malloc/free degenerate cases here for C callers that expect
        // standard realloc semantics.
        if (!ptr) return Frens::f_malloc(newSize);
        if (newSize == 0) { Frens::f_free(ptr); return nullptr; }
        return Frens::f_realloc(ptr, newSize);
    }
}