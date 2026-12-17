// ILI9341 SPI LCD, panel layer. See ili9341.h.
//
// The bus is driven at register level: the scan engine switches between 8-bit command bytes,
// 16-bit pixel frames and slow 8-bit reads many times a second, from an interrupt on core1, and
// the SDK's spi_* calls live in flash. Everything core1 calls runs from RAM, because the other
// core may be writing flash at that moment.
#include "ili9341.h"
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/clocks.h"
#include "hardware/pwm.h"
#include "hardware/regs/spi.h"

#ifndef ILI9341_LOG
#define ILI9341_LOG(...) printf(__VA_ARGS__)
#endif

// ILI9341 commands
#define CMD_SWRESET 0x01
#define CMD_RDDID 0x04 // ST7789: the 24-bit display ID, after a dummy bit
#define CMD_RDDPM 0x0A
#define CMD_RDCOLMOD 0x0C
#define CMD_SLPOUT 0x11
#define CMD_INVOFF 0x20
#define CMD_INVON 0x21
#define CMD_GAMSET 0x26
#define CMD_DISPON 0x29
#define CMD_CASET 0x2A
#define CMD_PASET 0x2B
#define CMD_RAMWR 0x2C
#define CMD_MADCTL 0x36
#define CMD_VSCRSADD 0x37
#define CMD_PIXFMT 0x3A
#define CMD_GETSCAN 0x45
#define CMD_PORCTRL 0xB2 // ST7789: back porch, front porch, ...
// ST7789 porches (Waveshare's values). The front porch also steers the refresh, see
// ili9341_porch_lock_init().
#define ST7789_BPA 0x0C
#define ST7789_FPA 0x0C
#define CMD_FRMCTR1 0xB1
#define CMD_PRCTR 0xB5
#define CMD_DFUNCTR 0xB6
#define CMD_RDID4 0xD3

#define MADCTL_MX 0x40
#define MADCTL_BGR 0x08

// Bits per pixel on the bus: 16 (RGB565) or 12 (RGB444, ST7789 only; the RP2040 line engine,
// drivers/pico_lcd/lcd_lines.c, sends PicoDVI's RGB444 lines as they are).
#ifndef LCD_PIXEL_BITS
#define LCD_PIXEL_BITS 16
#endif
#if LCD_PIXEL_BITS == 12
#define LCD_PIXFMT 0x53
#else
#define LCD_PIXFMT 0x55
#endif
// LCD_ROW_MAJOR 1: the panel is addressed in landscape rows (MADCTL MV=1, the value LCD_MADCTL
// from BoardConfigs.cmake): x is the column address (CASET, 0..319), y the row address
// (RASET, 0..239). For the line engine, which gets its frame row by row. 0: page by page, as
// the scan engine needs (see ili9341.h).
#ifndef LCD_ROW_MAJOR
#define LCD_ROW_MAJOR 0
#endif

// default porches (B5): VFP, VBP, HFP, HBP
#define PORCH_VFP 2
#define PORCH_VBP 2
#define PORCH_HFP 0x0A
#define PORCH_HBP 0x14
// start-up line clocks (B1 RTNA): 31 clocks = about 61 Hz with the default porches
#define RTNA_START 31

static ili9341_config_t cfg;
static ili9341_info_t info = {.scan_shift = -1};
#if LCD_ST7789
#ifndef LCD_INVERT_COLORS
#define LCD_INVERT_COLORS 0
#endif
static bool invert = LCD_INVERT_COLORS; // ili9341_set_invert()
#endif
static spi_hw_t *hw;
// precomputed bus set-ups: control register 0 and prescaler for each use
static uint32_t cr0_w8, cr0_w16, cr0_r8, cr0_slow8;
static uint32_t cpsr_w, cpsr_r, cpsr_slow;

// ---------------------------------------------------------------------------------------------
// bus primitives (RAM: called from the scan engine on core1)

static __force_inline void cs_low(void) { gpio_put(cfg.pin_cs, 0); }
static __force_inline void cs_high(void) { gpio_put(cfg.pin_cs, 1); }
static __force_inline void dc_cmd(void) { gpio_put(cfg.pin_dc, 0); }
static __force_inline void dc_data(void) { gpio_put(cfg.pin_dc, 1); }

static __force_inline void bus_wait_idle(void)
{
    while (hw->sr & SPI_SSPSR_BSY_BITS)
        ;
}

static __force_inline void bus_drain_rx(void)
{
    while (hw->sr & SPI_SSPSR_RNE_BITS)
        (void)hw->dr;
    hw->icr = SPI_SSPICR_RORIC_BITS;
}

// Switch frame size / clock. Only with the bus idle; CS may be low (no clock edge is made).
static void __not_in_flash_func(bus_set)(uint32_t cr0, uint32_t cpsr)
{
    hw->cr1 = 0; // SSE off
    hw->cpsr = cpsr;
    hw->cr0 = cr0;
    hw->cr1 = SPI_SSPCR1_SSE_BITS;
}

static void __not_in_flash_func(put_bytes)(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
    {
        while (!(hw->sr & SPI_SSPSR_TNF_BITS))
            ;
        hw->dr = p[i];
    }
    bus_wait_idle();
}

static void __not_in_flash_func(put_byte)(uint8_t b)
{
    put_bytes(&b, 1);
}

void __not_in_flash_func(ili9341_command)(uint8_t cmd, const uint8_t *data, size_t n)
{
    cs_low();
    dc_cmd();
    put_byte(cmd);
    dc_data();
    if (n)
        put_bytes(data, n);
    cs_high();
}

// A read at the read clock. *t_cmd: the time the command byte has gone out.
static void __not_in_flash_func(read_raw)(uint8_t cmd, uint8_t *out, size_t n, uint32_t *t_cmd)
{
    bus_set(cr0_r8, cpsr_r);
    bus_drain_rx();
    cs_low();
    dc_cmd();
    hw->dr = cmd;
    bus_wait_idle();
    if (t_cmd)
        *t_cmd = time_us_32();
    dc_data();
    bus_drain_rx();
    for (size_t i = 0; i < n; i++)
    {
        hw->dr = 0;
        while (!(hw->sr & SPI_SSPSR_RNE_BITS))
            ;
        out[i] = (uint8_t)hw->dr;
    }
    cs_high();
    bus_set(cr0_w8, cpsr_w);
}

void ili9341_read(uint8_t cmd, uint8_t *out, size_t n)
{
    read_raw(cmd, out, n, NULL);
}

// The 32 bits after a Get_Scanline command, big-endian.
static uint32_t __not_in_flash_func(read_scan_bits)(uint32_t *t_us)
{
    uint8_t b[4];
    read_raw(CMD_GETSCAN, b, 4, t_us);
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

int __not_in_flash_func(ili9341_get_scanline)(uint32_t *t_us)
{
    if (info.scan_shift < 0)
        return -1;
    uint32_t t;
    uint32_t v = (read_scan_bits(&t) << info.scan_shift) >> 16;
    if (t_us)
        *t_us = t;
    if (info.lines ? v >= info.lines : v > 1023)
        return -1; // a bad read
    return (int)v;
}

#if LCD_ST7789
// Bus in command mode (outside a window). The other porch bytes stay as the init sequence set them.
void __not_in_flash_func(ili9341_set_front_porch)(uint8_t fpa)
{
    uint8_t b[5];
    b[0] = ST7789_BPA;
    b[1] = fpa;
    b[2] = 0x00;
    b[3] = 0x33;
    b[4] = 0x33;
    ili9341_command(CMD_PORCTRL, b, 5);
}
#endif

void __not_in_flash_func(ili9341_begin_window)(uint16_t page0, uint16_t page1, uint16_t col0, uint16_t col1)
{
    const uint8_t ca[4] = {(uint8_t)(col0 >> 8), (uint8_t)col0, (uint8_t)(col1 >> 8), (uint8_t)col1};
    const uint8_t pa[4] = {(uint8_t)(page0 >> 8), (uint8_t)page0, (uint8_t)(page1 >> 8), (uint8_t)page1};
    cs_low();
    dc_cmd();
    put_byte(CMD_CASET);
    dc_data();
    put_bytes(ca, 4);
    dc_cmd();
    put_byte(CMD_PASET);
    dc_data();
    put_bytes(pa, 4);
    dc_cmd();
    put_byte(CMD_RAMWR);
    dc_data();
    bus_set(cr0_w16, cpsr_w);
    hw->dmacr = SPI_SSPDMACR_TXDMAE_BITS;
}

void __not_in_flash_func(ili9341_end_window)(void)
{
    bus_wait_idle();
    hw->dmacr = 0;
    cs_high();
    bus_set(cr0_w8, cpsr_w);
    bus_drain_rx();
}

void __not_in_flash_func(ili9341_bus_restore)(void)
{
    bus_wait_idle();
    hw->dmacr = 0;
    bus_set(cr0_w8, cpsr_w);
    bus_drain_rx();
}

volatile void *ili9341_tx_fifo(void)
{
    return &hw->dr;
}

uint ili9341_tx_dreq(void)
{
    return spi_get_dreq(cfg.spi, true);
}

// ---------------------------------------------------------------------------------------------
// set-up (flash)

// clk / (cpsr * (scr + 1)) <= hz, cpsr even 2..254, scr 0..255
static uint32_t make_divisor(uint32_t clk, uint32_t hz, uint32_t *cpsr, uint32_t *scr)
{
    uint32_t total = (clk + hz - 1) / hz;
    if (total < 2)
        total = 2;
    uint32_t c = 2;
    while (total > c * 256 && c < 254)
        c += 2;
    uint32_t s = (total + c - 1) / c;
    if (s < 1)
        s = 1;
    if (s > 256)
        s = 256;
    *cpsr = c;
    *scr = s - 1;
    return clk / (c * s);
}

static uint32_t make_cr0(uint32_t bits, uint32_t scr, uint32_t mode)
{
    uint32_t cr0 = (scr << SPI_SSPCR0_SCR_LSB) | ((bits - 1) << SPI_SSPCR0_DSS_LSB);
    if (mode & 2)
        cr0 |= SPI_SSPCR0_SPO_BITS;
    if (mode & 1)
        cr0 |= SPI_SSPCR0_SPH_BITS;
    return cr0;
}

static void setup_clocks(void)
{
    const uint32_t clk = clock_get_hz(clk_peri);
    uint32_t scr;
    info.write_hz = make_divisor(clk, cfg.write_hz, &cpsr_w, &scr);
    cr0_w8 = make_cr0(8, scr, cfg.spi_mode);
    cr0_w16 = make_cr0(LCD_PIXEL_BITS, scr, cfg.spi_mode); // pixel frames
    info.read_hz = make_divisor(clk, cfg.read_hz, &cpsr_r, &scr);
    cr0_r8 = make_cr0(8, scr, cfg.spi_mode);
    make_divisor(clk, cfg.write_hz < 16000000 ? cfg.write_hz : 16000000, &cpsr_slow, &scr);
    cr0_slow8 = make_cr0(8, scr, cfg.spi_mode);
}

// Init sequence: command, parameter count, parameters; count | 0x80: wait 150 ms afterwards.
// The vendor power block and gamma are the ones Adafruit uses for this panel.
// Not const: kept in RAM, as ili9341_recover_step() runs it on core1 too.
static uint8_t init_seq[] = {
#if LCD_ST7789 && LCD_ST7789_WAVESHARE
    // Waveshare Pico-ResTouch-LCD-2.8 (HW_CONFIG 21): Waveshare's own values for this panel
    // (porches, gate and supply voltages, gamma, colour enhancement), as in their demo code.
    // Orientation and colour inversion are sent by ili9341_init() after this sequence.
    CMD_SLPOUT, 0x80,
    CMD_PIXFMT, 1, LCD_PIXFMT,
    CMD_PORCTRL, 5, ST7789_BPA, ST7789_FPA, 0x00, 0x33, 0x33, // porch control
    0xB7, 1, 0x35,                         // gate control
    0xBB, 1, 0x28,                         // VCOM
    0xC0, 1, 0x3C,                         // LCM control
    0xC2, 1, 0x01,                         // VDV and VRH command enable
    0xC3, 1, 0x0B,                         // VRH
    0xC4, 1, 0x20,                         // VDV
    0xC6, 1, 0x0F,                         // frame rate control: about 60 Hz
    0xD0, 2, 0xA4, 0xA1,                   // power control 1
    0xE0, 14, 0xD0, 0x01, 0x08, 0x0F, 0x11, 0x2A, 0x36, 0x55, 0x44, 0x3A, 0x0B, 0x06, 0x11, 0x20,
    0xE1, 14, 0xD0, 0x02, 0x07, 0x0A, 0x0B, 0x18, 0x34, 0x43, 0x4A, 0x2B, 0x1B, 0x1C, 0x22, 0x1F,
    0x55, 1, 0xB0,                         // colour enhancement on
    0x13, 0,                               // NORON
#elif LCD_ST7789
    // PicoPocket (HW_CONFIG 20). With a Pico 2 this panel is addressed as portrait RAM (MV=0)
    // and the scan engine transposes the framebuffer while feeding the DMA in pages; with a Pico
    // the line engine sends landscape rows (LCD_ROW_MAJOR) of 12-bit pixels (LCD_PIXEL_BITS).
    // Colour inversion (INVON/INVOFF) is a setting: ili9341_init() sends it after this sequence.
    CMD_SLPOUT, 0x80,
    CMD_PIXFMT, 1, LCD_PIXFMT, // RGB565, or RGB444 for the line engine
    0x13, 0,            // NORON
#else
    0xEF, 3, 0x03, 0x80, 0x02,
    0xCF, 3, 0x00, 0xC1, 0x30,
    0xED, 4, 0x64, 0x03, 0x12, 0x81,
    0xE8, 3, 0x85, 0x00, 0x78,
    0xCB, 5, 0x39, 0x2C, 0x00, 0x34, 0x02,
    0xF7, 1, 0x20,
    0xEA, 2, 0x00, 0x00,
    0xC0, 1, 0x23,       // power control 1
    0xC1, 1, 0x10,       // power control 2
    0xC5, 2, 0x3E, 0x28, // VCOM control 1
    0xC7, 1, 0x86,       // VCOM control 2
    CMD_VSCRSADD, 1, 0x00,
    CMD_PIXFMT, 1, 0x55,                                         // RGB565
    CMD_FRMCTR1, 2, 0x00, RTNA_START,                            // fosc, 31 clocks per line
    CMD_PRCTR, 4, PORCH_VFP, PORCH_VBP, PORCH_HFP, PORCH_HBP,     // porches
    CMD_DFUNCTR, 3, 0x08, 0x82, 0x27,                            // 320 lines, normal gate scan
    0xF2, 1, 0x00,                                               // 3-gamma off
    CMD_GAMSET, 1, 0x01,
    0xE0, 15, 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00,
    0xE1, 15, 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F,
    CMD_SLPOUT, 0x80,
#endif
    0x00 // end
};

static void run_init_seq(void)
{
    const uint8_t *p = init_seq;
    while (*p)
    {
        const uint8_t cmd = *p++;
        const uint8_t n = *p & 0x7F, wait = *p & 0x80;
        p++;
        ili9341_command(cmd, p, n);
        p += n;
        if (wait)
            sleep_ms(150);
    }
}

// ---------------------------------------------------------------------------------------------
// recovery (RAM: the scan engine runs it on core1, while the other core may be writing flash)

// RDDPM bits of a running panel: booster on, sleep out, display on. A panel back in its
// power-on state (a dip in the supply can reset it while the board runs on) has none of them,
// and its screen is lit white.
#define DPM_RUNNING 0x94

bool __not_in_flash_func(ili9341_panel_ok)(uint8_t *dpm)
{
    // the bits the panel showed at init: without them there is nothing to compare with
    const uint8_t want = info.rddpm & DPM_RUNNING;
    if (cfg.pin_miso < 0 || info.scan_shift < 0 || !want)
        return true;
    // a second read before the verdict: one misread does not set the panel up again
    for (int i = 0; i < 2; i++)
    {
        uint8_t v;
        read_raw(CMD_RDDPM, &v, 1, NULL);
        if (dpm)
            *dpm = v;
        if ((v & want) == want)
            return true;
    }
    return false;
}

int32_t __not_in_flash_func(ili9341_recover_step)(int step)
{
    switch (step)
    {
    case 0: // the hardware reset, as in ili9341_init()
    {
        if (cfg.pin_rst < 0)
            return 0;
        gpio_put(cfg.pin_rst, 0);
        gpio_set_dir(cfg.pin_rst, GPIO_OUT);
        const uint32_t t0 = time_us_32();
        while (time_us_32() - t0 < 20)
            tight_loop_contents();
#if LCD_ST7789
        gpio_put(cfg.pin_rst, 1);
#else
        gpio_set_dir(cfg.pin_rst, GPIO_IN);
#endif
        return 120000;
    }
    case 1:
        bus_set(cr0_slow8, cpsr_slow);
        ili9341_command(CMD_SWRESET, NULL, 0);
        bus_set(cr0_w8, cpsr_w);
        return 150000;
    case 2: // the init sequence, which ends with sleep out
    {
        bus_set(cr0_slow8, cpsr_slow);
        const uint8_t *p = init_seq;
        while (*p)
        {
            const uint8_t cmd = *p++;
            const uint8_t n = *p++ & 0x7F;
            ili9341_command(cmd, p, n);
            p += n;
        }
        bus_set(cr0_w8, cpsr_w);
        return 150000;
    }
    case 3: // what ili9341_init() set after it: orientation, the calibrated timing, display on
    {
        bus_set(cr0_slow8, cpsr_slow);
#if LCD_ST7789
        // ST7789: orientation and inversion. The init sequence set the porches back to their
        // start values: a phase lock (lcd_lines.c) sets its front porch again.
#if LCD_ROW_MAJOR
        const uint8_t madctl = LCD_MADCTL;
#else
        const uint8_t madctl = cfg.flip_y ? MADCTL_MX : 0;
#endif
        ili9341_command(CMD_MADCTL, &madctl, 1);
        ili9341_command(invert ? CMD_INVON : CMD_INVOFF, NULL, 0);
#else
        const uint8_t madctl = MADCTL_BGR | (cfg.flip_y ? MADCTL_MX : 0);
        const uint8_t b1[2] = {info.diva, info.rtna};
        const uint8_t b5[4] = {info.vfp, info.vbp, PORCH_HFP, PORCH_HBP};
        ili9341_command(CMD_MADCTL, &madctl, 1);
        ili9341_command(CMD_FRMCTR1, b1, 2);
        ili9341_command(CMD_PRCTR, b5, 4);
#endif
        ili9341_command(CMD_DISPON, NULL, 0);
        bus_set(cr0_w8, cpsr_w);
        return 0;
    }
    default:
        return -1;
    }
}

void ili9341_fill(uint16_t color)
{
#if LCD_ROW_MAJOR
    ili9341_begin_window(0, ILI9341_HEIGHT - 1, 0, ILI9341_WIDTH - 1); // rows 0..239, columns 0..319
#else
    ili9341_begin_window(0, ILI9341_WIDTH - 1, 0, ILI9341_HEIGHT - 1);
#endif
    hw->dmacr = 0;
    for (uint32_t i = 0; i < ILI9341_WIDTH * ILI9341_HEIGHT; i++)
    {
        while (!(hw->sr & SPI_SSPSR_TNF_BITS))
            ;
        hw->dr = color;
    }
    ili9341_end_window();
}

void ili9341_set_backlight(uint8_t percent)
{
    if (cfg.pin_bl < 0)
        return;
    if (percent > 100)
        percent = 100;
    const uint slice = pwm_gpio_to_slice_num(cfg.pin_bl);
    pwm_set_wrap(slice, 999);
    pwm_set_gpio_level(cfg.pin_bl, percent * 10);
    gpio_set_function(cfg.pin_bl, GPIO_FUNC_PWM);
    pwm_set_enabled(slice, true);
}

// Find where the 16-bit scan line value sits in the 32 bits read after Get_Scanline: the panel
// clocks out a dummy bit (and perhaps a dummy byte) first, and the datasheet is not precise for
// the serial interface. For every bit offset the values read over 45 ms are checked: below
// 1024, a counter that steps by 0 or 1 between reads that are closer together than a line,
// and wraps from above 300 to near 0. Returns the offset, -1 if none fits.
static int find_scan_shift(void)
{
    struct
    {
        int16_t prev;
        uint16_t maxv;
        uint16_t good, bad, wraps;
    } ks[17];
    for (int k = 0; k <= 16; k++)
    {
        ks[k].prev = -1;
        ks[k].maxv = 0;
        ks[k].good = ks[k].bad = ks[k].wraps = 0;
    }
    uint32_t reads = 0;
    const uint32_t t0 = time_us_32();
    while (time_us_32() - t0 < 45000)
    {
        const uint32_t raw = read_scan_bits(NULL);
        reads++;
        for (int k = 0; k <= 16; k++)
        {
            const int v = (int)((raw << k) >> 16);
            if (v > 1023)
            {
                ks[k].bad++;
                ks[k].prev = -1;
                continue;
            }
            if (ks[k].prev >= 0)
            {
                const int d = v - ks[k].prev;
                if (d == 0 || d == 1)
                    ks[k].good++;
                else if (v < 16 && ks[k].prev > 300)
                {
                    ks[k].wraps++;
                    ks[k].good++;
                }
                else
                    ks[k].bad++;
            }
            if (v > ks[k].maxv)
                ks[k].maxv = v;
            ks[k].prev = v;
        }
    }
    int best = -1;
    for (int k = 0; k <= 16; k++)
    {
        if (ks[k].maxv < 319 || ks[k].wraps < 1 || ks[k].bad * 50 > ks[k].good)
            continue;
        if (best < 0 || ks[k].bad < ks[best].bad)
            best = k;
    }
    ILI9341_LOG("ILI9341: %lu scan line reads in 45 ms", (unsigned long)reads);
    if (best >= 0)
        ILI9341_LOG(", value at bit %d (max %u, %u wraps, %u/%u bad)\n", best, ks[best].maxv, ks[best].wraps,
                    ks[best].bad, ks[best].good + ks[best].bad);
    else
    {
        ILI9341_LOG(", no bit offset fits. Per offset (max/wraps/bad):");
        for (int k = 0; k <= 16; k++)
            ILI9341_LOG(" %d:%u/%u/%u", k, ks[k].maxv, ks[k].wraps, ks[k].bad);
        ILI9341_LOG("\n");
    }
    return best;
}

static uint32_t measured_frame_ns; // ili9341_measure(): the frame time

bool ili9341_measure(void)
{
    if (info.scan_shift < 0)
        return false;
    const uint16_t keep_lines = info.lines;
    info.lines = 0; // accept any value up to 1023 while measuring
    // Reads come a few us apart, well inside a line, so each one is the last or one more. A read
    // that does not follow on is a misread (the panel now and then answers 0 or 1 mid-frame) and
    // counts for nothing: neither as the highest line nor as the start of a frame. A frame start
    // (a high line, then a low one) counts once the read after it follows on from the low one.
    int prev = -1, maxv = 0, wraps = 0;
    bool wrap_pending = false;
    uint32_t prev_t = 0, wrap_t = 0, first_wrap = 0, last_wrap = 0;
    const uint32_t t0 = time_us_32();
    while (time_us_32() - t0 < 160000)
    {
        uint32_t t;
        const int v = ili9341_get_scanline(&t);
        if (v < 0)
            continue;
        if (prev >= 0)
        {
            const int d = v - prev;
            if (d >= 0 && d <= 2)
            {
                if (v > maxv)
                    maxv = v;
                if (wrap_pending)
                {
                    if (!wraps)
                        first_wrap = wrap_t;
                    last_wrap = wrap_t;
                    wraps++;
                }
                wrap_pending = false;
            }
            else if (v < 8 && prev > 200)
            {
                wrap_pending = true; // line 0 began between the two reads
                wrap_t = prev_t + (t - prev_t) / 2;
            }
            else
                wrap_pending = false;
        }
        prev = v;
        prev_t = t;
    }
    if (wraps < 3)
    {
        info.lines = keep_lines;
        return false;
    }
    const uint64_t frame_ns = (uint64_t)(last_wrap - first_wrap) * 1000u / (uint32_t)(wraps - 1);
    measured_frame_ns = (uint32_t)frame_ns;
    info.lines = (uint16_t)(maxv + 1);
    info.line_ns = (uint32_t)(frame_ns / info.lines);
    info.frame_mhz = (uint32_t)(1000000000000ull / frame_ns);
    return true;
}

#if LCD_ST7789
static void log_rate(const char *what)
{
    ILI9341_LOG("ST7789: %s: %u lines of %lu ns, %lu.%03lu Hz\n", what, info.lines, (unsigned long)info.line_ns,
                (unsigned long)(info.frame_mhz / 1000), (unsigned long)(info.frame_mhz % 1000));
}

// For the probe when no console is attached: the frame time at ST7789_FPA and at
// ST7789_FPA + LOCK_TEST_STEPS (ns), one porch step (ns), the front porch chosen (0: no lock).
volatile int32_t ili9341_lock_diag[4];

#define LOCK_TEST_STEPS 4

// The frame time with front porch fpa, ns; 0 when the measurement fails three times.
static uint32_t frame_ns_at(int fpa)
{
    ili9341_set_front_porch((uint8_t)fpa);
    sleep_ms(40); // a frame with the new porch
    for (int tries = 0; tries < 3; tries++)
        if (ili9341_measure())
            return measured_frame_ns;
    return 0;
}

bool ili9341_porch_lock_init(uint32_t frame_ns, ili9341_porch_lock_t *pl)
{
    pl->ok = false;
    ili9341_lock_diag[3] = 0;
    if (info.scan_shift < 0 || !info.line_ns)
        return false;
    // The scan line count does not include every porch line (it stops below the porch), so the
    // porch is judged by the frame time: a few steps more must give a longer frame, by about a
    // line each. The step is the panel's own line time.
    const uint32_t p0 = frame_ns_at(ST7789_FPA);
    const uint32_t p1 = frame_ns_at(ST7789_FPA + LOCK_TEST_STEPS);
    const int32_t step = p0 && p1 ? ((int32_t)p1 - (int32_t)p0) / LOCK_TEST_STEPS : 0;
    ili9341_lock_diag[0] = (int32_t)p0;
    ili9341_lock_diag[1] = (int32_t)p1;
    ili9341_lock_diag[2] = step;
    if (step < (int32_t)info.line_ns / 2 || step > (int32_t)info.line_ns * 2)
    {
        ILI9341_LOG("ST7789: no phase lock: front porch steps of %ld ns (frames %lu, %lu ns)\n", (long)step,
                    (unsigned long)p0, (unsigned long)p1);
        frame_ns_at(ST7789_FPA);
        return false;
    }
    // the porch whose frame is closest to frame_ns
    const int32_t diff = (int32_t)frame_ns - (int32_t)p0;
    const int fpa = ST7789_FPA + (int)((diff + (diff >= 0 ? step / 2 : -step / 2)) / step);
    if (fpa < 4 || fpa > 120)
    {
        ILI9341_LOG("ST7789: no phase lock: front porch %d out of range\n", fpa);
        frame_ns_at(ST7789_FPA);
        return false;
    }
    if (!frame_ns_at(fpa))
    {
        ILI9341_LOG("ST7789: no phase lock: no frame measured with front porch %d\n", fpa);
        frame_ns_at(ST7789_FPA);
        return false;
    }
    log_rate("front porch for the lock");
    pl->fpa_mid = (uint8_t)fpa;
    pl->lines_mid = info.lines; // scan line values a frame
    pl->range = (uint8_t)(fpa - 1 < 6 ? fpa - 1 : 6);
    // scan line reads up to the longest frame the lock may set are valid
    info.lines = (uint16_t)(info.lines + pl->range);
    ili9341_lock_diag[3] = fpa;
    pl->ok = true;
    return true;
}
#endif

static void set_timing(uint8_t diva, uint8_t rtna, uint8_t vfp, uint8_t vbp)
{
    const uint8_t b1[2] = {diva, rtna};
    const uint8_t b5[4] = {vfp, vbp, PORCH_HFP, PORCH_HBP};
    ili9341_command(CMD_FRMCTR1, b1, 2);
    ili9341_command(CMD_PRCTR, b5, 4);
    info.diva = diva;
    info.rtna = rtna;
    info.vfp = vfp;
    info.vbp = vbp;
    sleep_ms(40); // let the panel finish a frame with the new timing
}

static void log_timing(const char *what)
{
    ILI9341_LOG("ILI9341: %s: DIVA %u RTNA %u VFP %u VBP %u -> %u lines of %lu ns, %lu.%03lu Hz\n", what, info.diva,
                info.rtna, info.vfp, info.vbp, info.lines, (unsigned long)info.line_ns,
                (unsigned long)(info.frame_mhz / 1000), (unsigned long)(info.frame_mhz % 1000));
}

static uint32_t abs_diff(uint32_t a, uint32_t b)
{
    return a > b ? a - b : b - a;
}

// Frame rate check after a change: the measured rate is within 0.5% of the prediction.
static bool rate_as_expected(uint32_t predicted_mhz, int expect_lines)
{
    if (!ili9341_measure())
        return false;
    return info.lines == expect_lines && abs_diff(info.frame_mhz, predicted_mhz) * 200u <= predicted_mhz;
}

// Pick the clock division (DIVA), line clocks (RTNA) and front porch for a frame rate close to
// target: frame = fosc / ((1 << DIVA) * RTNA * lines). Among the settings within 0.2% of the
// target, the one with the fewest lines wins (one line more or less is about 0.3% at fosc / 2,
// and the exact rate hardly matters: every send waits for a safe refresh position anyway). A frame of fewer, longer lines has the refresh move
// closer to the speed a frame is written, so more refresh positions are safe to start a send at
// (see ili9341_scan.c). Every change is measured; the panel may ignore the division or the porches.
static void calibrate_rate(uint32_t target_mhz)
{
    if (!ili9341_measure())
        return;
    log_timing("measured");
    // fosc in clocks per second, scaled: frame_mhz * clocks per line * lines (mHz * clocks)
    const uint64_t fosc_m = (uint64_t)info.frame_mhz * ((uint32_t)info.rtna << info.diva) * info.lines;
    const int base = (int)info.lines - info.vfp - info.vbp; // active lines (+ sync)
    const uint32_t tol = target_mhz / 500u;                  // 0.2%

    // pass 0: division 1 or 2 with the porch; pass 1: division 1 only; pass 2: RTNA only
    for (int pass = 0; pass < 3; pass++)
    {
        const int max_diva = pass == 0 ? 1 : 0;
        const int min_r = pass == 2 ? 16 : (pass == 1 ? 28 : 16);
        const int max_vfp = pass == 2 ? PORCH_VFP : 127;
        uint8_t best_d = 0, best_r = 0, best_vfp = 0;
        uint32_t best_err = UINT32_MAX, best_f = 0;
        int best_lines = 0;
        for (int d = 0; d <= max_diva; d++)
            for (int r = 31; r >= min_r; r--)
                for (int vfp = PORCH_VFP; vfp <= max_vfp; vfp++)
                {
                    const int lines = base + vfp + PORCH_VBP;
                    const uint32_t f = (uint32_t)(fosc_m / (((uint32_t)r << d) * (uint32_t)lines));
                    const uint32_t err = abs_diff(f, target_mhz);
                    // within tolerance: fewer lines first, then the smaller error
                    const bool ok = err <= tol, best_ok = best_err <= tol;
                    const bool better = ok ? (!best_ok || lines < best_lines || (lines == best_lines && err < best_err))
                                           : (!best_ok && err < best_err);
                    if (better)
                    {
                        best_err = err;
                        best_f = f;
                        best_lines = lines;
                        best_d = (uint8_t)d;
                        best_r = (uint8_t)r;
                        best_vfp = (uint8_t)vfp;
                    }
                }
        set_timing(best_d, best_r, best_vfp, PORCH_VBP);
        if (rate_as_expected(best_f, best_lines))
        {
            info.porch_ok = pass < 2;
            log_timing("calibrated");
            return;
        }
        ILI9341_LOG("ILI9341: DIVA %u RTNA %u VFP %u not followed (%u lines, %lu mHz; expected %d, %lu)\n", best_d,
                    best_r, best_vfp, info.lines, (unsigned long)info.frame_mhz, best_lines, (unsigned long)best_f);
    }
    // none took: back to the start timing
    set_timing(0, RTNA_START, PORCH_VFP, PORCH_VBP);
    info.porch_ok = false;
    if (ili9341_measure())
        log_timing("uncalibrated");
}

bool ili9341_init(const ili9341_config_t *config, uint32_t target_mhz)
{
    cfg = *config;
    hw = spi_get_hw(cfg.spi);

    if (cfg.pin_hold_high >= 0)
    {
        gpio_init(cfg.pin_hold_high);
        gpio_put(cfg.pin_hold_high, 1);
        gpio_set_dir(cfg.pin_hold_high, GPIO_OUT);
    }
    gpio_init(cfg.pin_cs);
    gpio_put(cfg.pin_cs, 1);
    gpio_set_dir(cfg.pin_cs, GPIO_OUT);
    gpio_init(cfg.pin_dc);
    gpio_put(cfg.pin_dc, 1);
    gpio_set_dir(cfg.pin_dc, GPIO_OUT);

    spi_init(cfg.spi, 1000000);
    gpio_set_function(cfg.pin_sck, GPIO_FUNC_SPI);
    gpio_set_function(cfg.pin_mosi, GPIO_FUNC_SPI);
    gpio_set_drive_strength(cfg.pin_sck, GPIO_DRIVE_STRENGTH_8MA);
    gpio_set_drive_strength(cfg.pin_mosi, GPIO_DRIVE_STRENGTH_8MA);
    gpio_set_slew_rate(cfg.pin_sck, GPIO_SLEW_RATE_FAST);
    gpio_set_slew_rate(cfg.pin_mosi, GPIO_SLEW_RATE_FAST);
    if (cfg.pin_miso >= 0)
    {
        gpio_set_function(cfg.pin_miso, GPIO_FUNC_SPI);
        gpio_set_pulls(cfg.pin_miso, false, false);
    }
    setup_clocks();

    // Hardware reset. On the Touch Deck the line goes through a diode (the GPIO can only pull
    // it low) and also switches the touch controller's supply.
    if (cfg.pin_rst >= 0)
    {
        gpio_init(cfg.pin_rst);
        gpio_put(cfg.pin_rst, 0);
        gpio_set_dir(cfg.pin_rst, GPIO_OUT);
        sleep_us(20);
#if LCD_ST7789
        gpio_put(cfg.pin_rst, 1); // PicoPocket connects reset directly
#else
        gpio_set_dir(cfg.pin_rst, GPIO_IN);
#endif
        sleep_ms(120);
    }

    bus_set(cr0_slow8, cpsr_slow);
    // the init sequence runs at the slow clock: swap it in as the "write" set-up for now
    const uint32_t keep_cr0 = cr0_w8, keep_cpsr = cpsr_w;
    cr0_w8 = cr0_slow8;
    cpsr_w = cpsr_slow;
    ili9341_command(CMD_SWRESET, NULL, 0);
    sleep_ms(150);
    run_init_seq();
#if LCD_ST7789
    ili9341_command(invert ? CMD_INVON : CMD_INVOFF, NULL, 0);
#if LCD_ROW_MAJOR
    const uint8_t madctl = LCD_MADCTL;
#else
    const uint8_t madctl = cfg.flip_y ? MADCTL_MX : 0;
#endif
#else
    const uint8_t madctl = MADCTL_BGR | (cfg.flip_y ? MADCTL_MX : 0);
#endif
    ili9341_command(CMD_MADCTL, &madctl, 1);
    cr0_w8 = keep_cr0;
    cpsr_w = keep_cpsr;
    bus_set(cr0_w8, cpsr_w);
    info.diva = 0;
    info.rtna = RTNA_START;
    info.vfp = PORCH_VFP;
    info.vbp = PORCH_VBP;

    uint32_t t = time_us_32();
    ili9341_fill(0x0000);
    info.fill_us = time_us_32() - t;
    ili9341_command(CMD_DISPON, NULL, 0);
    ili9341_set_backlight(100);

    ILI9341_LOG("ILI9341: SPI write %lu Hz (mode %u), read %lu Hz, clk_peri %lu Hz; full frame in %lu us\n",
                (unsigned long)info.write_hz, cfg.spi_mode, (unsigned long)info.read_hz,
                (unsigned long)clock_get_hz(clk_peri), (unsigned long)info.fill_us);

    if (cfg.pin_miso < 0)
        return true;
#if LCD_ST7789 && defined(LCD_PIN_MISO) && LCD_PIN_MISO >= 0
    // ST7789 with MISO (HW_CONFIG 21): the identification and the scan line can be read, but
    // the frame-rate calibration below uses ILI9341 registers, so the rate is only measured.
    ili9341_read(CMD_RDDPM, &info.rddpm, 1);
    ili9341_read(CMD_RDCOLMOD, &info.rdcolmod, 1);
    ili9341_read(CMD_RDDID, info.id4, 4);
    ILI9341_LOG("ST7789: RDDPM %02x (expect 9c), RDCOLMOD %02x, RDDID %02x %02x %02x %02x "
                "(expect 858552 at some bit offset)\n",
                info.rddpm, info.rdcolmod, info.id4[0], info.id4[1], info.id4[2], info.id4[3]);
    info.scan_shift = (int8_t)find_scan_shift();
    if (info.scan_shift < 0)
    {
        ILI9341_LOG("ST7789: no scan line read-back\n");
        return true;
    }
    (void)target_mhz;
    if (ili9341_measure())
        log_rate("measured");
    return true;
#else
    ili9341_read(CMD_RDDPM, &info.rddpm, 1);
    ili9341_read(CMD_RDCOLMOD, &info.rdcolmod, 1);
    ili9341_read(CMD_RDID4, info.id4, 4);
    ILI9341_LOG("ILI9341: RDDPM %02x (expect 9c), RDCOLMOD %02x (expect 55/05), RDID4 %02x %02x %02x %02x "
                "(expect 009341 at some bit offset)\n",
                info.rddpm, info.rdcolmod, info.id4[0], info.id4[1], info.id4[2], info.id4[3]);
    info.scan_shift = (int8_t)find_scan_shift();
    if (info.scan_shift < 0)
    {
        ILI9341_LOG("ILI9341: no scan line read-back; frames are sent without phase lock\n");
        return true;
    }
    if (target_mhz)
        calibrate_rate(target_mhz);
    else if (ili9341_measure())
        log_timing("measured");
    return true;
#endif
}

#if LCD_ST7789
void ili9341_set_invert(bool on)
{
    invert = on;
    if (!info.write_hz)
        return; // not set up yet: ili9341_init() sends it
    bus_set(cr0_slow8, cpsr_slow);
    ili9341_command(on ? CMD_INVON : CMD_INVOFF, NULL, 0);
    bus_set(cr0_w8, cpsr_w);
}

bool ili9341_get_invert(void)
{
    return invert;
}
#endif

const ili9341_info_t *ili9341_get_info(void)
{
    return &info;
}

const ili9341_config_t *ili9341_get_config(void)
{
    return &cfg;
}
