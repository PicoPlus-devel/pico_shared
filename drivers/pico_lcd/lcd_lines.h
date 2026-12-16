// RP2040 LCD back-end (FRENS_LCD_LINES): the app's lines go to an SPI LCD as they come.
//
// The RP2040 has no room for a framebuffer next to an emulator, so this back-end works like
// PicoDVI's line queue: the app takes a free line buffer (lcd_lines_get), writes 320 RGB444
// pixels into it and queues it with its row (lcd_lines_put). Core1 sends each queued line to the
// panel by DMA, 12 bits per pixel, and then returns the buffer. It starts the first line of a
// frame only at the next 60 Hz tick, so an app that waits for a free buffer runs at 60 frames
// per second, as on PicoDVI. Within a frame lines go out as fast as the app delivers them.
//
// Rows are written top to bottom while the panel refreshes its columns from left to right, so a
// moving picture shows a slanted seam where the new frame meets the previous one. Without a
// framebuffer that cannot be avoided.
//
// The panel (lcd_panel.h): a 320x240 ILI9341/ST7789, or the Pico-Eval-Board's 480x320 ILI9488
// behind a shift-register bridge, with the picture in its middle. The bridge needs more than a
// tick for a frame; the engine then sends half of each frame, the even rows of one and the odd
// rows of the next (lcd_lines_slow_mode).
//
// The SD card may share the panel's SPI bus (pico_fatfs, PICO_FATFS_BUS_HOOKS): core1 then hands
// the bus over between two lines for each disk access, and takes it back afterwards.
//
// Core1 runs lcd_lines_core1_main() from RAM, with every DMA source in SRAM, so core0 may write
// flash while it runs.
#ifndef LCD_LINES_H
#define LCD_LINES_H

#include <stdbool.h>
#include <stdint.h>
#include "ili9341.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LCD_LINES_WIDTH 320  // pixels in a line from the app
#define LCD_LINES_HEIGHT 240 // rows in a frame

// Line buffers between the app and core1 (power of two). Each is 640 bytes.
#ifndef LCD_N_LINE_BUFFERS
#define LCD_N_LINE_BUFFERS 8
#endif

// What the panel shows of a line. The app's picture is 256 pixels wide in columns 32..287 when
// it offers 8:7 screen modes (NES, SMS).
typedef enum
{
    LCD_LINES_VIEW_ORIGINAL = 0, // the 320 pixels as they are
    LCD_LINES_VIEW_8_7 = 1,      // columns 34..285 across 288 pixels, as PicoDVI's 8:7 modes
    LCD_LINES_VIEW_FULL = 2,     // columns 32..287 across the whole width
    LCD_LINES_VIEW_ORIGINAL_256 = 3, // only columns 32..287, as they are: less to send
    LCD_LINES_VIEW_ZOOM = 4,     // the columns lcd_lines_set_zoom() names, stretched, in the middle
} lcd_lines_view_t;

typedef struct
{
    ili9341_config_t panel; // bus and pins
    bool sd_on_bus;         // the SD card is on the panel's SPI bus: hand the bus over
    int margin_top;         // blank rows above and below the picture
    int margin_bottom;
    uint32_t audio_rate;    // samples per second
    uint32_t audio_samples; // room in the audio buffer, in samples
} lcd_lines_config_t;

// Counters for the probe (lcd_lines_stats, read without halting a core) and lcd_lines_get_stats().
typedef struct
{
    uint32_t frames;    // frames started
    uint32_t lines;     // lines sent
    uint32_t missed;    // frames that started a tick or more late (the app was slower than 60 fps)
    uint32_t windows;   // windows opened: one a frame, more after skipped rows or a hand-over
    uint32_t clears;    // whole-screen black paints, after a change of view or margins
    uint32_t handovers; // SD bus hand-overs
    uint32_t frame_us;  // the last frame: its first line to its last line, us
    uint32_t panel_ok;  // 1 when the panel answered at init
    uint32_t overruns;  // lines the app wrote past pixel 319 (caught by the guard after each line)
    uint32_t lock_on;   // 1: the panel's refresh is locked to the frames (ST7789 with MISO)
    int32_t lock_err;   // the last phase error, scan lines (> 0: the panel was ahead)
    uint32_t lock_bad;  // scan line reads that did not agree (skipped)
    uint32_t recoveries; // times the panel was found reset and set up again
    uint32_t skipped;   // rows not sent: margins of a slow panel, rows a thinned-out frame leaves out
    uint32_t frame_bus_ns; // the view's frame on the bus, ns (0: the panel's time is not known)
    uint32_t slow;      // the running frame's thinning (lcd_lines_slow_mode), 0: none
} lcd_lines_stats_t;

// Slow panels: 1 every other frame whole, 2 alternate halves, 3 alternate rows (the default).
// The probe may change it at run time.
extern volatile uint8_t lcd_lines_slow_mode;

// Core0, once, after the SD card is mounted: set the panel up (blocking, about 0.4 s).
bool lcd_lines_init(const lcd_lines_config_t *cfg);
// Core1 entry: sends the queued lines. Never returns.
void lcd_lines_core1_main(void);

// A free line buffer of LCD_LINES_WIDTH pixels; waits until one is free.
uint16_t *lcd_lines_get(void);
// Queue the buffer from lcd_lines_get() as row y.
void lcd_lines_put(int y, uint16_t *px);

// Frames since the display started: the 60 Hz tick.
extern volatile uint32_t lcd_lines_frame_counter;
static inline uint32_t lcd_lines_frame_count(void)
{
    return lcd_lines_frame_counter;
}

// Rows shown black above and below the picture, whatever the app sends for them. A change is
// applied at the next frame, which then begins with a black screen.
void lcd_lines_set_margins(int top, int bottom);
void lcd_lines_get_margins(int *top, int *bottom);
// The view; applied at the next frame, which then begins with a black screen.
void lcd_lines_set_view(lcd_lines_view_t view);
// LCD_LINES_VIEW_ZOOM: columns src_x0..src_x0+src_w-1 across dst_w pixels (at most
// LCD_LINES_WIDTH) in the middle of the screen, each column repeated as often as its share
// gives. Rows are the app's: it sends a line to as many rows as the picture needs. Applied with
// the view; a menu (lcd_lines_menu_enter()) shows all columns as they are.
void lcd_lines_set_zoom(int src_x0, int src_w, int dst_w);

// Audio. With PWM audio (PWM_AUDIO_PIN_L) the samples go there, with an I2S DAC (USE_I2S_AUDIO)
// to the DAC; otherwise they are dropped at the sample rate, so code that waits for room in the
// buffer runs as with a real output.
int lcd_lines_audio_free(void);
void lcd_lines_audio_push(int left, int right);
// For an app that trims its sample rate to the output's clock: stereo samples queued for the
// output now, and the level to keep (the PWM output's or the DAC's; without either, the drain
// that lcd_lines_audio_free() simulates).
int lcd_lines_audio_level(void);
int lcd_lines_audio_target(void);

void lcd_lines_get_stats(lcd_lines_stats_t *st);

// Pull mode, for an app that keeps its picture in memory (the Videopac's vscreen; PicoDVI's
// Frens::setLineStreamFill): while a fill is set, core1 calls fill(y, px) for each row it sends,
// on core1, from RAM, and px holds LCD_LINES_WIDTH pixels. Core0 must then not use
// lcd_lines_get()/lcd_lines_put(). NULL returns to the pushed lines: core1 stops within a row;
// lcd_lines_fill_active() turns false once it no longer calls the fill.
typedef void (*lcd_lines_fill_t)(int y, uint16_t *px);
void lcd_lines_set_fill(lcd_lines_fill_t fill);
bool lcd_lines_fill_active(void);

// A menu opens or closes over the picture (Frens::Video::marginsSuspend/marginsRestore; they may
// nest). While one is open LCD_LINES_VIEW_ORIGINAL_256 shows all 320 columns: menus use them.
void lcd_lines_menu_enter(void);
void lcd_lines_menu_leave(void);

#if LCD_ST7789
// Colour inversion of the ST7789 (Invert Colors, /lcd.txt). Before lcd_lines_init(): the value it
// starts with; after: sent at the next frame. The names of lcd_video_ext.h (the RP2350 LCD), so
// the settings code serves both back-ends.
void lcd_video_set_invert(bool on);
bool lcd_video_get_invert(void);
#endif

#ifdef __cplusplus
}
#endif
#endif
