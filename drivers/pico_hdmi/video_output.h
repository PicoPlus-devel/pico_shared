#ifndef VIDEO_OUTPUT_H
#define VIDEO_OUTPUT_H

#include <stdbool.h>
#include <stdint.h>

// ============================================================================
// Video Output Configuration
// ============================================================================

// Video mode selection (define VIDEO_MODE_320x240 before including this header)
#ifdef VIDEO_MODE_320x240

// 1280x240 @ 60Hz - True 240p (Quad Clock Rate)
// Pixel Clock: 25.2 MHz (15kHz scan rate)
// H_TOTAL = 1600 pixels, V_TOTAL = 262 lines
// Active: 1280 (320x4), Front: 32 (8x4), Sync: 192 (48x4), Back: 96 (24x4)
#define MODE_H_FRONT_PORCH 32
#define MODE_H_SYNC_WIDTH 192
#define MODE_H_BACK_PORCH 96
#define MODE_H_ACTIVE_PIXELS 1280

#define MODE_V_FRONT_PORCH 4
#define MODE_V_SYNC_WIDTH 4
#define MODE_V_BACK_PORCH 14
#define MODE_V_ACTIVE_LINES 240

// HSTX clock divider: clk_sys / 1 = 126 MHz -> 25.2 MHz pixel clock (with CSR_CLKDIV=5)
#define MODE_HSTX_CLK_DIV 1
#define MODE_HSTX_CSR_CLKDIV 5

#else

// 640x480 @ 60Hz (VIC 1) - Default mode
// Pixel clock: 25.2 MHz
#define MODE_H_FRONT_PORCH 16
#define MODE_H_SYNC_WIDTH 96
#define MODE_H_BACK_PORCH 48
#define MODE_H_ACTIVE_PIXELS 640

#define MODE_V_FRONT_PORCH 10
#define MODE_V_SYNC_WIDTH 2
#define MODE_V_BACK_PORCH 33
#define MODE_V_ACTIVE_LINES 480

// HSTX clock divider: 1 (no division)
#define MODE_HSTX_CLK_DIV 1
#define MODE_HSTX_CSR_CLKDIV 5

#endif

#define MODE_H_TOTAL_PIXELS (MODE_H_FRONT_PORCH + MODE_H_SYNC_WIDTH + MODE_H_BACK_PORCH + MODE_H_ACTIVE_PIXELS)
#define MODE_V_TOTAL_LINES (MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH + MODE_V_ACTIVE_LINES)

// ============================================================================
// Output resolution, chosen at run time
// ============================================================================
//
// The MODE_* defines above are the 480p mode. They also size the line buffers
// (MODE_H_ACTIVE_PIXELS / 2 words), and code written for 480p only (custom
// frame sizes, zoom, apps with their own scanline callback) keeps using them.
//
// video_output_set_resolution() can pick 720p instead, before
// video_output_init(). The line buffers keep their 320 words: the TMDS
// expander turns each word into 3 (720p) or 4 (720p Stretch) pixels instead of
// 2, so a scanline callback writes the same words as at 480p. Each
// framebuffer row then covers 3 output lines instead of 2 (240 x 3 = 720).
//
// 720p runs CEA VIC 4 line and frame rates (45 kHz, 60 Hz) at a 73.8 MHz
// pixel clock (clk_hstx 369 MHz, PLL_USB) with a front porch of 100 instead
// of 110: the exact 74.25 MHz cannot be made from the 12 MHz crystal, and
// 73.8 MHz keeps the frame rate at exactly 60 Hz, like 480p, so frame pacing
// and the audio clock (ACR) stay exact. The caller sets clk_hstx.
typedef enum {
    VIDEO_RES_480P = 0,         // 640x480 @ 60 Hz (VIC 1), 2 pixels per word
    VIDEO_RES_720P = 1,         // 1280x720 @ 60 Hz (VIC 4), 3 pixels per word: 960 wide, black borders of 160
    VIDEO_RES_720P_STRETCH = 2, // 1280x720 @ 60 Hz (VIC 4), 4 pixels per word: the full width
} video_resolution_t;

// The timing of the current resolution. Read-only outside video_output.c.
typedef struct {
    uint16_t h_front_porch, h_sync_width, h_back_porch, h_active_pixels;
    uint16_t v_front_porch, v_sync_width, v_back_porch, v_active_lines;
    uint16_t v_total_lines;  // the four above
    uint16_t v_active_start; // first active line: v_total_lines - v_active_lines
    uint16_t lines_per_row;  // output lines per framebuffer row: 2 (480p) or 3 (720p)
    uint16_t tmds_pixels;    // pixels the line-buffer words make: 640, 960 or 1280
    uint16_t border;         // black pixels left and right of those (720p: 160)
    uint16_t line_words;     // words per pixel run: the 320 pixel words (+ 2 for the right border)
    uint8_t enc_shifts;      // pixels per word (TMDS expander ENC_N_SHIFTS)
    uint8_t positive_sync;   // 720p: positive hsync and vsync; 480p: negative
    uint8_t island_in_hsync; // 480p: data islands inside the hsync pulse; 720p: after it (40 px is too narrow)
    uint8_t vic;             // CEA video code for the AVI InfoFrame
    uint32_t pixel_khz;      // pixel clock = clk_hstx / 5
} video_timing_t;

extern video_timing_t video_timing;

/**
 * Select the output resolution. Call before video_output_init(), with
 * clk_hstx already at 5 x the pixel clock of that resolution (480p 126 MHz,
 * 720p 369 MHz). The default is VIDEO_RES_480P.
 */
void video_output_set_resolution(video_resolution_t res);
video_resolution_t video_output_get_resolution(void);

// Frame dimensions (set via video_output_init)
extern uint16_t frame_width;
extern uint16_t frame_height;

// ============================================================================
// Global State
// ============================================================================

extern volatile uint32_t video_frame_count;

// ============================================================================
// Public Interface
// ============================================================================

typedef void (*video_output_task_fn)(void);
typedef void (*video_output_vsync_cb_t)(void);

/**
 * Scanline Callback:
 * Called by the video output system when it needs pixel data for a scanline.
 *
 * @param v_scanline The current vertical scanline (0 to MODE_V_TOTAL_LINES - 1)
 * @param active_line The current active video line (0 to MODE_V_ACTIVE_LINES - 1),
 *                    only valid if active_video is true.
 * @param line_buffer Buffer to fill with MODE_H_ACTIVE_PIXELS RGB565 pixels (packed as uint32_t pairs).
 *                    The buffer MUST be filled with (MODE_H_ACTIVE_PIXELS / 2) uint32_t words.
 *                    - 640x480 mode: 640 pixels = 320 uint32_t words
 *                    - 720p (video_output_set_resolution): the same 320 words, each shown
 *                      3 or 4 pixels wide (low half, high half, low half[, high half])
 *                    - 320x240 mode: 1280 pixels = 640 uint32_t words (4x pixel repetition)
 */
typedef void (*video_output_scanline_cb_t)(uint32_t v_scanline, uint32_t active_line, uint32_t *line_buffer);

/**
 * Initialize HSTX and DMA for video output.
 * @param width Framebuffer width in pixels (e.g., 320)
 * @param height Framebuffer height in pixels (e.g., 240)
 */
void video_output_init(uint16_t width, uint16_t height);

/**
 * Tear down the HSTX video output. Disables and unclaims the DMA channels
 * + IRQ that video_output_init / video_output_core1_run installed so a
 * subsequent re-init can reclaim them. Must be called from core0 only,
 * after core1's loop has been stopped or is about to be reset.
 */
void video_output_stop(void);

/**
 * Register the scanline callback.
 */
void video_output_set_scanline_callback(video_output_scanline_cb_t cb);

/**
 * Register a VSYNC callback, called once per frame at the start of vertical sync.
 */
void video_output_set_vsync_callback(video_output_vsync_cb_t cb);

/**
 * Register a background task to run in the Core 1 loop.
 * This is typically used for audio processing.
 */
void video_output_set_background_task(video_output_task_fn task);

/**
 * Get DVI mode status.
 * @return true if DVI mode (no HDMI audio), false if HDMI mode
 */
bool video_output_get_dvi_mode(void);

/**
 * Set DVI mode.
 * When enabled, disables all HDMI Data Islands (no audio output).
 * Some monitors have trouble syncing with HDMI Data Islands.
 * Default: false (HDMI mode with audio).
 * @param enabled true for DVI mode, false for HDMI mode with audio
 */
void video_output_set_dvi_mode(bool enabled);

/**
 * Core 1 entry point for video output.
 * This function does not return.
 */
void video_output_core1_run(void);

/**
 * Reconfigure HDMI audio for a different sample rate.
 * Updates ACR, Audio InfoFrame, and packet timing.
 * Can be called after video_output_init() to override the default 48kHz.
 * @param sample_rate Audio sample rate in Hz (e.g. 32000, 44100, 48000)
 */
void pico_hdmi_set_audio_sample_rate(uint32_t sample_rate);

/// Last rate passed to pico_hdmi_set_audio_sample_rate (default 48000).
uint32_t pico_hdmi_get_audio_sample_rate(void);

/**
 * Request a full HSTX + DMA resync. The request is latched and serviced by
 * the core-1 main loop, so this is safe to call from core 0 at any time.
 * A watchdog in the core-1 loop also auto-triggers a resync if the frame
 * counter stops advancing for ~500 ms.
 */
void video_output_request_resync(void);

int get_video_output_resync_count(void);

#endif // VIDEO_OUTPUT_H
