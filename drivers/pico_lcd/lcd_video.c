// SPI LCD back-end for the hstx.h / video_output.h API (FRENS_LCD). See lcd_video_ext.h.
//
// Core1 runs the panel: the scan-out engine and the 60 Hz tick are interrupts there, and the
// rest of core1's time goes to the app's background task, as with HDMI. Everything core1 runs
// is in RAM, because core0 may be writing flash meanwhile.
#if PICO_RP2350
#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/spi.h"
#include "hstx.h"
#include "lcd_video_ext.h"
#include "display_sync.h"
#include "ili9341.h"
#include "ili9341_scan.h"
#include "ili9341_tick.h"

// ---- board (BoardConfigs.cmake) ----
#ifndef LCD_SPI
#error "FRENS_LCD needs LCD_SPI and the LCD_PIN_* settings of BoardConfigs.cmake"
#endif
#ifndef LCD_PIN_RST
#define LCD_PIN_RST -1
#endif
#ifndef LCD_PIN_BL
#define LCD_PIN_BL -1
#endif
#ifndef LCD_PIN_MISO
#define LCD_PIN_MISO -1
#endif
#ifndef LCD_PIN_HOLD_HIGH
#define LCD_PIN_HOLD_HIGH -1
#endif
#ifndef LCD_SPI_MAX_HZ
#define LCD_SPI_MAX_HZ 62500000
#endif
#ifndef LCD_SPI_READ_HZ
#define LCD_SPI_READ_HZ 6000000
#endif
#ifndef LCD_SPI_MODE
// Mode 3: the PL022 sends 16-bit words back to back only with SPH=1; mode 0 leaves a gap after
// every pixel (a full frame then takes 21.0 instead of 19.2 ms at 64 MHz).
#define LCD_SPI_MODE 3
#endif
#ifndef LCD_FLIP_X
#define LCD_FLIP_X 0
#endif
#ifndef LCD_FLIP_Y
#define LCD_FLIP_Y 0
#endif
#ifndef LCD_FRAME_MHZ
#define LCD_FRAME_MHZ 60000 // panel refresh calibrated to 60.000 Hz
#endif
#ifndef LCD_DMA_CHANNEL
#define LCD_DMA_CHANNEL 0 // GetUnUsedDMAChan() leaves 0 and 1 to the display on HSTX builds
#endif
#define LCD_VBLANK_US 1430 // as long as the vertical blank of 640x480 HDMI (45 of 525 lines)
#if LCD_ST7789
#define LCD_PANEL_NAME "ST7789"
#else
#define LCD_PANEL_NAME "ILI9341"
#endif

// ---- the framebuffer ----
#ifndef HSTX_FRAMEBUFFER_BYTES
#define HSTX_FRAMEBUFFER_BYTES (320 * 240 * 2)
#endif
#ifndef HSTX_MAX_FRAME_WIDTH
#define HSTX_MAX_FRAME_WIDTH 320
#endif
static uint8_t FRAMEBUFFER[HSTX_FRAMEBUFFER_BYTES] __attribute__((aligned(4)));
static volatile uint32_t frameSize = 320 | (240u << 16); // width | height << 16
static volatile bool frameStretch;                         // hstx_setFrameSizeStretched
static const int16_t *rowmap;
static lcd_fit_t fit = LCD_FIT_AUTO;
static bool ar87;
static lcd_wide_t wide = LCD_WIDE_8_7;
#if HSTX_ZOOM
static int zoom_mode = HSTX_ZOOM_OFF; // hstx_setZoom()
static lcd_rect_t zoom_win;           // the window in the framebuffer
static int16_t zoom_w, zoom_h;        // its size on the screen
#endif

// ---- the hstx.h / video_output.h state ----
volatile bool HSTX_vblank = false;
volatile uint32_t video_frame_count = 0;
uint16_t frame_width = 320;
uint16_t frame_height = 240;
static video_output_task_fn background_task;
static video_output_vsync_cb_t vsync_cb;
static video_output_scanline_cb_t scanline_cb; // kept, never called: there are no scan lines
static bool dvi_mode;
static bool panel_up, core1_running;

// ---------------------------------------------------------------------------------------------
// the view: where the framebuffer goes on the screen

static void compute_view(lcd_source_t *s, lcd_rect_t *d)
{
    const uint32_t size = frameSize;
    const int w = (int)(size & 0xFFFF), h = (int)(size >> 16);
    s->base = FRAMEBUFFER;
    s->stride = (uint16_t)w;
    s->w = (uint16_t)w;
    s->h = (uint16_t)h;
    s->fmt = LCD_FMT_RGB555;
    s->lut = NULL;
    s->rowmap = rowmap;
#if HSTX_ZOOM
    s->around = NULL;
    // The magnified window, centred, and the rest of the framebuffer around it, as on HDMI. That
    // rest (a bezel) is sent once, when the view is set: lcd_video_around_changed(). Not while a
    // rowmap is in use (flashstore.cpp): that keeps the normal layout.
    if (zoom_mode != HSTX_ZOOM_OFF && w == 320 && h == 240 && !frameStretch && !rowmap)
    {
        s->base = FRAMEBUFFER + ((int)zoom_win.y * 320 + zoom_win.x) * 2;
        s->w = (uint16_t)zoom_win.w;
        s->h = (uint16_t)zoom_win.h;
        s->around = (const uint16_t *)FRAMEBUFFER;
        *d = (lcd_rect_t){(int16_t)((320 - zoom_w) / 2), (int16_t)((240 - zoom_h) / 2), zoom_w, zoom_h};
        return;
    }
#endif
    if (ar87 && w == 320 && h == 240 && !frameStretch)
    {
        if (wide == LCD_WIDE_FULL)
        {
            // the 256 columns of the picture across the whole width
            s->base = FRAMEBUFFER + 32 * 2;
            s->w = 256;
            *d = (lcd_rect_t){0, 0, 320, 240};
            return;
        }
        // 8:7 pixels: columns 34..285 across 288 of the 320, as HDMI shows them across 576 of 640
        s->base = FRAMEBUFFER + 34 * 2;
        s->w = 252;
        *d = (lcd_rect_t){16, 0, 288, 240};
        return;
    }
    if (fit == LCD_FIT_STRETCH)
    {
        *d = (lcd_rect_t){0, 0, 320, 240};
        return;
    }
    if (!frameStretch && w <= 320 && h <= 240)
    {
        *d = (lcd_rect_t){(int16_t)((320 - w) / 2), (int16_t)((240 - h) / 2), (int16_t)w, (int16_t)h};
        return;
    }
    // The shape the picture has on HDMI (640x480), scaled to fit the 320x240.
    int dw, dh;
    if (frameStretch || w > 320)
    {
        dw = w * 5 / 3;
        dh = 2 * h <= 480 ? 2 * h : 480;
    }
    else
    {
        dw = 2 * w;
        dh = 480;
    }
    int ow = 320, oh = dh * 320 / dw;
    if (oh > 240)
    {
        oh = 240;
        ow = dw * 240 / dh;
    }
    *d = (lcd_rect_t){(int16_t)((320 - ow) / 2), (int16_t)((240 - oh) / 2), (int16_t)ow, (int16_t)oh};
}

static void apply_view(bool sync)
{
    if (!panel_up)
        return;
    lcd_source_t s;
    lcd_rect_t d;
    compute_view(&s, &d);
    if (sync)
        lcd_scan_set_view_sync(&s, &d);
    else
        lcd_scan_set_view(&s, &d);
}

void lcd_video_set_fit(lcd_fit_t f)
{
    fit = f;
    apply_view(false);
}

void lcd_video_set_wide(lcd_wide_t w)
{
    if (wide == w)
        return;
    wide = w;
    if (ar87)
        apply_view(false);
}

void lcd_video_set_rowmap_sync(const int16_t *map)
{
    rowmap = map;
    apply_view(core1_running);
}

lcd_rect_t lcd_video_fb_to_screen(int x, int y, int w, int h)
{
    lcd_source_t s;
    lcd_rect_t d;
    compute_view(&s, &d);
    // where the view starts in the framebuffer
    const int off = (int)(((const uint8_t *)s.base - FRAMEBUFFER) / 2);
    const int stride = s.stride ? s.stride : 1;
    x -= off % stride;
    y -= off / stride;
    int ax = d.x + x * d.w / s.w;
    int bx = d.x + ((x + w) * d.w + s.w - 1) / s.w;
    int ay = d.y + y * d.h / s.h;
    int by = d.y + ((y + h) * d.h + s.h - 1) / s.h;
    if (ax < d.x)
        ax = d.x;
    if (ay < d.y)
        ay = d.y;
    if (bx > d.x + d.w)
        bx = d.x + d.w;
    if (by > d.y + d.h)
        by = d.y + d.h;
    lcd_rect_t r = {(int16_t)ax, (int16_t)ay, (int16_t)(bx > ax ? bx - ax : 0), (int16_t)(by > ay ? by - ay : 0)};
    return r;
}

void lcd_video_set_on_demand(bool on)
{
    lcd_scan_set_mode(on ? LCD_SCAN_ON_DEMAND : LCD_SCAN_CONTINUOUS);
}

void lcd_video_present(const lcd_rect_t *fb_rect)
{
    if (!fb_rect)
    {
        lcd_scan_present(NULL);
        return;
    }
    const lcd_rect_t r = lcd_video_fb_to_screen(fb_rect->x, fb_rect->y, fb_rect->w, fb_rect->h);
    lcd_scan_present(&r);
}

// ---- display_sync.h ----
static lcd_rect_t sync_rect;
static bool sync_wanted;      // the app is between display_sync_begin() and display_sync_end()
static bool tear_free;        // lcd_video_set_tear_free()
static bool sync_on;          // on-demand sends in effect: sync_wanted && tear_free

void display_sync_begin(int x, int y, int w, int h)
{
    sync_rect = (lcd_rect_t){(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h};
    sync_wanted = true;
    if (!panel_up || !tear_free)
        return;
    if (!sync_on)
    {
        sync_on = true;
        lcd_scan_set_mode(LCD_SCAN_ON_DEMAND);
    }
    // once in full: what is outside the rectangle (borders) stays as this send leaves it
    lcd_scan_present(NULL);
}

void display_sync_end(void)
{
    sync_wanted = false;
    if (!sync_on)
        return;
    sync_on = false;
    lcd_scan_set_mode(LCD_SCAN_CONTINUOUS);
}

void lcd_video_set_tear_free(bool on)
{
    if (tear_free == on)
        return;
    tear_free = on;
    if (!on && sync_on)
    {
        sync_on = false;
        lcd_scan_set_mode(LCD_SCAN_CONTINUOUS);
    }
    else if (on && sync_wanted)
    {
        display_sync_begin(sync_rect.x, sync_rect.y, sync_rect.w, sync_rect.h);
    }
}

void display_present(void)
{
    if (sync_on)
        lcd_video_present(&sync_rect);
}

// ---- display_frame_begin/end (display_sync.h) ----
// FRAME_HOLD_TICKS after the last frame, on_tick() puts the panel back on continuous sends.
#define FRAME_HOLD_TICKS 6
static volatile bool frame_mode;      // on-demand sends for display_frame_begin()
static volatile uint32_t frame_last;  // video_frame_count at the last begin or end

bool display_frame_begin(void)
{
    if (!panel_up)
        return true;
    frame_last = video_frame_count;
    if (!sync_on && !frame_mode)
    {
        // a continuous send may be reading the framebuffer: busy until it has
        frame_mode = true;
        lcd_scan_set_mode(LCD_SCAN_ON_DEMAND);
    }
    return !lcd_scan_fb_busy();
}

void display_frame_end(void)
{
    if (!panel_up)
        return;
    frame_last = video_frame_count;
    if (frame_mode || sync_on)
        lcd_scan_present(NULL);
}

void lcd_video_get_stats(lcd_scan_stats_t *st)
{
    lcd_scan_get_stats(st);
}

const ili9341_info_t *lcd_video_panel_info(void)
{
    return ili9341_get_info();
}

// The engine runs in interrupts on core1 and does not print (printf is in flash, which core0
// may be writing): what it found is printed from here, on core0, once a frame.
void lcd_video_poll_log(void)
{
    static uint32_t seen_lost, seen_done, seen_timeouts, polls_since_timeouts;
    lcd_scan_stats_t s;
    lcd_scan_get_stats(&s);
    if (s.recoveries != seen_lost)
    {
        seen_lost = s.recoveries;
        printf("LCD: panel reset detected (RDDPM %02x, %02x when set up; %s), setting it up again (%lu so far)\n",
               s.lost_dpm, ili9341_get_info()->rddpm,
               s.lost_on_wait ? "no safe moment in two refreshes" : "the once-a-second check",
               (unsigned long)s.recoveries);
    }
    if (s.recoveries_done != seen_done)
    {
        seen_done = s.recoveries_done;
        printf("LCD: panel set up again\n");
    }
    // sends started without a safe moment on a panel that runs: at most one line in 5 s
    if (polls_since_timeouts < 300)
        polls_since_timeouts++;
    else if (s.wait_timeouts != seen_timeouts)
    {
        printf("LCD: %lu sends started without a safe moment (the scan line stood still)\n",
               (unsigned long)(s.wait_timeouts - seen_timeouts));
        seen_timeouts = s.wait_timeouts;
        polls_since_timeouts = 0;
    }
}

// ---------------------------------------------------------------------------------------------
// hstx.h

uint8_t *hstx_getframebuffer(void)
{
    return FRAMEBUFFER;
}

uint16_t *__not_in_flash_func(hstx_getlineFromFramebuffer)(int scanline)
{
    return (uint16_t *)(FRAMEBUFFER + scanline * (frameSize & 0xFFFF) * 2);
}

void hstx_setScanLines(int enable)
{
    (void)enable;
}

void hstx_setScanLineType(int type)
{
    (void)type;
}

void hstx_setAspectRatio87(int enable)
{
    if (ar87 == (enable != 0))
        return;
    ar87 = enable != 0;
    apply_view(false);
}

#if HSTX_CUSTOM_FRAME_SIZE
// The same sizes as the HDMI back-end takes, so an app sees the same answers.
bool hstx_setFrameSize(int width, int height)
{
    if (width <= 0 || height <= 0 || (width & 1) || width > HSTX_MAX_FRAME_WIDTH || height > 480 ||
        (uint32_t)width * (uint32_t)height * 2 > sizeof(FRAMEBUFFER))
        return false;
    if (width > 320 && (width % 6 || width * 5 / 3 > 640 || height * 2 > 480))
        return false;
    frameSize = (uint32_t)width | ((uint32_t)height << 16);
    frameStretch = false;
    apply_view(false);
    return true;
}
#if HSTX_MAX_FRAME_WIDTH > 320
bool hstx_setFrameSizeStretched(int width, int height)
{
    if (width <= 0 || height <= 0 || (width & 1) || width > HSTX_MAX_FRAME_WIDTH || height > 480 ||
        (uint32_t)width * (uint32_t)height * 2 > sizeof(FRAMEBUFFER) || (width / 6) * 10 + (width % 6) * 2 > 640)
        return false;
    frameSize = (uint32_t)width | ((uint32_t)height << 16);
    frameStretch = true;
    apply_view(false);
    return true;
}
#endif
#endif

#if HSTX_ZOOM
// The window gets the shape it has on HDMI's 640x480, at half the size: hstx_zoom_words() is the
// width there in pixel pairs, which is the width here in pixels. So 3x is 1.5x (160x144 at
// 240x216), 10/3 is 5/3 (267x240), 5/2 is 5/4 (256x192 on the whole screen) and 15/7 is 15/14
// (256x224 at 274x240). The same windows are accepted as on HDMI, so an app sees the same answers.
bool hstx_setZoom(int mode, int x, int y, int w, int h)
{
    const bool known = mode == HSTX_ZOOM_3X || mode == HSTX_ZOOM_10_3 || (HSTX_ZOOM_WITH_5_2 && mode == HSTX_ZOOM_5_2) ||
                       (HSTX_ZOOM_WITH_15_7 && mode == HSTX_ZOOM_15_7);
    if (mode == HSTX_ZOOM_OFF || !known || x < 0 || y < 0 || w <= 0 || h <= 0 || (x & 1) || (w & 1) || x + w > 320 ||
        y + h > 240 || hstx_zoom_words((uint32_t)mode, (uint32_t)w) > 320 || hstx_zoom_lines((uint32_t)mode, (uint32_t)h) > 480)
    {
        if (zoom_mode != HSTX_ZOOM_OFF)
        {
            zoom_mode = HSTX_ZOOM_OFF;
            apply_view(false);
        }
        return mode == HSTX_ZOOM_OFF;
    }
    zoom_win = (lcd_rect_t){(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h};
    zoom_w = (int16_t)hstx_zoom_words((uint32_t)mode, (uint32_t)w);
    zoom_h = (int16_t)(hstx_zoom_lines((uint32_t)mode, (uint32_t)h) / 2);
    zoom_mode = mode;
    apply_view(false);
    return true;
}

void lcd_video_around_changed(void)
{
    if (zoom_mode != HSTX_ZOOM_OFF)
        apply_view(false);
}

bool hstx_zoomArea(int *x0, int *y0, int *x1, int *y1)
{
    *x0 = (320 - zoom_w) / 2;
    *y0 = (240 - zoom_h) / 2;
    *x1 = *x0 + zoom_w;
    *y1 = *y0 + zoom_h;
    return zoom_mode != HSTX_ZOOM_OFF;
}
#endif

void __not_in_flash_func(hstx_vsync_callbackfunc)(void)
{
    HSTX_vblank = true;
}

// The HDMI scan line callback, for code that hands lines back to it (flashstore.cpp). The LCD
// has no scan lines: nothing to do.
void __not_in_flash_func(scanline_callbackfunc)(uint32_t v_scanline, uint32_t active_line, uint32_t *buff)
{
    (void)v_scanline;
    (void)active_line;
    (void)buff;
}

// core1 boot stack: as hstx.c
#if HSTX_CORE1_STACK_IN_SCRATCH_X
extern uint32_t __StackOneBottom[];
extern uint32_t __StackOneTop[];

void *hstx_default_core1_stack(size_t *out_bytes)
{
    if (out_bytes)
        *out_bytes = (size_t)((uintptr_t)__StackOneTop - (uintptr_t)__StackOneBottom);
    return __StackOneBottom;
}
#else
static uint32_t core1_stack[1024] __attribute__((aligned(8)));

void *hstx_default_core1_stack(size_t *out_bytes)
{
    if (out_bytes)
        *out_bytes = sizeof(core1_stack);
    return core1_stack;
}
#endif

// The 60 Hz tick, in an interrupt on core1.
static void __not_in_flash_func(on_tick)(bool start)
{
    if (start)
    {
        video_frame_count++;
        HSTX_vblank = true;
        // the frames of display_frame_begin() have stopped: continuous sends again
        if (frame_mode && video_frame_count - frame_last > FRAME_HOLD_TICKS)
        {
            frame_mode = false;
            if (!sync_on)
                lcd_scan_set_mode(LCD_SCAN_CONTINUOUS);
        }
        const video_output_vsync_cb_t cb = vsync_cb;
        if (cb)
            cb();
        __sev();
    }
    else
        HSTX_vblank = false;
}

static void core1_setup(void)
{
    lcd_tick_start(on_tick, LCD_VBLANK_US);
    lcd_scan_core_start(LCD_DMA_CHANNEL);
}

void __not_in_flash_func(video_output_core1_run)(void)
{
    core1_setup();
    while (true)
    {
        const video_output_task_fn task = background_task;
        if (task)
            task();
        else
            __wfe();
    }
}

void hstx_init(bool dviOnly)
{
    dvi_mode = dviOnly;
    if (core1_running)
        return;
    if (!panel_up)
    {
        const ili9341_config_t c = {
            .spi = LCD_SPI,
            .pin_sck = LCD_PIN_SCK,
            .pin_mosi = LCD_PIN_MOSI,
            .pin_miso = LCD_PIN_MISO,
            .pin_cs = LCD_PIN_CS,
            .pin_dc = LCD_PIN_DC,
            .pin_rst = LCD_PIN_RST,
            .pin_bl = LCD_PIN_BL,
            .pin_hold_high = LCD_PIN_HOLD_HIGH,
            .write_hz = LCD_SPI_MAX_HZ,
            .read_hz = LCD_SPI_READ_HZ,
            .spi_mode = LCD_SPI_MODE,
            .flip_x = LCD_FLIP_X,
            .flip_y = LCD_FLIP_Y,
        };
        ili9341_init(&c, LCD_FRAME_MHZ);
        lcd_scan_init();
        panel_up = true;
        apply_view(false);
    }
    size_t stack_bytes;
    uint32_t *stack = (uint32_t *)hstx_default_core1_stack(&stack_bytes);
    multicore_launch_core1_with_stack(video_output_core1_run, stack, stack_bytes);
    core1_running = true;
    printf("LCD initialized (" LCD_PANEL_NAME ", %lu Hz SPI).\n",
           (unsigned long)ili9341_get_info()->write_hz);
}

#if LCD_ST7789
void lcd_video_set_invert(bool on)
{
    // the command goes out between two sends
    const bool paused = core1_running && lcd_scan_pause();
    ili9341_set_invert(on);
    if (paused)
        lcd_scan_resume();
}

bool lcd_video_get_invert(void)
{
    return ili9341_get_invert();
}
#endif

void hstx_restart_core1(uint32_t *new_stack, size_t new_stack_bytes)
{
    lcd_scan_halt(true);
    multicore_reset_core1();
    lcd_scan_halt(false);
    multicore_launch_core1_with_stack(video_output_core1_run, new_stack, new_stack_bytes);
}

// ---------------------------------------------------------------------------------------------
// video_output.h

void video_output_init(uint16_t width, uint16_t height)
{
    frame_width = width;
    frame_height = height;
}

void video_output_stop(void)
{
    if (core1_running)
        lcd_scan_halt(true);
}

void video_output_set_scanline_callback(video_output_scanline_cb_t cb)
{
    scanline_cb = cb;
}

void video_output_set_vsync_callback(video_output_vsync_cb_t cb)
{
    vsync_cb = cb;
}

void video_output_set_background_task(video_output_task_fn task)
{
    background_task = task;
    __sev();
}

bool video_output_get_dvi_mode(void)
{
    return dvi_mode;
}

void video_output_set_dvi_mode(bool enabled)
{
    dvi_mode = enabled;
}

void video_output_request_resync(void)
{
}

int get_video_output_resync_count(void)
{
    return 0;
}
#endif
