// RP2040 LCD back-end (FRENS_LCD_LINES). See lcd_lines.h.
//
// Two single-producer, single-consumer rings of buffer pointers connect the cores: the free ring
// (core1 returns, core0 takes) and the line ring (core0 queues, core1 sends). They hold
// LCD_N_LINE_BUFFERS entries each, as many as there are buffers, so neither can overflow. No
// locks, no copies of the rings.
//
// Core1 opens a window on the panel at the start of each frame (rows y..239), and again when a
// row was skipped or after a bus hand-over; the lines that follow are written into it back to
// back. In the original view the DMA reads the app's buffer itself, which goes back to the free
// ring when the DMA is done. The 8:7 and full-width views are scaled into one of two scratch
// lines while the previous line is still being sent; the app's buffer goes back at once.
//
// The panel comes from lcd_panel.h. On the Pico-Eval-Board's ILI9488 (480x320, RGB565) every
// line is converted into a scratch line, the picture sits in the middle of the panel, margin rows
// are not sent (they are black since the last clear), and a frame takes longer than a tick: each
// frame then sends only its even or its odd rows (lcd_lines_slow_mode), so the app keeps its 60
// frames a second.
#include "lcd_lines.h"
#include "lcd_panel.h"
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/sync.h"
#include "hardware/regs/spi.h"
#include "pwm_audio.h"
#include "external_audio.h"
#if PICO_FATFS_BUS_HOOKS
#include "tf_card.h"
#endif

#define W LCD_LINES_WIDTH
#define H LCD_LINES_HEIGHT
#define NB LCD_N_LINE_BUFFERS
// the picture's place on the panel
#define PIC_X0 ((PANEL_WIDTH - W) / 2)
#define PIC_Y0 ((PANEL_HEIGHT - H) / 2)
// Margin rows: sent as black lines (0), or not at all (1: the screen keeps the black of its clear)
#define SKIP_MARGINS PANEL_RGB565
#if NB < 2 || (NB & (NB - 1))
#error "LCD_N_LINE_BUFFERS must be a power of two, 2 or more"
#endif

// 60.000 Hz: three ticks are 50000 us
#define TICK_US 16666
#define TICK_FRAC_EXTRA 2 // us added on every third tick

// ---------------------------------------------------------------------------------------------
// shared between the cores

// Each line has room for a few pixels more than the screen: an app that writes a little past
// pixel 319 (harmless on DVI, whose lines are 640 wide) then hits this guard and not the next
// line or the panel driver's settings. The first guard word is a check value: lcd_lines_get()
// sets it, lcd_lines_put() counts a line whose check value was overwritten (stats.overruns).
#define GUARD 8
#define GUARD_CHECK 0xF00Du // not an RGB444 value: those leave the top four bits clear
static uint16_t bufs[NB][W + GUARD] __attribute__((aligned(4)));
static uint16_t *volatile free_ring[NB];
static volatile uint32_t free_in, free_out; // free_in: core1, free_out: core0
static uint16_t *volatile line_px[NB];
static volatile int16_t line_y[NB];
static volatile uint32_t line_in, line_out; // line_in: core0, line_out: core1

volatile uint32_t lcd_lines_frame_counter;
lcd_lines_stats_t lcd_lines_stats; // not static: the probe finds it by name

static volatile uint8_t view_req;
static volatile uint16_t zoom_x0_req, zoom_sw_req = 1, zoom_dw_req = 1; // lcd_lines_set_zoom()
static volatile uint32_t zoom_step_req = 1u << 16;
static volatile int16_t margin_top_req, margin_bottom_req;

static volatile bool engine_running; // core1 has started

// A panel too slow for a whole frame a tick (the Pico-Eval-Board: 23.6 ms for 256x240 rows): the
// frames are thinned out so that the app, which waits for free line buffers, keeps its 60 frames
// a second. The modes:
//   1 every other frame whole: 30 clean frames a second. The app is held up while one is sent and
//     must make the next one in the rest of the two ticks: on the board only the 256-column view
//     keeps up, and only with a light game.
//   2 the top half of one frame, the bottom half of the next
//   3 the even rows of one frame, the odd rows of the next: 60 frames a second, half the bus time,
//     spread over the frame. On the board every view keeps up, and no combing shows.
// The probe may change it at run time.
#ifndef LCD_LINES_SLOW_MODE
#define LCD_LINES_SLOW_MODE 3
#endif
volatile uint8_t lcd_lines_slow_mode = LCD_LINES_SLOW_MODE;
#if LCD_ST7789
#ifndef LCD_INVERT_COLORS
#define LCD_INVERT_COLORS 0
#endif
static volatile bool invert_want = LCD_INVERT_COLORS; // lcd_video_set_invert()
#endif
#if PICO_FATFS_BUS_HOOKS
static bool sd_shared;                          // set by lcd_lines_init() only
static volatile bool bus_req, bus_granted;      // core0 wants the bus / core1 has let it go
static uint32_t sd_cr0, sd_cpsr;                // the SD driver's bus set-up (core0)
#endif

// ---------------------------------------------------------------------------------------------
// core1 only

static spi_hw_t *spi_regs;
static int dma_chan = -1;
static dma_channel_config dma_line_cfg, dma_fill_cfg;
static uint16_t *dma_app_buf; // the app's buffer the running DMA reads; back to the free ring after it
static uint16_t scratch[2][W] __attribute__((aligned(4)));
static uint8_t scratch_next;
static uint16_t zero_line[W] __attribute__((aligned(4))); // black

static uint32_t next_tick_us;
static uint8_t tick_frac;
static uint32_t frame_tick;
static int last_y = H;   // row sent last; H: a new frame comes next
static int next_row = -1; // row the open window writes next; -1: no window open
static uint8_t view_cur = 0xFF;
static int16_t top_cur = -1, bottom_cur = -1;
static uint16_t win_x0, win_x1, win_w;
static uint16_t zoom_x0, zoom_sw, zoom_dw; // LCD_LINES_VIEW_ZOOM, as applied
static uint32_t zoom_step;                 // source columns per output column, 16.16
static uint32_t t_frame_start, t_last_line;
static bool slow;            // the view's frame does not fit a tick
static uint32_t word_ns;     // one pixel on the panel's bus (0: fast enough for every frame)
static volatile uint8_t menu_depth; // menus open (lcd_lines_menu_enter): they use all 320 columns
static uint32_t frame_seq;   // frames started
static uint8_t frame_mode;   // this frame: 0 every row, else lcd_lines_slow_mode
static uint8_t frame_phase;  // this frame: 0 or 1 (which frame, half or rows)
static uint32_t tick_seen_us; // when tick_poll() saw the last tick
#if LCD_ST7789
static bool invert_sent; // what the panel was told last
#endif

#if LCD_ST7789
// Phase lock (ST7789 with MISO, see frame_sync()). The panel refreshes its own frames, column
// by column, while the rows of a frame are written; where the two meet is the seam. Started at
// the same refresh position every frame, the seam stays in one place instead of drifting
// through the picture. The tick keeps the 60.000 Hz of the game (and its sound); the panel is
// made to follow it: each frame lengthens or shortens its next refresh by a line or more
// through the front porch.
#ifndef LCD_LINES_SCAN_TARGET
#define LCD_LINES_SCAN_TARGET 25 // the panel's scan line when a frame starts; sets where the seam lies
#endif
volatile int16_t lcd_lines_scan_target = LCD_LINES_SCAN_TARGET; // not static: the probe may tune it
static ili9341_porch_lock_t plock;
static int lock_half; // plock.lines_mid / 2
static uint8_t fpa_sent;
static uint8_t check_countdown;
#endif

static __force_inline void tick_poll(void)
{
    const uint32_t now = time_us_32();
    if ((int32_t)(now - next_tick_us) >= 0)
    {
        tick_seen_us = now;
        lcd_lines_frame_counter++;
        next_tick_us += TICK_US;
        if (++tick_frac == 3)
        {
            tick_frac = 0;
            next_tick_us += TICK_FRAC_EXTRA;
        }
        if ((int32_t)(now - next_tick_us) > 4 * TICK_US)
            next_tick_us = now + TICK_US; // held up for long: start counting again from now
    }
}

static __force_inline void free_put(uint16_t *p)
{
    free_ring[free_in & (NB - 1)] = p;
    __compiler_memory_barrier();
    free_in = free_in + 1;
}

// Wait for the running DMA, then give its buffer back. The bus may still be shifting out the
// last pixels: ili9341_end_window() waits for that.
static void __not_in_flash_func(dma_finish)(void)
{
    while (dma_channel_is_busy(dma_chan))
        tick_poll();
    if (dma_app_buf)
    {
        free_put(dma_app_buf);
        dma_app_buf = NULL;
    }
}

// A window in picture rows and columns
static void __not_in_flash_func(open_window)(int y0, int y1, int x0, int x1)
{
    panel_end_window();
    panel_begin_window((uint16_t)(y0 + PIC_Y0), (uint16_t)(y1 + PIC_Y0), (uint16_t)(x0 + PIC_X0),
                       (uint16_t)(x1 + PIC_X0)); // rows, columns
    lcd_lines_stats.windows++;
}

// The whole panel black, by one DMA from a single black pixel.
static void __not_in_flash_func(paint_black)(void)
{
    dma_finish();
    panel_end_window();
    panel_begin_window(0, PANEL_HEIGHT - 1, 0, PANEL_WIDTH - 1);
    lcd_lines_stats.windows++;
    dma_channel_set_config(dma_chan, &dma_fill_cfg, false);
    dma_channel_set_read_addr(dma_chan, zero_line, false);
    dma_channel_set_trans_count(dma_chan, PANEL_WIDTH * PANEL_HEIGHT, true);
    while (dma_channel_is_busy(dma_chan))
        tick_poll();
    dma_channel_set_config(dma_chan, &dma_line_cfg, false);
    next_row = -1;
    lcd_lines_stats.clears++;
}

// 8:7: columns 34..285 (252 pixels) across 288, one pixel of every 7 doubled.
static void __not_in_flash_func(scale_8_7)(const uint16_t *s, uint16_t *d)
{
    s += 34;
    for (int g = 0; g < 36; g++)
    {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[2];
        d[3] = s[3];
        d[4] = s[3];
        d[5] = s[4];
        d[6] = s[5];
        d[7] = s[6];
        s += 7;
        d += 8;
    }
}

// Full width: columns 32..287 (256 pixels) across 320, one pixel of every 4 doubled.
static void __not_in_flash_func(scale_full)(const uint16_t *s, uint16_t *d)
{
    s += 32;
    for (int g = 0; g < 64; g++)
    {
        d[0] = s[0];
        d[1] = s[1];
        d[2] = s[1];
        d[3] = s[2];
        d[4] = s[3];
        s += 4;
        d += 5;
    }
}

// LCD_LINES_VIEW_ZOOM: zoom_sw columns from zoom_x0 across zoom_dw.
static void __not_in_flash_func(scale_zoom)(const uint16_t *s, uint16_t *d)
{
    s += zoom_x0;
    const uint32_t step = zoom_step;
    uint32_t pos = 0;
    for (int i = 0; i < zoom_dw; i++)
    {
        d[i] = s[pos >> 16];
        pos += step;
    }
}

#if PANEL_RGB565
// RGB444 (0x0RGB) to RGB565, each channel's top bits repeated below it (0xF -> 31 and 63).
static void __not_in_flash_func(to_565)(const uint16_t *s, uint16_t *d, int n)
{
    for (int i = 0; i < n; i++)
    {
        const uint32_t c = s[i];
        d[i] = (uint16_t)((c & 0xF00) << 4 | (c & 0x800) |                  // red: bits 15..11
                          (c & 0x0F0) << 3 | (c & 0x0C0) >> 1 |             // green: bits 10..5
                          (c & 0x00F) << 1 | (c & 0x008) >> 3);             // blue: bits 4..0
    }
}
#endif

#if PICO_FATFS_BUS_HOOKS
// Core0 wants the bus for the SD card: let it go between two lines, wait, take it back.
static void __not_in_flash_func(hand_over)(void)
{
    dma_finish();
    panel_end_window(); // bus idle, CS high, receive FIFO emptied
    next_row = -1;
    bus_granted = true;
    while (bus_req)
        tick_poll();
    panel_bus_restore();
    lcd_lines_stats.handovers++;
    bus_granted = false;
}
#define CHECK_BUS()      \
    do                   \
    {                    \
        if (bus_req)     \
            hand_over(); \
    } while (0)
#else
#define CHECK_BUS() \
    do              \
    {               \
    } while (0)
#endif

#if LCD_ST7789
// The panel lost its set-up (a dip in its supply resets it, the screen is then lit white): set
// it up again, then send everything the engine had told it once more.
static void __not_in_flash_func(recover)(void)
{
    int32_t wait;
    for (int step = 0; (wait = ili9341_recover_step(step)) >= 0; step++)
    {
        const uint32_t t0 = time_us_32();
        while ((int32_t)(time_us_32() - t0) < wait)
        {
            tick_poll();
            CHECK_BUS();
        }
    }
    invert_sent = !invert_want; // INVON/INVOFF again
    view_cur = 0xFF;            // a black screen and the window again
    fpa_sent = 0;               // the lock's front porch again
    next_row = -1;
    lcd_lines_stats.recoveries++;
}

// Once a frame, before its first line, with the bus in hand: the phase lock, and about once a
// second a check that the panel still runs. Leaves no window open.
static void __not_in_flash_func(frame_sync)(void)
{
    if (!plock.ok)
        return;
    dma_finish();
    ili9341_end_window();
    next_row = -1;
    if (++check_countdown >= 60)
    {
        check_countdown = 0;
        if (!ili9341_panel_ok(NULL))
        {
            recover();
            return;
        }
    }
    // Only a frame that starts on its tick tells the phase; one the app delivered late does not.
    if (time_us_32() - tick_seen_us > 200)
        return;
    // The first read after a frame's pixels answers a wrong line (seen on the board: 307 where
    // the reads after it gave 300, 300, 301, ...): it is thrown away. Then two reads a few us
    // apart must agree: the panel now and then answers 0 or 1 mid-frame.
    (void)ili9341_get_scanline(NULL);
    const int a = ili9341_get_scanline(NULL);
    const int b = ili9341_get_scanline(NULL);
    if (a < 2 || b < a || b - a > 2)
    {
        lcd_lines_stats.lock_bad++;
        return;
    }
    int e = a - lcd_lines_scan_target; // > 0: the panel is ahead of the tick
    if (e > lock_half)
        e -= plock.lines_mid;
    else if (e < -lock_half)
        e += plock.lines_mid;
    lcd_lines_stats.lock_err = e;
    // A panel ahead gets a longer frame. Half the error a frame: the new porch may come a
    // refresh late, and a full correction would then overshoot.
    int d = e / 2;
    if (d > plock.range)
        d = plock.range;
    else if (d < -(int)plock.range)
        d = -(int)plock.range;
    const uint8_t fpa = (uint8_t)(plock.fpa_mid + d);
    if (fpa != fpa_sent)
    {
        ili9341_set_front_porch(fpa);
        fpa_sent = fpa;
    }
}
#endif

// At the start of a frame: a new colour inversion; a new view or new margins, with a black screen.
static void __not_in_flash_func(apply_changes)(void)
{
#if LCD_ST7789
    const bool inv = invert_want;
    if (inv != invert_sent)
    {
        dma_finish();
        ili9341_end_window();
        ili9341_command(inv ? 0x21 : 0x20, NULL, 0); // INVON / INVOFF
        invert_sent = inv;
        next_row = -1;
    }
#endif
    uint8_t v = view_req;
    if ((v == LCD_LINES_VIEW_ORIGINAL_256 || v == LCD_LINES_VIEW_ZOOM) && menu_depth)
        v = LCD_LINES_VIEW_ORIGINAL; // a menu over the game: all of its columns
    const int16_t t = margin_top_req, b = margin_bottom_req;
    const uint16_t zx0 = zoom_x0_req, zsw = zoom_sw_req, zdw = zoom_dw_req;
    const bool zoom_same = v != LCD_LINES_VIEW_ZOOM || (zx0 == zoom_x0 && zsw == zoom_sw && zdw == zoom_dw);
    if (v == view_cur && t == top_cur && b == bottom_cur && zoom_same)
        return;
    view_cur = v;
    top_cur = t;
    bottom_cur = b;
    if (v == LCD_LINES_VIEW_ZOOM)
    {
        zoom_x0 = zx0;
        zoom_sw = zsw;
        zoom_dw = zdw;
        zoom_step = zoom_step_req; // computed on core0: the divider is in flash
        win_x0 = (uint16_t)((W - zdw) / 2);
        win_w = zdw;
    }
    else if (v == LCD_LINES_VIEW_8_7)
    {
        win_x0 = (W - 288) / 2;
        win_w = 288;
    }
    else if (v == LCD_LINES_VIEW_ORIGINAL_256)
    {
        win_x0 = 32;
        win_w = 256;
    }
    else
    {
        win_x0 = 0;
        win_w = W;
    }
    win_x1 = win_x0 + win_w - 1;
    // A frame's time on the bus, with a little room for the window commands: more than a tick
    // and the frames are thinned out.
    const uint32_t rows = SKIP_MARGINS ? (uint32_t)(H - t - b) : H;
    lcd_lines_stats.frame_bus_ns = rows * win_w * word_ns; // at most 76800 * a few hundred
    slow = lcd_lines_stats.frame_bus_ns > (TICK_US - 1500) * 1000u;
    paint_black();
}

// Whether row y of the running frame goes to the panel (slow panels: see lcd_lines_slow_mode).
static __force_inline bool row_shown(int y)
{
    switch (frame_mode)
    {
    case 0:
        return true;
    case 2:
        return (y < H / 2) == (frame_phase == 0);
    case 3:
        return (y & 1) == frame_phase;
    default:
        return frame_phase == 0;
    }
}

// The start of a frame: wait for its tick, then what the app changed and this frame's thinning.
static void __not_in_flash_func(begin_frame)(void)
{
    while (lcd_lines_frame_counter == frame_tick)
    {
        tick_poll();
        CHECK_BUS();
    }
    const uint32_t now_tick = lcd_lines_frame_counter;
    if (now_tick - frame_tick > 1 && lcd_lines_stats.frames)
        lcd_lines_stats.missed++;
    frame_tick = now_tick;
#if LCD_ST7789
    frame_sync();
#endif
    lcd_lines_stats.frame_us = t_last_line - t_frame_start;
    t_frame_start = time_us_32();
    lcd_lines_stats.frames++;
    apply_changes();
    next_row = -1; // a window from the frame's first row
    frame_seq++;
    frame_mode = slow ? lcd_lines_slow_mode : 0;
    frame_phase = (uint8_t)(frame_seq & 1);
    lcd_lines_stats.slow = frame_mode;
}

static __force_inline bool is_margin(int y)
{
    return y < top_cur || y >= H - bottom_cur;
}

// Whether row y of the running frame goes to the panel.
static __force_inline bool row_wanted(int y, bool margin)
{
    return row_shown(y) && !(SKIP_MARGINS && margin);
}

// Row y (0..H-1) to the panel: px, or black for a margin row. give_back: px is a buffer of the
// free ring, which gets it back once its pixels are read.
static void __not_in_flash_func(send_row)(uint16_t *px, int y, bool margin, bool give_back)
{
    const uint16_t *src;
    uint16_t *after = NULL; // the buffer to give back when the DMA has read it
    if (margin)
    {
        src = zero_line;
        if (give_back)
            free_put(px);
    }
    else if (view_cur == LCD_LINES_VIEW_8_7)
    {
        uint16_t *d = scratch[scratch_next];
        scratch_next ^= 1;
        scale_8_7(px, d);
        if (give_back)
            free_put(px);
#if PANEL_RGB565
        to_565(d, d, 288);
#endif
        src = d;
    }
    else if (view_cur == LCD_LINES_VIEW_ZOOM)
    {
        uint16_t *d = scratch[scratch_next];
        scratch_next ^= 1;
        scale_zoom(px, d);
        if (give_back)
            free_put(px);
#if PANEL_RGB565
        to_565(d, d, (int)win_w);
#endif
        src = d;
    }
    else if (view_cur == LCD_LINES_VIEW_FULL)
    {
        uint16_t *d = scratch[scratch_next];
        scratch_next ^= 1;
        scale_full(px, d);
        if (give_back)
            free_put(px);
#if PANEL_RGB565
        to_565(d, d, W);
#endif
        src = d;
    }
    else
    {
        const int x0 = view_cur == LCD_LINES_VIEW_ORIGINAL_256 ? 32 : 0;
#if PANEL_RGB565
        uint16_t *d = scratch[scratch_next];
        scratch_next ^= 1;
        to_565(px + x0, d, (int)win_w);
        if (give_back)
            free_put(px);
        src = d;
#else
        src = px + x0;
        if (give_back)
            after = px;
#endif
    }
    dma_finish();
    if (y != next_row)
        open_window(y, H - 1, win_x0, win_x1);
    dma_channel_set_read_addr(dma_chan, src, false);
    dma_channel_set_trans_count(dma_chan, win_w, true);
    dma_app_buf = after;
    next_row = y + 1;
    t_last_line = time_us_32();
    lcd_lines_stats.lines++;
}

// ---- pull mode (lcd_lines_set_fill) ----

static volatile lcd_lines_fill_t fill_req; // set by core0
static volatile bool fill_active;          // core1 calls the fill

// The frames from the app's fill, until it is withdrawn: core1 asks for each row it sends, into
// two of the free ring's buffers (core0 takes none meanwhile). Called with no pushed line pending.
static void __not_in_flash_func(pull_frames)(void)
{
    dma_finish();
    uint16_t *buf[2];
    for (int i = 0; i < 2; i++)
    {
        while (free_out == free_in)
        {
            tick_poll();
            CHECK_BUS();
        }
        buf[i] = free_ring[free_out & (NB - 1)];
        __compiler_memory_barrier();
        free_out = free_out + 1;
    }
    fill_active = true;
    int next = 0;
    while (fill_req)
    {
        while (lcd_lines_frame_counter == frame_tick && fill_req)
        {
            tick_poll();
            CHECK_BUS();
        }
        if (!fill_req)
            break;
        begin_frame();
        for (int y = 0; y < H; y++)
        {
            tick_poll();
            CHECK_BUS();
            const lcd_lines_fill_t fn = fill_req;
            if (!fn)
                break; // withdrawn: stop within a row
            const bool margin = is_margin(y);
            if (!row_wanted(y, margin))
            {
                lcd_lines_stats.skipped++;
                continue;
            }
            uint16_t *px = NULL;
            if (!margin)
            {
                // two buffers in turn: the DMA may still read the other one
                px = buf[next];
                next ^= 1;
                fn(y, px);
            }
            send_row(px, y, margin, false);
        }
    }
    dma_finish();
    free_put(buf[0]);
    free_put(buf[1]);
    last_y = H; // a pushed line after this begins a new frame
    __compiler_memory_barrier();
    fill_active = false;
}

void __not_in_flash_func(lcd_lines_core1_main)(void)
{
    panel_bus_restore(); // the SD driver may have had the bus since lcd_lines_init()
    next_tick_us = time_us_32() + TICK_US;
    engine_running = true;
    for (;;)
    {
        tick_poll();
        CHECK_BUS();
        if (line_out == line_in)
        {
            if (fill_req)
            {
                pull_frames();
                continue;
            }
            // idle: give the buffer back as soon as its DMA is done
            if (dma_app_buf && !dma_channel_is_busy(dma_chan))
            {
                free_put(dma_app_buf);
                dma_app_buf = NULL;
            }
            continue;
        }
        const uint32_t slot = line_out & (NB - 1);
        uint16_t *const px = line_px[slot];
        const int y = line_y[slot];

        if (y <= last_y)
            begin_frame(); // a new frame: its first line waits for the tick
        __compiler_memory_barrier();
        line_out = line_out + 1;
        last_y = y;

        if (y < 0 || y >= H)
        {
            free_put(px); // not a row of the screen
            continue;
        }
        const bool margin = is_margin(y);
        if (!row_wanted(y, margin))
        {
            free_put(px); // a row this frame leaves out
            lcd_lines_stats.skipped++;
            continue;
        }
        send_row(px, y, margin, true);
    }
}

// ---------------------------------------------------------------------------------------------
// core0

uint16_t *__not_in_flash_func(lcd_lines_get)(void)
{
    while (free_out == free_in)
        tight_loop_contents();
    uint16_t *p = free_ring[free_out & (NB - 1)];
    __compiler_memory_barrier();
    free_out = free_out + 1;
    p[W] = GUARD_CHECK;
    return p;
}

void lcd_lines_set_fill(lcd_lines_fill_t fill)
{
    fill_req = fill;
}

bool lcd_lines_fill_active(void)
{
    return fill_active;
}

void lcd_lines_menu_enter(void)
{
    if (menu_depth < 255)
        menu_depth = menu_depth + 1;
}

void lcd_lines_menu_leave(void)
{
    if (menu_depth)
        menu_depth = menu_depth - 1;
}

void __not_in_flash_func(lcd_lines_put)(int y, uint16_t *px)
{
    if (px[W] != GUARD_CHECK)
        lcd_lines_stats.overruns++;
    const uint32_t slot = line_in & (NB - 1);
    line_px[slot] = px;
    line_y[slot] = (int16_t)y;
    __compiler_memory_barrier();
    line_in = line_in + 1;
}

void lcd_lines_set_margins(int top, int bottom)
{
    margin_top_req = (int16_t)top;
    margin_bottom_req = (int16_t)bottom;
}

void lcd_lines_get_margins(int *top, int *bottom)
{
    *top = margin_top_req;
    *bottom = margin_bottom_req;
}

void lcd_lines_set_view(lcd_lines_view_t view)
{
    view_req = (uint8_t)view;
}

void lcd_lines_set_zoom(int src_x0, int src_w, int dst_w)
{
    if (src_x0 < 0 || src_w < 1 || src_x0 + src_w > W || dst_w < 1 || dst_w > W)
        return;
    // three halfwords: core1 takes them at a frame start, so set them before the view
    zoom_step_req = ((uint32_t)src_w << 16) / (uint32_t)dst_w; // the last column stays within the source
    zoom_x0_req = (uint16_t)src_x0;
    zoom_sw_req = (uint16_t)src_w;
    zoom_dw_req = (uint16_t)dst_w;
}

void lcd_lines_get_stats(lcd_lines_stats_t *st)
{
    *st = lcd_lines_stats;
}

#if LCD_ST7789
void lcd_video_set_invert(bool on)
{
    invert_want = on;
    if (!engine_running)
        ili9341_set_invert(on); // stored for ili9341_init(), or sent at once while core0 has the bus
}

bool lcd_video_get_invert(void)
{
    return invert_want;
}
#endif

// ---- audio ----

#if USE_I2S_AUDIO
// The I2S output, when it runs: the RP2040 menu frees its ring (EXT_AUDIO_DISABLE). The pico-extras
// driver drops samples by itself then.
#if USE_PICO_EXTRAS_I2S
#define I2S_RUNNING() true
#else
#define I2S_RUNNING() audio_i2s_active()
#endif
#endif

#if !PWM_AUDIO_IS_ENABLED && !USE_I2S_AUDIO
static uint32_t audio_rate = 44100, audio_cap = 256;
static uint32_t audio_level, audio_acc, audio_t;

// The samples a real output would have played since the last call.
static void audio_drain(void)
{
    const uint32_t now = time_us_32();
    const uint32_t dt = now - audio_t;
    audio_t = now;
    if (dt > 50000)
    {
        audio_level = 0;
        audio_acc = 0;
        return;
    }
    audio_acc += dt * audio_rate;
    const uint32_t n = audio_acc / 1000000u;
    audio_acc -= n * 1000000u;
    audio_level = n >= audio_level ? 0 : audio_level - n;
}
#endif

int __not_in_flash_func(lcd_lines_audio_free)(void)
{
#if PWM_AUDIO_IS_ENABLED
    const int f = (int)PWM_AUDIO_RING_FRAMES - 1 - (int)pwm_audio_queued_frames();
    return f > 0 ? f : 0;
#elif USE_I2S_AUDIO
    if (!I2S_RUNNING())
        return 0;
    return EXT_AUDIO_GET_FREE(); // the board's DAC (Pico-Eval-Board)
#else
    audio_drain();
    return (int)(audio_cap - audio_level);
#endif
}

int lcd_lines_audio_level(void)
{
#if PWM_AUDIO_IS_ENABLED
    return (int)pwm_audio_queued_frames();
#elif USE_I2S_AUDIO
    if (!I2S_RUNNING())
        return 0;
    return (int)I2S_AUDIO_RING_SIZE - 1 - EXT_AUDIO_GET_FREE();
#else
    audio_drain();
    return (int)audio_level;
#endif
}

int lcd_lines_audio_target(void)
{
#if PWM_AUDIO_IS_ENABLED
    return (int)PWM_AUDIO_TARGET_FRAMES;
#elif USE_I2S_AUDIO
    return (int)I2S_AUDIO_RING_SIZE / 2;
#else
    return (int)audio_cap / 2;
#endif
}

void __not_in_flash_func(lcd_lines_audio_push)(int left, int right)
{
#if PWM_AUDIO_IS_ENABLED
    pwm_audio_push(left, right);
#elif USE_I2S_AUDIO
    if (I2S_RUNNING())
        EXT_AUDIO_ENQUEUE_SAMPLE(left, right);
#else
    (void)left;
    (void)right;
    if (audio_level < audio_cap)
        audio_level++;
#endif
}

// ---- bus hand-over for the SD card (pico_fatfs) ----

#if PICO_FATFS_BUS_HOOKS
void pico_fatfs_bus_acquire(void)
{
    if (!sd_shared)
        return;
    if (engine_running)
    {
        bus_req = true;
        while (!bus_granted)
            tight_loop_contents();
    }
    // the SD driver's own set-up, as it left it
    spi_regs->cr1 = 0;
    spi_regs->dmacr = 0;
    spi_regs->cpsr = sd_cpsr;
    spi_regs->cr0 = sd_cr0;
    spi_regs->cr1 = SPI_SSPCR1_SSE_BITS;
    while (spi_regs->sr & SPI_SSPSR_RNE_BITS)
        (void)spi_regs->dr;
    spi_regs->icr = SPI_SSPICR_RORIC_BITS;
}

void pico_fatfs_bus_release(void)
{
    if (!sd_shared)
        return;
    sd_cr0 = spi_regs->cr0; // it may have changed its clock
    sd_cpsr = spi_regs->cpsr;
    if (engine_running)
    {
        bus_req = false;
        while (bus_granted)
            tight_loop_contents();
    }
}
#endif

bool lcd_lines_init(const lcd_lines_config_t *cfg)
{
    spi_regs = spi_get_hw(cfg->panel.spi);
#if PICO_FATFS_BUS_HOOKS
    sd_shared = cfg->sd_on_bus;
    if (sd_shared)
    {
        // what the SD driver set up; ili9341_init() resets the SPI block
        sd_cr0 = spi_regs->cr0;
        sd_cpsr = spi_regs->cpsr;
    }
#endif
    margin_top_req = (int16_t)cfg->margin_top;
    margin_bottom_req = (int16_t)cfg->margin_bottom;
#if !PWM_AUDIO_IS_ENABLED && !USE_I2S_AUDIO
    if (cfg->audio_rate)
        audio_rate = cfg->audio_rate;
    if (cfg->audio_samples)
        audio_cap = cfg->audio_samples;
    audio_t = time_us_32();
#endif

    const bool ok = panel_init(&cfg->panel);
    word_ns = panel_word_ps() / 1000u;
    lcd_lines_stats.panel_ok = ok;
#if LCD_ST7789
    invert_sent = ili9341_get_invert(); // what ili9341_init() sent; core1 compares with invert_want
    // the phase lock, when the panel's scan line can be read and its front porch steers it
    if (ok && ili9341_porch_lock_init(50000000u / 3u, &plock))
    {
        lock_half = plock.lines_mid >> 1;
        fpa_sent = plock.fpa_mid;
        lcd_lines_stats.lock_on = 1;
        printf("LCD: phase lock on, the panel's scan line %d when a frame starts\n", lcd_lines_scan_target);
    }
#endif
#if PICO_FATFS_BUS_HOOKS
    // The card needs its pull-up on MISO (pico_fatfs sets it, ili9341_init() turns it off)
    if (sd_shared && cfg->panel.pin_miso >= 0)
        gpio_pull_up((uint)cfg->panel.pin_miso);
#endif

    for (int i = 0; i < NB; i++)
        free_ring[i] = bufs[i];
    free_out = 0;
    free_in = NB;
    line_in = line_out = 0;

    dma_chan = dma_claim_unused_channel(true);
    dma_line_cfg = dma_channel_get_default_config(dma_chan);
    channel_config_set_transfer_data_size(&dma_line_cfg, DMA_SIZE_16);
    channel_config_set_read_increment(&dma_line_cfg, true);
    channel_config_set_write_increment(&dma_line_cfg, false);
    channel_config_set_dreq(&dma_line_cfg, panel_tx_dreq());
    dma_fill_cfg = dma_line_cfg;
    channel_config_set_read_increment(&dma_fill_cfg, false);
    dma_channel_configure(dma_chan, &dma_line_cfg, panel_tx_fifo(), zero_line, 0, false);
    return ok;
}
