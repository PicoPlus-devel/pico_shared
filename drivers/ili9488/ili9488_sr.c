// Waveshare Pico-Eval-Board LCD: ILI9488 behind a shift-register bridge. See ili9488_sr.h.
#include "ili9488_sr.h"
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "hardware/structs/iobank0.h"
#include "ili9488_sr.pio.h"

#ifndef LCD_MADCTL
#define LCD_MADCTL 0x28 // Waveshare's landscape (D2U_L2R)
#endif

// Commands go through the SPI block, as on Waveshare's driver: the command as 8 clocks in a CS
// cycle of its own (its CS rise writes it into the panel), each parameter as a 16-bit word in a CS
// cycle of its own; 5 MHz while the panel is set up, then 18 MHz (Waveshare's rate for windows and
// pixels). Pixels go through the PIO state machine. The pins change hands in between.
#ifndef ILI9488SR_INIT_HZ
#define ILI9488SR_INIT_HZ 5000000
#endif
#ifndef ILI9488SR_CMD_HZ
#define ILI9488SR_CMD_HZ 18000000
#endif

static PIO const pio = ILI9488SR_PIO;
static uint sm;
static uint32_t stall_mask; // FDEBUG TXSTALL of the state machine
static uint8_t pin_cs, pin_dc, pin_sck, pin_mosi;
static spi_hw_t *spi_regs;
static uint32_t cr0_8, cr0_16; // the SPI block's CR0 for 8- and 16-bit frames
static bool pins_on_pio;
static bool win_open;
static uint16_t col0_sent = 0xFFFF, col1_sent = 0xFFFF; // the columns set last (CASET)
static uint32_t word_ps, bit_hz;

// About 250 ns at 252 MHz. The panel takes a word about 60 ns after its 16th clock (the counter's
// ripple delay and the inverter): DC and CS must not change before then.
static __force_inline void settle(void)
{
    busy_wait_at_least_cycles(64);
}

// One word into the FIFO. MSB first from the top of the shift register: the word in the top half.
// (The DMA writes 16-bit transfers, which the bus copies into both halves.)
static __force_inline void put(uint16_t w)
{
    while (pio->fstat & (1u << (PIO_FSTAT_TXFULL_LSB + sm)))
        tight_loop_contents();
    pio->txf[sm] = (uint32_t)w << 16;
}

// Until the last word is clocked out and written into the panel.
static void __not_in_flash_func(drain)(void)
{
    while (!(pio->fstat & (1u << (PIO_FSTAT_TXEMPTY_LSB + sm))))
        tight_loop_contents();
    pio->fdebug = stall_mask; // set again once the machine waits for its next word
    while (!(pio->fdebug & stall_mask))
        tight_loop_contents();
    settle();
}

// The pins to the SPI block or to the state machine (no SDK calls: core1 runs this from RAM)
static __force_inline void pin_func(uint pin, uint func)
{
    hw_write_masked(&io_bank0_hw->io[pin].ctrl, func << IO_BANK0_GPIO0_CTRL_FUNCSEL_LSB,
                    IO_BANK0_GPIO0_CTRL_FUNCSEL_BITS);
}

static void __not_in_flash_func(pins_to_spi)(void)
{
    if (!pins_on_pio)
        return;
    pin_func(pin_sck, GPIO_FUNC_SPI);
    pin_func(pin_mosi, GPIO_FUNC_SPI);
    pins_on_pio = false;
}

static void __not_in_flash_func(pins_to_pio)(void)
{
    if (pins_on_pio)
        return;
    const uint f = pio == pio0 ? GPIO_FUNC_PIO0 : GPIO_FUNC_PIO1;
    pin_func(pin_sck, f);
    pin_func(pin_mosi, f);
    pins_on_pio = true;
}

// Until the SPI block has sent everything; its receive FIFO emptied.
static void __not_in_flash_func(spi_idle)(void)
{
    while (spi_regs->sr & SPI_SSPSR_BSY_BITS)
        tight_loop_contents();
    while (spi_regs->sr & SPI_SSPSR_RNE_BITS)
        (void)spi_regs->dr;
    spi_regs->icr = SPI_SSPICR_RORIC_BITS;
}

// One frame of 8 or 16 bits in a CS cycle of its own.
static void __not_in_flash_func(spi_frame)(uint32_t cr0, uint16_t v)
{
    spi_idle();
    spi_regs->cr1 = 0;
    spi_regs->cr0 = cr0;
    spi_regs->cr1 = SPI_SSPCR1_SSE_BITS;
    gpio_put(pin_cs, 0);
    settle();
    spi_regs->dr = v;
    spi_idle();
    settle();
    gpio_put(pin_cs, 1); // ends the 8-bit command; resets the bridge's counter
    settle();
}

// A command and its parameters. No window open.
static void __not_in_flash_func(send_command)(uint8_t cmd, const uint8_t *data, size_t n)
{
    pins_to_spi();
    gpio_put(pin_dc, 0);
    spi_frame(cr0_8, cmd);
    gpio_put(pin_dc, 1);
    for (size_t i = 0; i < n; i++)
        spi_frame(cr0_16, data[i]);
}

void __not_in_flash_func(ili9488sr_end_window)(void)
{
    if (!win_open)
        return;
    drain();
    gpio_put(pin_cs, 1); // also resets the bridge's counter
    settle();
    win_open = false;
}

void __not_in_flash_func(ili9488sr_begin_window)(uint16_t y0, uint16_t y1, uint16_t x0, uint16_t x1)
{
    ili9488sr_end_window();
    uint8_t p[4];
    if (x0 != col0_sent || x1 != col1_sent)
    {
        p[0] = (uint8_t)(x0 >> 8);
        p[1] = (uint8_t)x0;
        p[2] = (uint8_t)(x1 >> 8);
        p[3] = (uint8_t)x1;
        send_command(0x2A, p, 4); // CASET
        col0_sent = x0;
        col1_sent = x1;
    }
    p[0] = (uint8_t)(y0 >> 8);
    p[1] = (uint8_t)y0;
    p[2] = (uint8_t)(y1 >> 8);
    p[3] = (uint8_t)y1;
    send_command(0x2B, p, 4); // PASET
    send_command(0x2C, NULL, 0); // RAMWR
    // the pixels: through the state machine, in a CS cycle of their own
    pins_to_pio();
    gpio_put(pin_dc, 1);
    gpio_put(pin_cs, 0);
    settle();
    win_open = true;
}

void ili9488sr_command(uint8_t cmd, const uint8_t *data, size_t n)
{
    ili9488sr_end_window();
    send_command(cmd, data, n);
}

static void command1(uint8_t cmd, uint8_t v)
{
    ili9488sr_command(cmd, &v, 1);
}

void __not_in_flash_func(ili9488sr_bus_restore)(void)
{
    win_open = false;
    gpio_put(pin_cs, 1);
    settle();
}

volatile void *ili9488sr_tx_fifo(void)
{
    return &pio->txf[sm];
}

uint ili9488sr_tx_dreq(void)
{
    return pio_get_dreq(pio, sm, true);
}

uint32_t ili9488sr_word_ps(void)
{
    return word_ps;
}

uint32_t ili9488sr_bit_hz(void)
{
    return bit_hz;
}

// CR0 for 8- and 16-bit frames at the SPI block's present clock
static void spi_formats(spi_inst_t *spi)
{
    spi_set_format(spi, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    cr0_16 = spi_regs->cr0;
    spi_set_format(spi, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    cr0_8 = spi_regs->cr0;
}

static void out_pin(int pin, bool level)
{
    if (pin < 0)
        return;
    gpio_init((uint)pin);
    gpio_put((uint)pin, level);
    gpio_set_dir((uint)pin, GPIO_OUT);
}

bool ili9488sr_init(const ili9341_config_t *cfg)
{
    pin_cs = (uint8_t)cfg->pin_cs;
    pin_dc = (uint8_t)cfg->pin_dc;
    pin_sck = (uint8_t)cfg->pin_sck;
    pin_mosi = (uint8_t)cfg->pin_mosi;
    out_pin(cfg->pin_cs, 1);
    out_pin(cfg->pin_dc, 1);
    out_pin(cfg->pin_rst, 1);
    out_pin(cfg->pin_bl, 0);
    out_pin(cfg->pin_hold_high, 1); // the touch controller on the same pins

    // Bit timing: each half at least ILI9488SR_MIN_HALF_PS, a bit at least 1 / write_hz; the low
    // half (the data's set-up) gets the extra cycle. The delay fields take 1..16 cycles.
    const uint32_t sys = clock_get_hz(clk_sys);
    uint32_t half = (uint32_t)(((uint64_t)sys * ILI9488SR_MIN_HALF_PS + 999999999999ull) / 1000000000000ull);
    if (half < 1)
        half = 1;
    uint32_t cyc = (sys + cfg->write_hz - 1) / cfg->write_hz;
    if (cyc < 2 * half)
        cyc = 2 * half;
    uint32_t hi = half, lo = cyc - half;
    if (lo > 16)
        lo = 16;
    if (hi > 16)
        hi = 16;
    const uint32_t gap = 0; // extra cycles after a word (the board needs none)

    const int s = pio_claim_unused_sm(pio, false);
    if (s < 0)
        return false;
    sm = (uint)s;
    stall_mask = 1u << (PIO_FDEBUG_TXSTALL_LSB + sm);
    static uint16_t ins[sizeof ili9488_sr_program_instructions / sizeof ili9488_sr_program_instructions[0]];
    memcpy(ins, ili9488_sr_program_instructions, sizeof ins);
    // the delay field: bits 11..8 (side-set takes bit 12)
    ins[0] = (uint16_t)((ins[0] & ~(0xFu << 8)) | (uint16_t)(gap << 8));
    ins[1] = (uint16_t)((ins[1] & ~(0xFu << 8)) | (uint16_t)((lo - 1) << 8));
    ins[2] = (uint16_t)((ins[2] & ~(0xFu << 8)) | (uint16_t)((hi - 1) << 8));
    pio_program_t prog = ili9488_sr_program;
    prog.instructions = ins;
    const uint offset = pio_add_program(pio, &prog);
    pio_sm_config c = ili9488_sr_program_get_default_config(offset);
    sm_config_set_out_pins(&c, (uint)cfg->pin_mosi, 1);
    sm_config_set_sideset_pins(&c, (uint)cfg->pin_sck);
    sm_config_set_out_shift(&c, false, true, 16); // MSB first, a word every 16 bits
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv_int_frac(&c, 1, 0);
    const uint32_t mask = 1u << cfg->pin_sck | 1u << cfg->pin_mosi;
    pio_sm_set_pins_with_mask(pio, sm, 0, mask);
    pio_sm_set_pindirs_with_mask(pio, sm, mask, mask);
    pio_gpio_init(pio, (uint)cfg->pin_sck);
    pio_gpio_init(pio, (uint)cfg->pin_mosi);
    pins_on_pio = true;
    // 12 mA: at 8 mA dark pixels sparkle (single bits taken late)
    gpio_set_drive_strength((uint)cfg->pin_sck, GPIO_DRIVE_STRENGTH_12MA);
    gpio_set_drive_strength((uint)cfg->pin_mosi, GPIO_DRIVE_STRENGTH_12MA);
    gpio_set_slew_rate((uint)cfg->pin_sck, GPIO_SLEW_RATE_FAST);
    gpio_set_slew_rate((uint)cfg->pin_mosi, GPIO_SLEW_RATE_FAST);
    pio_sm_init(pio, sm, offset, &c);
    pio_sm_set_enabled(pio, sm, true);

    // the SPI block for the commands: mode 0, 8 or 16 bits (CR0 taken from the SDK's set-up)
    spi_regs = spi_get_hw(cfg->spi);
    spi_init(cfg->spi, ILI9488SR_INIT_HZ);
    spi_formats(cfg->spi);
    word_ps = (uint32_t)((uint64_t)(16 * (lo + hi) + 1 + gap) * 1000000000000ull / sys);
    bit_hz = sys / (lo + hi);

    if (cfg->pin_rst >= 0)
    {
        // more than the datasheet asks (10 us low, 120 ms before sleep out); Waveshare's demo
        // takes 500 ms for each step
        sleep_ms(50);
        gpio_put((uint)cfg->pin_rst, 0);
        sleep_ms(50);
        gpio_put((uint)cfg->pin_rst, 1);
        sleep_ms(150);
    }
    // Waveshare's 3.5" sequence (Pico-Eval-Board demo, LCD_Driver.c)
    ili9488sr_command(0x21, NULL, 0); // INVON: this panel needs it
    command1(0xC2, 0x33);
    static const uint8_t c5[3] = {0x00, 0x1E, 0x80};
    ili9488sr_command(0xC5, c5, 3);
    command1(0xB1, 0xA0); // about 62 Hz
    command1(0x36, LCD_MADCTL);
    static const uint8_t e0[15] = {0x00, 0x13, 0x18, 0x04, 0x0F, 0x06, 0x3A, 0x56, 0x4D, 0x03, 0x0A, 0x06, 0x30, 0x3E, 0x0F};
    static const uint8_t e1[15] = {0x00, 0x13, 0x18, 0x01, 0x11, 0x06, 0x38, 0x34, 0x4D, 0x06, 0x0D, 0x0B, 0x31, 0x37, 0x0F};
    ili9488sr_command(0xE0, e0, 15);
    ili9488sr_command(0xE1, e1, 15);
    command1(0x3A, 0x55); // 16 bits a pixel, RGB565
    ili9488sr_command(0x11, NULL, 0); // sleep out
    sleep_ms(120);
    ili9488sr_command(0x29, NULL, 0); // display on
    static const uint8_t b6[2] = {0x00, 0x62}; // landscape, with MADCTL 0x28
    ili9488sr_command(0xB6, b6, 2);
    command1(0x36, LCD_MADCTL);
    command1(0xB1, 0xA0);
    ili9488sr_command(0x21, NULL, 0); // INVON again, as Waveshare's set-up of the scan direction
    spi_idle();
    const uint32_t cmd_hz = spi_set_baudrate(cfg->spi, ILI9488SR_CMD_HZ);
    spi_formats(cfg->spi);

    // black, then the backlight
    ili9488sr_begin_window(0, ILI9488SR_HEIGHT - 1, 0, ILI9488SR_WIDTH - 1);
    for (uint32_t i = 0; i < (uint32_t)ILI9488SR_WIDTH * ILI9488SR_HEIGHT; i++)
        put(0);
    ili9488sr_end_window();
    if (cfg->pin_bl >= 0)
        gpio_put((uint)cfg->pin_bl, 1);
    printf("ILI9488: pixels at %lu Hz (%lu + %lu cycles at %lu Hz), %lu ns each; commands at %lu Hz\n",
           (unsigned long)bit_hz, (unsigned long)lo, (unsigned long)hi, (unsigned long)sys,
           (unsigned long)(word_ps / 1000), (unsigned long)cmd_hz);
    return true;
}
