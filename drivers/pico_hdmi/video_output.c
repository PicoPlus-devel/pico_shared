#include "video_output.h"

#include "hstx_data_island_queue.h"
#include "hstx_packet.h"
#include "hstx_pins.h"
#include "pico/stdlib.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/resets.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/structs/clocks.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include "hardware/structs/pll.h"

#include <math.h>
#include <string.h>
#include "hstx.h"
#include "stdio.h"

#ifndef HSTX_DEBUG
#define HSTX_DEBUG 0
#endif

// ============================================================================
// DVI/HSTX Constants
// ============================================================================

#define TMDS_CTRL_00 0x354u // vsync=0 hsync=0
#define TMDS_CTRL_01 0x0abu // vsync=0 hsync=1
#define TMDS_CTRL_10 0x154u // vsync=1 hsync=0
#define TMDS_CTRL_11 0x2abu // vsync=1 hsync=1

// The control symbol for sync levels v and h (1 = high), on lane 0
#define TMDS_CTRL(v, h) ((v) ? ((h) ? TMDS_CTRL_11 : TMDS_CTRL_10) : ((h) ? TMDS_CTRL_01 : TMDS_CTRL_00))

// Sync symbols: Lane 0 carries sync, Lanes 1&2 are always CTRL_00
#define SYNC_WORD(v, h) (TMDS_CTRL(v, h) | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))

// Data Island preamble: Lane 0 = sync, Lanes 1&2 = CTRL_01 pattern
// Per HDMI 1.3a Table 5-2: CTL0=1, CTL1=0, CTL2=1, CTL3=0
#define DI_PREAMBLE_WORD(v, h) (TMDS_CTRL(v, h) | (TMDS_CTRL_01 << 10) | (TMDS_CTRL_01 << 20))

// Video preamble: Lane 0 = sync, Lane 1 = CTRL_01, Lane 2 = CTRL_00
// Per HDMI 1.3a Table 5-2: CTL0=1, CTL1=0, CTL2=0, CTL3=0
#define VIDEO_PREAMBLE_WORD(v, h) (TMDS_CTRL(v, h) | (TMDS_CTRL_01 << 10) | (TMDS_CTRL_00 << 20))

// Video guard band: Per HDMI 1.3a Table 5-5
// CH0 = 0b1011001100 (0x2CC), CH1 = 0b0100110011 (0x133), CH2 = 0b1011001100 (0x2CC)
#define VIDEO_GUARD_BAND (0x2CCu | (0x133u << 10) | (0x2CCu << 20))

#define HSTX_CMD_RAW (0x0u << 12)
#define HSTX_CMD_RAW_REPEAT (0x1u << 12)
#define HSTX_CMD_TMDS (0x2u << 12)
#define HSTX_CMD_TMDS_REPEAT (0x3u << 12)
#define HSTX_CMD_NOP (0xfu << 12)

// Video preamble and guard band widths (HDMI 1.3a Section 5.2.2)
#define W_VIDEO_PREAMBLE 8
#define W_VIDEO_GUARD_BAND 2

// The pixel words of a line buffer, at every resolution
#define LINE_DATA_WORDS (MODE_H_ACTIVE_PIXELS / 2)

// ============================================================================
// Audio/Video State
// ============================================================================

uint16_t frame_width = 0;
uint16_t frame_height = 0;
volatile uint32_t video_frame_count = 0;

// The timing of the current resolution (video_output.h). Starts as 480p, the
// MODE_* defines, so nothing changes for a caller that never picks another.
video_timing_t video_timing = {
    .h_front_porch = MODE_H_FRONT_PORCH,
    .h_sync_width = MODE_H_SYNC_WIDTH,
    .h_back_porch = MODE_H_BACK_PORCH,
    .h_active_pixels = MODE_H_ACTIVE_PIXELS,
    .v_front_porch = MODE_V_FRONT_PORCH,
    .v_sync_width = MODE_V_SYNC_WIDTH,
    .v_back_porch = MODE_V_BACK_PORCH,
    .v_active_lines = MODE_V_ACTIVE_LINES,
    .v_total_lines = MODE_V_TOTAL_LINES,
    .v_active_start = MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES,
    .lines_per_row = 2,
    .tmds_pixels = MODE_H_ACTIVE_PIXELS,
    .border = 0,
    .line_words = LINE_DATA_WORDS,
    .enc_shifts = 2,
    .positive_sync = 0,
    .island_in_hsync = 1,
    .vic = 1,
    .pixel_khz = 25200,
};
static video_resolution_t video_resolution = VIDEO_RES_480P;

// The control symbols of a line, for vsync off [0] and on [1], at the sync
// polarity of the resolution (video_output_set_resolution):
//   sync_idle    hsync not asserted (front and back porch)
//   sync_pulse   hsync asserted
//   di_preamble  data-island preamble, at the hsync level where the island sits
//   video_pre    video preamble (in the back porch, hsync not asserted)
// In SRAM: build_line_with_di() reads them from the scanline IRQ.
static uint32_t sync_idle[2], sync_pulse[2], di_preamble[2], video_pre[2];

#if HSTX_DEBUG
static volatile uint32_t irq_count = 0;
// Pixel runs whose channel had already restarted before the IRQ reloaded it
// (one shifted line each, see vactive_line_dvi).
static volatile uint32_t late_pixel_reloads = 0;
#endif

// DVI mode: when true, disables all HDMI Data Islands (pure DVI output, no audio)
// Some monitors have trouble syncing with HDMI Data Islands
static bool dvi_mode = false; // Default to HDMI mode (full features with audio)

// What DVI mode actually puts on the wire.
//
//   0 (default) real DVI 1.0 -- sync symbols only, no data-island preamble, no
//               TERC4 island, no video preamble or guard band. What DVI mode
//               emitted up to v0.42.
//   1           "silent HDMI" -- the HDMI cmdlist shape carrying a null DI
//               packet. Introduced in v0.43 and made unconditional there.
//
// v0.43 switched everyone to 1 because the uniform 96-cycle hsync of real DVI
// outran the TMDS clock-recovery PLL on some sinks, which then needed the
// watchdog to resync. But a DVI 1.0 receiver has no rule for TERC4 in the
// blanking interval, so that change made DVI-only monitors reject the signal
// outright (issue #217: BenQ FP72E and Dell 1908FPb, both no picture at all).
// Adding the AVI InfoFrame to the island stream did not help them, so the
// objection is to the islands themselves, not to a missing InfoFrame -- there
// is no single bitstream that satisfies both kinds of sink.
//
// The resyncs themselves were not the sink's doing: no sink can make the
// watchdogs fire. Real DVI's 9-word blank line left the DMA IRQ 0.7 us at the
// end of each frame, and the data island stretched that (see
// vblank_line_first_dvi, which now gives real DVI ~12 us). The 9-word active
// line had the same 0.7 us on every line, which showed as single lines
// shifted to the right (see vactive_line_dvi, now ~5 us).
//
// 1 is kept for reference only -- do not reach for it. It is not DVI, so it
// buys a sink nothing that Display Mode = HDMI does not already give: that
// sends the same island structure with real packets, and carries audio too.
// A display that cannot hold sync on real DVI should simply be run in HDMI
// mode. Hence 0 is the default and there is no reason for a shared-driver
// consumer to override it.
#ifndef PICO_HDMI_DVI_USE_DATA_ISLANDS
#define PICO_HDMI_DVI_USE_DATA_ISLANDS 0
#endif

// Double-buffered line buffer. While DMA reads line_buffer[dma_idx] for the
// current active line, the scanline callback fills line_buffer[fill_idx] with
// the next line's pixels. This removes the write/read race and lets us
// reconfigure the DMA *before* calling the (slow) scanline callback.
//
// Each buffer has 2 words after its LINE_DATA_WORDS pixel words. At 720p
// (not Stretch) they hold the right border, a TMDS_REPEAT of black: it has to
// follow the pixels in the stream, and the pixel run is the last transfer of
// the line. The callbacks write only the pixel words.
static uint32_t line_buffer[2][LINE_DATA_WORDS + 2];
static uint8_t line_buf_fill_idx = 0;  // buffer the callback writes into
static uint8_t line_buf_dma_idx = 0;   // buffer the next pixel-data DMA reads
static uint32_t v_scanline = 2;
static bool vactive_cmdlist_posted = false;
static bool dma_pong = false;

static video_output_task_fn background_task = NULL;
static video_output_scanline_cb_t scanline_callback = NULL;
static video_output_vsync_cb_t vsync_callback = NULL;

// Auto-resync watchdog: set by core 0 (or by the core-1 main-loop watchdog)
// to request a full HSTX+DMA reset. Consumed in video_output_core1_run().
static volatile bool resync_requested = false;
static volatile int resync_count = 0;
#define DMACH_PING 0
#define DMACH_PONG 1

// ============================================================================
// Command Lists
// ============================================================================

// Pure DVI command lists (no Data Islands). Built by build_dvi_lists() for the
// resolution; the comments below give the 480p numbers they were tuned for.
#define DVI_BLANK_WORDS 9
static uint32_t vblank_line_vsync_off[DVI_BLANK_WORDS];
static uint32_t vblank_line_vsync_on[DVI_BLANK_WORDS];

// Active video line for DVI mode (no Data Island, just sync + pixels), with
// the back porch sent as three runs of 16. The output is the same as one run
// of 48: the same control symbols, still plain DVI.
//
// Each active line is two DMA runs on alternating channels: this list, then
// the 320 pixel words. When the pixel run of line N completes, the other
// channel starts this list for line N+1, and the pixel channel is re-triggered
// as soon as the list completes. The IRQ for the completed pixel run has to
// point the pixel channel at the new line buffer before that (see
// vblank_line_first_dvi for the same timing at the end of a frame). As a
// 9-word list with one back-porch run, it completed ~17 pixel clocks (0.7 us)
// after the pixel run. When the IRQ was later, the channel restarted with its
// pixel settings from the end of the previous line buffer, sent ~3 stale words
// before the IRQ moved its read address, and that line was shown ~6 pixels to
// the right. The word count stays at 320, so the stream stays in phase; the
// result was a single shifted line a few times per second, never a sync loss.
//
// Split like this, the list completes when its first back-porch command
// leaves the FIFO, front porch plus hsync into the line. That gives the IRQ
// ~128 pixel clocks (~5 us), more than HDMI mode's ~2.9 us, which never
// showed the shifted lines. The 8 words still in the FIFO then cover the
// 48-pixel back porch, so the pixel DMA has ~1.9 us to deliver its first word
// before the TMDS run starts. The render IRQ that follows starts later by the
// same amount as its deadline, so its budget is unchanged.
//
// At 720p the back porch (220) goes as runs of 73, 73 and 74, and the 720p
// left border (TMDS_REPEAT of black, 2 words) comes after them. The list then
// completes about 210 pixel clocks into the line, plus the 160-pixel right
// border of the previous line still in the FIFO: ~5 us at 73.8 MHz, as at
// 480p. 720p Stretch has no border: ~3.3 us, still more than HDMI 480p.
#define DVI_ACTIVE_WORDS_MAX 18
static uint32_t vactive_line_dvi[DVI_ACTIVE_WORDS_MAX];
static uint32_t vactive_line_dvi_len;

// First blank line after the active area in DVI mode: the same symbols as
// vblank_line_vsync_off, with the 688-pixel run sent as four runs of 172.
//
// dma_irq_handler reprograms a channel for its run after next, and that
// channel is re-triggered as soon as the other channel's run completes, which
// is when its last word enters the 8-word HSTX FIFO. A 9-word blank line after
// the last pixel run of a frame completes ~18 pixel clocks (0.7 us) after that
// pixel run, so the IRQ had 0.7 us to load the pixel channel with line 1. When
// it was later, the channel restarted with its pixel settings (320 words from
// the end of the line buffer), the HSTX executed pixel data as commands and
// the output fell out of phase (the over-rate watchdog's ~160 fps). Core 1
// streaming CD audio (FLAC decoding, SD and PSRAM access from flash code)
// takes that long to enter the IRQ in a few percent of frames, which made a
// CHD game resync every second or so.
//
// Split like this, line 0 completes ~284 pixel clocks into the line. That
// gives the IRQ loading line 1 ~12 us and the one loading line 2 ~20 us. In
// HDMI mode the 32-word data island on every blank line has a similar effect
// (~2.9 us here). At 720p the runs are 4 x 375.
#define DVI_FIRST_BLANK_WORDS 18
static uint32_t vblank_line_first_dvi[DVI_FIRST_BLANK_WORDS];

// The command lists with a data island, built by build_line_with_di(). The
// longest is a 720p active line (3x, with the left border): front porch 3,
// hsync 3, preamble 3, island 1 + 36 + 1, back porch 3, video preamble 3,
// guard band 2, border 2, pixel command 1 = 58 words. (480p: 56.)
#define DI_LINE_WORDS_MAX 58
static uint32_t vactive_di_ping[DI_LINE_WORDS_MAX], vactive_di_pong[DI_LINE_WORDS_MAX], vactive_di_null[DI_LINE_WORDS_MAX];
static uint32_t vactive_di_len, vactive_di_null_len;

static uint32_t vblank_di_ping[DI_LINE_WORDS_MAX], vblank_di_pong[DI_LINE_WORDS_MAX], vblank_di_null[DI_LINE_WORDS_MAX];
static uint32_t vblank_di_len, vblank_di_null_len;

// DVI-mode null-DI cmdlist for VSYNC-active blanking lines. The other
// null-DI buffers above are pre-built with vsync=false; we need a vsync=true
// variant so DVI mode can emit the same HDMI-structured cmdlist (data-island
// period + video preamble + guard band) on every line of the frame, including
// the 2-line vertical sync pulse. See video_output_init().
static uint32_t vblank_di_null_vsync_on[DI_LINE_WORDS_MAX];
static uint32_t vblank_di_null_vsync_on_len;

static uint32_t vblank_acr_vsync_on[DI_LINE_WORDS_MAX], vblank_acr_vsync_on_len;
static uint32_t vblank_acr_vsync_off[DI_LINE_WORDS_MAX], vblank_acr_vsync_off_len;
static uint32_t vblank_infoframe_vsync_on[DI_LINE_WORDS_MAX], vblank_infoframe_vsync_on_len;
static uint32_t vblank_infoframe_vsync_off[DI_LINE_WORDS_MAX], vblank_infoframe_vsync_off_len;
static uint32_t vblank_avi_infoframe[DI_LINE_WORDS_MAX], vblank_avi_infoframe_len;

// ============================================================================
// HSTX bring-up and resync
// ============================================================================

// Point one HSTX output pair (P on bit, N on its neighbour) at TMDS lane `lane`.
// Inline expressions rather than a lookup table: this runs from SRAM on the
// resync path, and a const table would live in flash.
static inline void __not_in_flash_func(hstx_set_lane)(uint lane, int bit)
{
    int bit_dn = GPIOHSTXINVERTED ? (bit - 1) : (bit + 1);
    // Output even bits during the first half of each HSTX cycle and odd bits
    // during the second half; the shifter advances by two bits each cycle.
    uint32_t sel = (lane * 10) << HSTX_CTRL_BIT0_SEL_P_LSB | (lane * 10 + 1) << HSTX_CTRL_BIT0_SEL_N_LSB;
    // The two halves of each pair get identical data, but one pin is inverted.
    hstx_ctrl_hw->bit[bit] = sel;
    hstx_ctrl_hw->bit[bit_dn] = sel | HSTX_CTRL_BIT0_INV_BITS;
}

// Reset the HSTX block and program it for the video mode, output disabled.
//
// Clearing CSR.EN is not enough to restart the output: with EN low the HSTX
// merely stops popping its FIFO. The FIFO keeps up to 8 words of the old
// stream and the command expander stays wherever it was inside the current
// command (part way through a TMDS run of 320 pixel words, or with a
// RAW_REPEAT still waiting for its data word). Re-enabling then consumes the
// start of the new stream as the tail of the old command, and every later
// word is parsed out of phase: pixel and sync words are executed as commands,
// the FIFO drains far faster than the pixel clock allows (~160 "frames" per
// second, which is what the over-rate watchdog sees) and the IRQ handler can
// no longer keep the DMA chain fed. A resync that only toggled EN then put the
// new stream behind the same stale state, so the watchdog fired every second
// without ever recovering. Only a block reset empties the FIFO and returns
// the expander to a command boundary.
//
// Every DMA channel feeding the FIFO must be stopped before this is called.
static void __not_in_flash_func(hstx_configure)(void)
{
    reset_block_mask(RESETS_RESET_HSTX_BITS);
    unreset_block_mask_wait_blocking(RESETS_RESET_HSTX_BITS);

#if 0
    hstx_ctrl_hw->expand_tmds = 4 << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB | 8 << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB |
                                5 << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB | 3 << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB |
                                4 << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB | 13 << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB;

    hstx_ctrl_hw->expand_shift =
        2 << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB | 16 << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
        1 << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB | 0 << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB;
#else
    // Configure HSTX's TMDS encoder for RGB555
    hstx_ctrl_hw->expand_tmds =
        29 << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB |
        4 << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB |
        2 << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB |
        4 << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB |
        7 << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB |
        4 << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB;
    // Pixels (TMDS): enc_shifts pixels per word, rotated by 16 bits between
    // them, so a word gives its low half, high half, low half, high half...
    // 480p: 2 pixels (the callbacks put two halves in each word); 720p: 3
    // (lo, hi, lo); 720p Stretch: 4. Control symbols (RAW) are an entire
    // 32-bit word.
    hstx_ctrl_hw->expand_shift =
        (uint32_t)video_timing.enc_shifts << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB |
        16 << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
        1 << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB |
        0 << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB;
#endif

    int clk_bit_p = HSTX_BIT_FROM_GPIO(GPIOHSTXCK);
    int clk_bit_n = GPIOHSTXINVERTED ? (clk_bit_p - 1) : (clk_bit_p + 1);
    hstx_ctrl_hw->bit[clk_bit_p] = HSTX_CTRL_BIT0_CLK_BITS;
    hstx_ctrl_hw->bit[clk_bit_n] = HSTX_CTRL_BIT0_CLK_BITS | HSTX_CTRL_BIT0_INV_BITS;

    // TMDS lane Dn+ goes to GPIOHSTXDn, Dn- to the neighbouring pin (below it
    // when GPIOHSTXINVERTED is set, above it otherwise). Example, Adafruit
    // Metro RP2350: D0 = GPIO18/19, D1 = GPIO16/17, D2 = GPIO12/13, see
    // https://learn.adafruit.com/adafruit-metro-rp2350/pinouts#hstx-connector-3193107
    hstx_set_lane(0, HSTX_BIT_FROM_GPIO(GPIOHSTXD0));
    hstx_set_lane(1, HSTX_BIT_FROM_GPIO(GPIOHSTXD1));
    hstx_set_lane(2, HSTX_BIT_FROM_GPIO(GPIOHSTXD2));

    // EN stays low until start_output(), so nothing is shifted out before the
    // DMA chain is in place.
    hstx_ctrl_hw->csr = HSTX_CTRL_CSR_EXPAND_EN_BITS | (uint32_t)MODE_HSTX_CSR_CLKDIV << HSTX_CTRL_CSR_CLKDIV_LSB |
                        5U << HSTX_CTRL_CSR_N_SHIFTS_LSB | 2U << HSTX_CTRL_CSR_SHIFT_LSB;
}

// Start the output at the top of a frame, from a freshly configured HSTX and
// stopped DMA channels. PING and PONG are loaded with the first two (blank)
// lines; dma_irq_handler then programs each channel two transfers ahead,
// starting with line 2.
//
// The scanline state is reset here, not only at boot: a relaunch of core 1
// (hstx_restart_core1, used around every CHD game) would otherwise inherit
// whatever video_output_stop() interrupted. A stale dma_pong makes the first
// IRQ reprogram the running channel instead of the finished one, and a stale
// vactive_cmdlist_posted makes it queue 320 pixel words behind a blank line,
// where the HSTX executes them as commands.
static void __not_in_flash_func(start_output)(void)
{
    v_scanline = 2;
    vactive_cmdlist_posted = false;
    dma_pong = false;
    line_buf_fill_idx = 0;
    line_buf_dma_idx = 0;

    // Clear pending DMA interrupts, including spurious completions that an
    // abort can latch (RP2350-E5).
    dma_hw->ints0 = (1U << DMACH_PING) | (1U << DMACH_PONG);

    dma_channel_hw_t *ch_ping = &dma_hw->ch[DMACH_PING];
    ch_ping->read_addr = (uintptr_t)vblank_line_vsync_off;
    ch_ping->transfer_count = count_of(vblank_line_vsync_off);
    dma_channel_hw_t *ch_pong = &dma_hw->ch[DMACH_PONG];
    ch_pong->read_addr = (uintptr_t)vblank_line_vsync_off;
    ch_pong->transfer_count = count_of(vblank_line_vsync_off);

    hstx_ctrl_hw->csr |= HSTX_CTRL_CSR_EN_BITS;
    dma_channel_start(DMACH_PING);
}

// Rebuild the output from scratch: stop the DMA chain, reset the HSTX, and
// start again at the top of a frame. Called by the core-1 watchdogs with the
// DMA IRQ disabled.
static void __not_in_flash_func(hstx_resync)(void)
{
    // RP2350-E5: clear EN on the aborted channel AND any channel it chains
    // from, otherwise a chained partner can re-trigger the aborted channel
    // while abort is in flight and leave it latched live with stale config.
    hw_clear_bits(&dma_hw->ch[DMACH_PING].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_clear_bits(&dma_hw->ch[DMACH_PONG].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_abort(DMACH_PING);
    dma_channel_abort(DMACH_PONG);

    // Empty the FIFO and reset the command expander (see hstx_configure).
    hstx_configure();

    // Restore the EN bits cleared above so the channels are live again.
    hw_set_bits(&dma_hw->ch[DMACH_PING].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_set_bits(&dma_hw->ch[DMACH_PONG].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);

    start_output();
}

// ============================================================================
// Internal Helpers
// ============================================================================

// __not_in_flash_func: called from the scanline DMA IRQ; must not fetch from
// flash while the QMI may be saturated (CHD decompress, PSRAM traffic).
//
// One line with a data island. 480p puts the island inside the 96-pixel hsync
// pulse. The 40-pixel pulse of 720p is too narrow for its 44 pixels
// (preamble + island), so there it opens the back porch instead.
static uint32_t __not_in_flash_func(build_line_with_di)(uint32_t *buf, const uint32_t *di_words, bool vsync, bool active)
{
    const video_timing_t *t = &video_timing;
    uint32_t *p = buf;
    const uint32_t idle = sync_idle[vsync];
    const uint32_t pulse = sync_pulse[vsync];
    uint32_t porch; // back-porch pixels left after the island

    *p++ = HSTX_CMD_RAW_REPEAT | t->h_front_porch;
    *p++ = idle;
    *p++ = HSTX_CMD_NOP;

    if (!t->island_in_hsync) {
        *p++ = HSTX_CMD_RAW_REPEAT | t->h_sync_width;
        *p++ = pulse;
        *p++ = HSTX_CMD_NOP;
    }

    *p++ = HSTX_CMD_RAW_REPEAT | W_PREAMBLE;
    *p++ = di_preamble[vsync];
    *p++ = HSTX_CMD_NOP;

    *p++ = HSTX_CMD_RAW | W_DATA_ISLAND;
    for (int i = 0; i < W_DATA_ISLAND; i++)
        *p++ = di_words[i];
    *p++ = HSTX_CMD_NOP;

    if (t->island_in_hsync) {
        // the rest of the hsync pulse
        *p++ = HSTX_CMD_RAW_REPEAT | (t->h_sync_width - W_PREAMBLE - W_DATA_ISLAND);
        *p++ = pulse;
        *p++ = HSTX_CMD_NOP;
        porch = t->h_back_porch;
    } else {
        porch = t->h_back_porch - W_PREAMBLE - W_DATA_ISLAND;
    }

    if (active) {
        // HDMI 1.3a Section 5.2.2: Video Data Period requires preamble and guard band

        // Control period (back porch minus preamble and guard band)
        *p++ = HSTX_CMD_RAW_REPEAT | (porch - W_VIDEO_PREAMBLE - W_VIDEO_GUARD_BAND);
        *p++ = idle;
        *p++ = HSTX_CMD_NOP;

        // Video Preamble (8 pixels)
        *p++ = HSTX_CMD_RAW_REPEAT | W_VIDEO_PREAMBLE;
        *p++ = video_pre[vsync];
        *p++ = HSTX_CMD_NOP;

        // Video Guard Band (2 pixels)
        *p++ = HSTX_CMD_RAW_REPEAT | W_VIDEO_GUARD_BAND;
        *p++ = VIDEO_GUARD_BAND;

        // 720p: the black left border (the right one follows the pixels, see line_buffer)
        if (t->border) {
            *p++ = HSTX_CMD_TMDS_REPEAT | t->border;
            *p++ = 0;
        }

        // Active video pixels
        *p++ = HSTX_CMD_TMDS | t->tmds_pixels;
    } else {
        *p++ = HSTX_CMD_RAW_REPEAT | (porch + t->h_active_pixels);
        *p++ = idle;
        *p++ = HSTX_CMD_NOP;
    }
    return (uint32_t)(p - buf);
}

// The control symbols at the sync polarity of the current resolution. At
// init only, so in flash.
static void build_sync_words(void)
{
    const video_timing_t *t = &video_timing;
    const int idle_h = t->positive_sync ? 0 : 1; // hsync level outside the pulse
    for (int v = 0; v < 2; v++)
    {
        const int level_v = t->positive_sync ? v : !v;
        sync_idle[v] = SYNC_WORD(level_v, idle_h);
        sync_pulse[v] = SYNC_WORD(level_v, !idle_h);
        di_preamble[v] = DI_PREAMBLE_WORD(level_v, t->island_in_hsync ? !idle_h : idle_h);
        video_pre[v] = VIDEO_PREAMBLE_WORD(level_v, idle_h);
    }
}

// The DVI command lists (no data islands) for the current resolution. At
// init only, so in flash.
static void build_dvi_lists(void)
{
    const video_timing_t *t = &video_timing;
    uint32_t *p;

    for (int v = 0; v < 2; v++) {
        p = v ? vblank_line_vsync_on : vblank_line_vsync_off;
        *p++ = HSTX_CMD_RAW_REPEAT | t->h_front_porch;
        *p++ = sync_idle[v];
        *p++ = HSTX_CMD_NOP;
        *p++ = HSTX_CMD_RAW_REPEAT | t->h_sync_width;
        *p++ = sync_pulse[v];
        *p++ = HSTX_CMD_NOP;
        *p++ = HSTX_CMD_RAW_REPEAT | (t->h_back_porch + t->h_active_pixels);
        *p++ = sync_idle[v];
        *p++ = HSTX_CMD_NOP;
    }

    // See vactive_line_dvi: the back porch as three runs, the last one
    // followed by the pixel command (and at 720p the left border) instead
    // of a NOP.
    p = vactive_line_dvi;
    *p++ = HSTX_CMD_RAW_REPEAT | t->h_front_porch;
    *p++ = sync_idle[0];
    *p++ = HSTX_CMD_NOP;
    *p++ = HSTX_CMD_RAW_REPEAT | t->h_sync_width;
    *p++ = sync_pulse[0];
    *p++ = HSTX_CMD_NOP;
    const uint32_t run = t->h_back_porch / 3;
    for (int i = 0; i < 3; i++) {
        *p++ = HSTX_CMD_RAW_REPEAT | (i < 2 ? run : t->h_back_porch - 2 * run);
        *p++ = sync_idle[0];
        if (i < 2)
            *p++ = HSTX_CMD_NOP;
    }
    if (t->border) {
        *p++ = HSTX_CMD_TMDS_REPEAT | t->border;
        *p++ = 0;
    }
    *p++ = HSTX_CMD_TMDS | t->tmds_pixels;
    vactive_line_dvi_len = (uint32_t)(p - vactive_line_dvi);

    // See vblank_line_first_dvi: back porch and active area as four runs
    p = vblank_line_first_dvi;
    *p++ = HSTX_CMD_RAW_REPEAT | t->h_front_porch;
    *p++ = sync_idle[0];
    *p++ = HSTX_CMD_NOP;
    *p++ = HSTX_CMD_RAW_REPEAT | t->h_sync_width;
    *p++ = sync_pulse[0];
    *p++ = HSTX_CMD_NOP;
    const uint32_t blank = t->h_back_porch + t->h_active_pixels;
    for (int i = 0; i < 4; i++) {
        *p++ = HSTX_CMD_RAW_REPEAT | (i < 3 ? blank / 4 : blank - 3 * (blank / 4));
        *p++ = sync_idle[0];
        *p++ = HSTX_CMD_NOP;
    }
}

typedef struct {
    bool vsync_active;
    bool front_porch;
    bool back_porch;
    bool active_video;
    bool send_acr;
    uint32_t active_line;
} scanline_state_t;

static inline void __not_in_flash_func(get_scanline_state)(uint32_t v_scanline, scanline_state_t *state)
{
    const uint32_t sync_start = video_timing.v_front_porch;
    const uint32_t sync_end = sync_start + video_timing.v_sync_width;
    const uint32_t active_start = video_timing.v_active_start;
    state->vsync_active = (v_scanline >= sync_start && v_scanline < sync_end);
    state->front_porch = (v_scanline < sync_start);
    state->back_porch = (v_scanline >= sync_end && v_scanline < active_start);
    state->active_video = (v_scanline >= active_start);

    state->send_acr = (state->back_porch && (v_scanline % 4 == 0));

    if (state->active_video) {
        state->active_line = v_scanline - active_start;
    } else {
        state->active_line = 0;
    }
}

static inline void __not_in_flash_func(video_output_handle_vsync)(dma_channel_hw_t *ch, uint32_t v_scanline)
{
    if (dvi_mode) {
        // See PICO_HDMI_DVI_USE_DATA_ISLANDS above for why there are two of
        // these and why the plain DVI line is the default.
#if PICO_HDMI_DVI_USE_DATA_ISLANDS
        ch->read_addr = (uintptr_t)vblank_di_null_vsync_on;
        ch->transfer_count = vblank_di_null_vsync_on_len;
#else
        ch->read_addr = (uintptr_t)vblank_line_vsync_on;
        ch->transfer_count = count_of(vblank_line_vsync_on);
#endif
        if (v_scanline == video_timing.v_front_porch) {
            video_frame_count++;
            if (vsync_callback)
                vsync_callback();
        }
    } else {
        if (v_scanline == video_timing.v_front_porch) {
            ch->read_addr = (uintptr_t)vblank_acr_vsync_on;
            ch->transfer_count = vblank_acr_vsync_on_len;
            video_frame_count++;
            if (vsync_callback)
                vsync_callback();
        } else {
            ch->read_addr = (uintptr_t)vblank_infoframe_vsync_on;
            ch->transfer_count = vblank_infoframe_vsync_on_len;
        }
    }
}

static inline void __not_in_flash_func(video_output_handle_active_start)(dma_channel_hw_t *ch, uint32_t v_scanline, uint32_t active_line, bool dma_pong)
{
    // 1. Arm the cmdlist DMA FIRST, before any slow work. This channel will be
    //    chain-triggered when the currently-running pixel-data DMA completes,
    //    so it must be armed well before then. Doing this first means that
    //    even if the scanline callback below overruns, the cmdlist chain is
    //    safe and HSTX keeps emitting valid sync.
    if (dvi_mode) {
#if PICO_HDMI_DVI_USE_DATA_ISLANDS
        ch->read_addr = (uintptr_t)vactive_di_null;
        ch->transfer_count = vactive_di_null_len;
#else
        ch->read_addr = (uintptr_t)vactive_line_dvi;
        ch->transfer_count = vactive_line_dvi_len;
#endif
    } else {
        uint32_t *buf = dma_pong ? vactive_di_ping : vactive_di_pong;
        const uint32_t *di_words = hstx_di_queue_get_audio_packet();
        if (di_words) {
            vactive_di_len = build_line_with_di(buf, di_words, false, true);
            ch->read_addr = (uintptr_t)buf;
            ch->transfer_count = vactive_di_len;
        } else {
            ch->read_addr = (uintptr_t)vactive_di_null;
            ch->transfer_count = vactive_di_null_len;
        }
    }

    // 2. Pick the line buffer that's NOT currently being read by the pixel
    //    data DMA, and record it for the next handle_active_data() to point
    //    DMA at. Doing the handoff here (with IRQs serialised by NVIC) is
    //    race-free: the next IRQ can only run after this one returns.
    uint8_t fill_idx = line_buf_fill_idx;
    line_buf_dma_idx = fill_idx;
    line_buf_fill_idx = fill_idx ^ 1;

    // 3. Fill the line buffer (slow: ~21 us for 640-wide 2x doubling with
    //    optional scanline darken). DMA is already armed, so if this overruns
    //    the active region we still chain to a valid cmdlist rather than
    //    zero-length garbage.
    uint32_t *dst32 = line_buffer[fill_idx];
    if (scanline_callback) {
        scanline_callback(v_scanline, active_line, dst32);
    } else {
        // Volatile stores, so GCC cannot turn the loop into a call to the
        // flash-resident memset from inside the IRQ.
        volatile uint32_t *zp = dst32;
        for (uint32_t i = 0; i < LINE_DATA_WORDS; i++) {
            zp[i] = 0;
        }
    }
}

static inline void __not_in_flash_func(video_output_handle_blanking)(dma_channel_hw_t *ch, uint32_t v_scanline, bool send_acr, bool dma_pong)
{
    if (dvi_mode) {
        (void)send_acr;
        (void)dma_pong;
        (void)v_scanline;
#if PICO_HDMI_DVI_USE_DATA_ISLANDS
        ch->read_addr = (uintptr_t)vblank_di_null;
        ch->transfer_count = vblank_di_null_len;
#else
        if (v_scanline == 0) {
            // Follows the last pixel run of the frame; see vblank_line_first_dvi.
            ch->read_addr = (uintptr_t)vblank_line_first_dvi;
            ch->transfer_count = count_of(vblank_line_first_dvi);
        } else {
            ch->read_addr = (uintptr_t)vblank_line_vsync_off;
            ch->transfer_count = count_of(vblank_line_vsync_off);
        }
#endif
    } else {
        if (send_acr) {
            ch->read_addr = (uintptr_t)vblank_acr_vsync_off;
            ch->transfer_count = vblank_acr_vsync_off_len;
        } else if (v_scanline == 0) {
            ch->read_addr = (uintptr_t)vblank_avi_infoframe;
            ch->transfer_count = vblank_avi_infoframe_len;
        } else {
            const uint32_t *di_words = hstx_di_queue_get_audio_packet();
            if (di_words) {
                uint32_t *buf = dma_pong ? vblank_di_ping : vblank_di_pong;
                vblank_di_len = build_line_with_di(buf, di_words, false, false);
                ch->read_addr = (uintptr_t)buf;
                ch->transfer_count = vblank_di_len;
            } else {
                ch->read_addr = (uintptr_t)vblank_di_null;
                ch->transfer_count = vblank_di_null_len;
            }
        }
    }
}

static inline void __not_in_flash_func(video_output_handle_active_data)(dma_channel_hw_t *ch)
{
#if HSTX_DEBUG
    if (ch->al1_ctrl & DMA_CH0_CTRL_TRIG_BUSY_BITS)
        late_pixel_reloads++;
#endif
    ch->read_addr = (uintptr_t)line_buffer[line_buf_dma_idx];
    ch->transfer_count = video_timing.line_words;
}

// ============================================================================
// DMA IRQ Handler
// ============================================================================

void __not_in_flash_func(dma_irq_handler)(void)
{
    #if HSTX_DEBUG
    irq_count++;
    #endif
    uint32_t ch_num = dma_pong ? DMACH_PONG : DMACH_PING;
    dma_channel_hw_t *ch = &dma_hw->ch[ch_num];
    dma_hw->intr = 1U << ch_num;
    dma_pong = !dma_pong;


    // Advance audio/data-island scheduler exactly once per scanline (HDMI mode only)
    if (!dvi_mode && !vactive_cmdlist_posted) {
        hstx_di_queue_tick();
    }

    scanline_state_t state;
    get_scanline_state(v_scanline, &state);

    if (state.vsync_active) {
        video_output_handle_vsync(ch, v_scanline);
    } else if (state.active_video && !vactive_cmdlist_posted) {
        video_output_handle_active_start(ch, v_scanline, state.active_line, dma_pong);
        vactive_cmdlist_posted = true;
    } else if (state.active_video && vactive_cmdlist_posted) {
        video_output_handle_active_data(ch);
        vactive_cmdlist_posted = false;
    } else {
        video_output_handle_blanking(ch, v_scanline, state.send_acr, dma_pong);
    }
    if (!vactive_cmdlist_posted && ++v_scanline == video_timing.v_total_lines)
        v_scanline = 0;
}

// ============================================================================
// Public Interface
// ============================================================================

// ACR N/CTS (HDMI spec Table 7-1/7-2): CTS = f_TMDS x N / (128 x fs). With
// the standard N, the 32/48/96/192 kHz rates give a CTS of the pixel clock in
// kHz and the 44.1 kHz family 10/9 of it: 25200 / 28000 at 480p, 73800 /
// 82000 at 720p. Both are whole numbers, so the sink's audio clock is exact.
static void get_acr_params(uint32_t sample_rate, uint32_t *n, uint32_t *cts)
{
    const uint32_t cts48 = video_timing.pixel_khz;
    const uint32_t cts44 = video_timing.pixel_khz * 10 / 9;
    switch (sample_rate) {
        case 32000:
            *n = 4096;
            *cts = cts48;
            break;
        case 44100:
            *n = 6272;
            *cts = cts44;
            break;
        case 48000:
            *n = 6144;
            *cts = cts48;
            break;
        case 88200:
            *n = 12544;
            *cts = cts44;
            break;
        case 96000:
            *n = 12288;
            *cts = cts48;
            break;
        case 176400:
            *n = 25088;
            *cts = cts44;
            break;
        case 192000:
            *n = 24576;
            *cts = cts48;
            break;
        default:
            *n = 6144;
            *cts = cts48;
            break; // fallback to 48kHz
    }
}

// Last rate handed to configure_audio_packets. Lets hstx_restart_core1
// restore the caller-configured rate instead of resetting to 44.1 kHz
// (pico_snesPlus runs 32 kHz).
static uint32_t configured_audio_sample_rate = 48000;

uint32_t pico_hdmi_get_audio_sample_rate(void)
{
    return configured_audio_sample_rate;
}

static void configure_audio_packets(uint32_t sample_rate)
{
    configured_audio_sample_rate = sample_rate;
    hstx_di_queue_set_sample_rate(sample_rate);
    // Keep the IEC 60958 channel-status sample-frequency code in lockstep
    // with ACR and the Audio InfoFrame — strict sinks require all three to
    // agree with the actual stream rate.
    hstx_packet_set_cs_sample_rate(sample_rate);

    hstx_packet_t packet;
    hstx_data_island_t island;

    uint32_t acr_n;
    uint32_t acr_cts;
    get_acr_params(sample_rate, &acr_n, &acr_cts);
    hstx_packet_set_acr(&packet, acr_n, acr_cts);
    hstx_encode_data_island(&island, &packet, true, true);
    vblank_acr_vsync_on_len = build_line_with_di(vblank_acr_vsync_on, island.words, true, false);
    hstx_encode_data_island(&island, &packet, false, true);
    vblank_acr_vsync_off_len = build_line_with_di(vblank_acr_vsync_off, island.words, false, false);

    hstx_packet_set_audio_infoframe(&packet, sample_rate, 2, 16);
    hstx_encode_data_island(&island, &packet, true, true);
    vblank_infoframe_vsync_on_len = build_line_with_di(vblank_infoframe_vsync_on, island.words, true, false);
    hstx_encode_data_island(&island, &packet, false, true);
    vblank_infoframe_vsync_off_len = build_line_with_di(vblank_infoframe_vsync_off, island.words, false, false);
}

void video_output_set_resolution(video_resolution_t res)
{
    video_timing_t *t = &video_timing;
#ifdef VIDEO_MODE_320x240
    res = VIDEO_RES_480P; // the line buffers of that mode are 640 words
#endif
    if (res == VIDEO_RES_720P || res == VIDEO_RES_720P_STRETCH)
    {
        // CEA VIC 4 with a front porch of 100 instead of 110, at 73.8 MHz:
        // 1640 x 750 x 60 Hz exactly (see video_output.h)
        t->h_front_porch = 100;
        t->h_sync_width = 40;
        t->h_back_porch = 220;
        t->h_active_pixels = 1280;
        t->v_front_porch = 5;
        t->v_sync_width = 5;
        t->v_back_porch = 20;
        t->v_active_lines = 720;
        t->lines_per_row = 3;
        t->enc_shifts = res == VIDEO_RES_720P ? 3 : 4;
        t->positive_sync = 1;
        t->island_in_hsync = 0;
        t->vic = 4;
        t->pixel_khz = 73800;
    }
    else
    {
        res = VIDEO_RES_480P;
        t->h_front_porch = MODE_H_FRONT_PORCH;
        t->h_sync_width = MODE_H_SYNC_WIDTH;
        t->h_back_porch = MODE_H_BACK_PORCH;
        t->h_active_pixels = MODE_H_ACTIVE_PIXELS;
        t->v_front_porch = MODE_V_FRONT_PORCH;
        t->v_sync_width = MODE_V_SYNC_WIDTH;
        t->v_back_porch = MODE_V_BACK_PORCH;
        t->v_active_lines = MODE_V_ACTIVE_LINES;
        t->lines_per_row = 2;
        t->enc_shifts = 2;
        t->positive_sync = 0;
        t->island_in_hsync = 1;
        t->vic = 1;
        t->pixel_khz = 25200;
    }
    t->v_total_lines = t->v_front_porch + t->v_sync_width + t->v_back_porch + t->v_active_lines;
    t->v_active_start = t->v_total_lines - t->v_active_lines;
    t->tmds_pixels = LINE_DATA_WORDS * t->enc_shifts;
    t->border = (t->h_active_pixels - t->tmds_pixels) / 2;
    t->line_words = LINE_DATA_WORDS + (t->border ? 2 : 0);
    video_resolution = res;

    // The right border after the pixels of every line (see line_buffer)
    for (int i = 0; i < 2; i++)
    {
        line_buffer[i][LINE_DATA_WORDS] = HSTX_CMD_TMDS_REPEAT | t->border;
        line_buffer[i][LINE_DATA_WORDS + 1] = 0;
    }

    // The data islands carry the sync levels too, and the audio packets are
    // encoded on core 0 (hstx_push_audio_sample), before and after init.
    hstx_packet_set_sync_mode(t->positive_sync, t->island_in_hsync);
    hstx_di_queue_set_line_rate(t->pixel_khz * 1000u /
                                (t->h_front_porch + t->h_sync_width + t->h_back_porch + t->h_active_pixels));
}

video_resolution_t video_output_get_resolution(void)
{
    return video_resolution;
}

void video_output_init(uint16_t width, uint16_t height)
{
    frame_width = width;
    frame_height = height;

    // Before anything below builds a command list
    build_sync_words();
    build_dvi_lists();

    // Configure clk_hstx for the current video mode
    // After set_sys_clock_khz(), clk_hstx needs to be reconfigured
#ifndef NOHSTXCLOCK
    uint32_t sys_freq = clock_get_hz(clk_sys);

    clock_configure_int_divider(clk_hstx,
                                0, // No glitchless mux
                                CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS, sys_freq, MODE_HSTX_CLK_DIV);
#endif
    // Claim DMA channels for HSTX (channels 0 and 1)
    dma_channel_claim(DMACH_PING);
    dma_channel_claim(DMACH_PONG);

    // Initialize HDMI audio packets (default 48kHz)
    configure_audio_packets(48000);

    hstx_packet_t packet;
    hstx_data_island_t island;

#ifdef VIDEO_MODE_320x240
    // PR=3 (4x repetition) for 1280x240 representing 320x240
    hstx_packet_set_avi_infoframe(&packet, 1, 3, 0);
#else
    // 720p: VIC 4 is 16:9. 480p leaves the picture aspect unset, as it always has.
    hstx_packet_set_avi_infoframe(&packet, video_timing.vic, 0, video_timing.vic == 4 ? 2 : 0);
#endif
    hstx_encode_data_island(&island, &packet, false, true);
    vblank_avi_infoframe_len = build_line_with_di(vblank_avi_infoframe, island.words, false, false);

    vblank_di_null_len = build_line_with_di(vblank_di_null, hstx_get_null_data_island(false, true), false, false);
    vactive_di_null_len = build_line_with_di(vactive_di_null, hstx_get_null_data_island(false, true), false, true);
    // The longest line there is (see DI_LINE_WORDS_MAX): a new mode must not outgrow the lists
    if (vactive_di_null_len > DI_LINE_WORDS_MAX || vactive_line_dvi_len > DVI_ACTIVE_WORDS_MAX)
        panic("video_output: command list of %lu words", (unsigned long)vactive_di_null_len);

    // Vsync-active variant for DVI mode's two vsync lines (HDMI mode uses
    // the ACR/InfoFrame cmdlists instead). Built with vsync=true so the sync
    // symbols carry VSYNC asserted, and the embedded null DI also has its
    // vsync-active TERC4 encoding.
    vblank_di_null_vsync_on_len = build_line_with_di(vblank_di_null_vsync_on, hstx_get_null_data_island(true, true), true, false);

    vblank_di_len = build_line_with_di(vblank_di_ping, hstx_get_null_data_island(false, true), false, false);
    memcpy(vblank_di_pong, vblank_di_ping, sizeof(vblank_di_ping));
}

// Tear-down counterpart to video_output_init / video_output_core1_run.
// Disables and releases everything those two install so the same hardware
// can be brought back up by a fresh init pair. Required when the caller
// wants to reset core1 with a different stack at runtime — the SDK's
// dma_channel_claim and irq_set_exclusive_handler both panic on the second
// install if the previous claim / handler wasn't released.
//
// Call ordering: caller must already have stopped feeding the audio path
// (background_task = NULL) and be on core0 — core1 will be reset by the
// caller after this returns.
void video_output_stop(void)
{
    // Quiet the IRQ first so the DMA abort that follows can't trigger a
    // half-state in dma_irq_handler.
    irq_set_enabled(DMA_IRQ_0, false);

    // Disable the DMA channels' EN bit before aborting (matches the safe
    // pattern used by hstx_resync above).
    hw_clear_bits(&dma_hw->ch[DMACH_PING].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_clear_bits(&dma_hw->ch[DMACH_PONG].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_abort(DMACH_PING);
    dma_channel_abort(DMACH_PONG);
    dma_hw->ints0 = (1U << DMACH_PING) | (1U << DMACH_PONG);
    dma_hw->inte0 &= ~((1U << DMACH_PING) | (1U << DMACH_PONG));

    // Park HSTX. video_output_core1_run will re-program CSR on the re-launch.
    hstx_ctrl_hw->csr &= ~HSTX_CTRL_CSR_EN_BITS;

    // Hand the channels and IRQ back to the SDK so the next init can
    // re-claim them without panicking.
    irq_remove_handler(DMA_IRQ_0, dma_irq_handler);
    dma_channel_unclaim(DMACH_PING);
    dma_channel_unclaim(DMACH_PONG);

    // Reset latched state in our own driver layer that the next init may
    // consult on the way back up.
    resync_requested = false;
}

void video_output_set_background_task(video_output_task_fn task)
{
    background_task = task;
}

void video_output_request_resync(void)
{
    resync_requested = true;
}

bool video_output_get_dvi_mode(void)
{
    return dvi_mode;
}

void video_output_set_dvi_mode(bool enabled)
{
    dvi_mode = enabled;
}

void video_output_set_scanline_callback(video_output_scanline_cb_t cb)
{
    scanline_callback = cb;
}

void video_output_set_vsync_callback(video_output_vsync_cb_t cb)
{
    vsync_callback = cb;
}

// __not_in_flash_func: this function's while(1) loop runs on core1 forever.
// When core0 calls flash_range_erase / flash_range_program, XIP is briefly
// disabled and any core1 instruction fetch from flash stalls or returns
// garbage. Keeping the whole function (including the one-time hardware-init
// prologue) in SRAM costs ~700 bytes but lets the bootloader's progress bar
// keep updating on screen while flashing a new emulator. All callees from
// the steady-state loop (time_us_32 inline, hstx_resync, dma_irq_handler,
// scanline_callback, etc.) are themselves __not_in_flash_func; the only
// flash-resident calls left here (printf, irq_set_enabled) sit inside the
// rare resync path, which is not expected to fire during a normal flash
// write -- and would be the same risk as before this attribute was added.
void __not_in_flash_func(video_output_core1_run)(void)
{
    // From a block reset, also on a relaunch by hstx_restart_core1(): the
    // HSTX still holds whatever video_output_stop() interrupted.
    hstx_configure();

    // Set GPIO 12-19 to HSTX function (function 0 on RP2350)
    for (int i = 12; i <= 19; ++i) {
        gpio_set_function(i, 0);
        gpio_set_slew_rate(i, GPIO_SLEW_RATE_FAST);
        gpio_set_drive_strength(i, GPIO_DRIVE_STRENGTH_12MA);
    }

    // DMA Setup
    dma_channel_config c = dma_channel_get_default_config(DMACH_PING);
    channel_config_set_chain_to(&c, DMACH_PONG);
    channel_config_set_dreq(&c, DREQ_HSTX);
    dma_channel_configure(DMACH_PING, &c, &hstx_fifo_hw->fifo, vblank_line_vsync_off, count_of(vblank_line_vsync_off),
                          false);

    c = dma_channel_get_default_config(DMACH_PONG);
    channel_config_set_chain_to(&c, DMACH_PING);
    channel_config_set_dreq(&c, DREQ_HSTX);
    dma_channel_configure(DMACH_PONG, &c, &hstx_fifo_hw->fifo, vblank_line_vsync_off, count_of(vblank_line_vsync_off),
                          false);

    dma_hw->ints0 = (1U << DMACH_PING) | (1U << DMACH_PONG);
    dma_hw->inte0 = (1U << DMACH_PING) | (1U << DMACH_PONG);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq_handler);
    irq_set_priority(DMA_IRQ_0, 0);
    irq_set_enabled(DMA_IRQ_0, true);

    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;
    start_output();

    // Watchdog: if video_frame_count stops advancing (e.g. DMA chain wedged
    // after an IRQ overrun, HSTX FIFO underflow), hstx_resync() brings the
    // pipeline back up without a reboot. 500 ms is ~30 frames at 60 Hz, long
    // enough not to false-trigger at boot but short enough to recover quickly.
    // time_us_32 wraps every ~71 min, irrelevant for the 500 ms window and
    // ~10x cheaper than time_us_64 in a hot loop.
    #define VIDEO_OUTPUT_WATCHDOG_US 500000u

    // Rate-limit watchdog: no real display exceeds ~65 Hz vertical. If
    // video_frame_count advances above 75 fps, the HSTX is parsing the stream
    // out of phase (observed ~160 Hz in DVI mode); trigger a full
    // hstx_resync() to recover. A CSR.EN toggle does not clear it, see
    // hstx_configure().
    #define VIDEO_OUTPUT_OVERRATE_FPS 75u
    uint32_t last_frame_us = time_us_32();
    uint32_t last_frame_count_seen = video_frame_count;
    uint32_t overrate_last_us = last_frame_us;
    uint32_t overrate_last_frames = last_frame_count_seen;
#if HSTX_DEBUG
    // 1 Hz rate-diagnostic baseline
    uint32_t rate_last_us = last_frame_us;
    uint32_t rate_last_frames = last_frame_count_seen;
    uint32_t rate_last_irqs = irq_count;
    uint32_t rate_last_late = late_pixel_reloads;
#endif
    while (1) {
        // ----------------------------------------------------------------
        // HSTX recovery loop
        //
        // The HSTX/DMA pipeline can wedge in two distinct failure modes that
        // both manifest as the monitor losing signal. Two cooperating
        // watchdogs detect them; both feed into a single recovery path that
        // calls hstx_resync() to rebuild the DMA chain from scratch.
        //
        //   1. Stuck-frame watchdog (per-iteration check)
        //      video_frame_count stops advancing — typical after a DMA IRQ
        //      overrun or HSTX FIFO underflow leaves the ping/pong chain in
        //      an inconsistent state. Detected when no new frame has been
        //      observed for VIDEO_OUTPUT_WATCHDOG_US (~500 ms).
        //
        //   2. Over-rate watchdog (1 Hz sampling window)
        //      video_frame_count advances faster than any real display can
        //      sync to (>75 fps; ~160 Hz observed in DVI mode). The HSTX
        //      command expander is out of phase with the stream: pixel and
        //      sync words are executed as commands, the FIFO drains faster
        //      than the pixel clock allows, and the IRQ handler can no longer
        //      keep the chain fed, which keeps it out of phase. Latches
        //      resync_requested for the next iteration.
        //
        // Originally these checks were gated on dvi_mode (signal loss was
        // only ever observed in DVI), but they are now run unconditionally
        // for HDMI as a safety net.
        //
        // hstx_resync() resets the HSTX block (hstx_configure): toggling
        // CSR.EN alone leaves the FIFO and the expander state in place, and
        // a resync built on that kept the output in the over-rate state.
        //
        // All elapsed-time comparisons use uint32_t subtraction, which is
        // safe across the ~71 min wrap of time_us_32().
        // ----------------------------------------------------------------

        uint32_t now = time_us_32();
        uint32_t current_count = video_frame_count;

        // Stuck-frame watchdog: refresh the "last progress" timestamp
        // whenever the IRQ-driven frame counter has moved forward.
        if (current_count != last_frame_count_seen)
        {
            last_frame_count_seen = current_count;
            last_frame_us = now;
        }

#if HSTX_DEBUG
        // 1 Hz diagnostic dump: frame/IRQ rates plus a snapshot of every
        // clock and HSTX/DMA register relevant to debugging a wedge.
        if ((now - rate_last_us) >= 1000000u)
        {
            uint32_t d_us = now - rate_last_us;
            uint32_t d_frames = current_count - rate_last_frames;
            uint32_t d_irqs = irq_count - rate_last_irqs;
            uint32_t late = late_pixel_reloads;
            printf("video rate: %lu frames/s, %lu irqs/s (dvi=%d) late_px=%lu (+%lu/s) clk_sys=%lu clk_hstx=%lu csr=%08lx resync=%d di_lvl=%lu underrun=%lu (+%lu/s)\n",
                   (unsigned long)((uint64_t)d_frames * 1000000u / d_us),
                   (unsigned long)((uint64_t)d_irqs * 1000000u / d_us),
                   dvi_mode ? 1 : 0,
                   (unsigned long)late,
                   (unsigned long)(late - rate_last_late),
                   (unsigned long)clock_get_hz(clk_sys),
                   (unsigned long)clock_get_hz(clk_hstx),
                   (unsigned long)hstx_ctrl_hw->csr,
                   resync_count,
                   (unsigned long)hstx_di_queue_get_level(),
                   (unsigned long)hstx_di_queue_get_underrun_count(),
                   (unsigned long)hstx_di_queue_get_underrun_delta());
            printf("  hstx_div=%08lx exp_sh=%08lx exp_tmds=%08lx ping_ctrl=%08lx pong_ctrl=%08lx\n",
                   (unsigned long)clocks_hw->clk[clk_hstx].div,
                   (unsigned long)hstx_ctrl_hw->expand_shift,
                   (unsigned long)hstx_ctrl_hw->expand_tmds,
                   (unsigned long)dma_hw->ch[DMACH_PING].al1_ctrl,
                   (unsigned long)dma_hw->ch[DMACH_PONG].al1_ctrl);
            uint32_t fc_sys_khz = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_SYS);
            uint32_t fc_hstx_khz = frequency_count_khz(CLOCKS_FC0_SRC_VALUE_CLK_HSTX);
            printf("  sys_ctrl=%08lx sys_div=%08lx pll_fbdiv=%lu pll_prim=%08lx fc_sys=%lu kHz fc_hstx=%lu kHz\n",
                   (unsigned long)clocks_hw->clk[clk_sys].ctrl,
                   (unsigned long)clocks_hw->clk[clk_sys].div,
                   (unsigned long)pll_sys_hw->fbdiv_int,
                   (unsigned long)pll_sys_hw->prim,
                   (unsigned long)fc_sys_khz,
                   (unsigned long)fc_hstx_khz);
            rate_last_us = now;
            rate_last_frames = current_count;
            rate_last_irqs = irq_count;
            rate_last_late = late;
        }
#endif

        // Over-rate watchdog: once per second, compute fps over the elapsed
        // window. Above VIDEO_OUTPUT_OVERRATE_FPS the DMA chain has drifted
        // and the recovery is queued for this iteration's resync block.
        if ((now - overrate_last_us) >= 1000000u)
        {
            uint32_t d_us = now - overrate_last_us;
            uint32_t d_frames = current_count - overrate_last_frames;
            uint32_t fps = (uint32_t)((uint64_t)d_frames * 1000000u / d_us);
            if (fps > VIDEO_OUTPUT_OVERRATE_FPS)
            {
                resync_requested = true;
            }
            overrate_last_us = now;
            overrate_last_frames = current_count;
        }

        // Trigger recovery if either watchdog has fired. The DMA IRQ is
        // masked across hstx_resync() so it cannot observe the chain in a
        // half-rebuilt state, then all watchdog baselines are reset so the
        // next iteration measures fresh post-recovery progress.
        bool stall_wd = (now - last_frame_us) > VIDEO_OUTPUT_WATCHDOG_US;
        bool do_resync = resync_requested || stall_wd;

        if (do_resync)
        {
            // Which watchdog fired matters for diagnosis: "stall" means the
            // DMA IRQ stopped feeding the chain (missed deadline / wedge),
            // "overrate" means the ping/pong chain drifted and is consuming
            // buffers faster than the pixel clock allows.
            const char *cause = (resync_requested && stall_wd) ? "overrate+stall"
                                : (resync_requested ? "overrate" : "stall");
            resync_count++;
            irq_set_enabled(DMA_IRQ_0, false);
            hstx_resync();
            resync_requested = false;
            irq_set_enabled(DMA_IRQ_0, true);
            last_frame_us = time_us_32();
            last_frame_count_seen = video_frame_count;
            overrate_last_us = last_frame_us;
            overrate_last_frames = video_frame_count;
            printf("HSTX resync performed! cause=%s di_level=%lu Total resyncs since boot: %d\n",
                   cause, (unsigned long)hstx_di_queue_get_level(), resync_count);
        }

        if (background_task) {
            background_task();
        }
        tight_loop_contents();
    }
}

void pico_hdmi_set_audio_sample_rate(uint32_t sample_rate)
{
    configure_audio_packets(sample_rate);
}

/// @brief Returns the number of times the video output has auto-resynced
/// (via hstx_resync()) since boot. This can be used to detect if the output is having trouble
/// keeping up and is frequently resyncing.
/// @param  
/// @return /
int get_video_output_resync_count(void)
{
    return resync_count;
}


