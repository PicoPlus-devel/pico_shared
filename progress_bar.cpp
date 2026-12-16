#include "progress_bar.h"

#include "FrensHelpers.h"
#include "FrensFonts.h"
#include "font_8x8.h"

// Bar geometry, fixed at compile time. The "Flashing… / <name> / Do not
// power off." text from showMessage() renders at char rows 12/14/16 (pixel
// rows 96..135). Park the bar comfortably below it at y=160..179, centred
// horizontally with a 40-pixel margin on each side.
#define PB_X       40
#define PB_Y       160
#define PB_W       240
#define PB_H       20

// The framebuffer the bar is drawn into: 320x240, one uint16_t per pixel.
#define PB_SCREEN_W 320
#define PB_SCREEN_H 240

// Percentage label, drawn in a fixed-width field just below the bar so the
// field self-clears: the text is right-aligned into PB_LBL_CHARS cells and
// every cell (spaces included) is painted, so "100%" -> "  7%" leaves no
// stale pixels behind. y=182 gives a 2-pixel gap under the bar; the 8 glyph
// rows then end at 189, clear of image_convert's filename band at 190.
// Status line: one text row centred above the bar, full bar width.
#define PB_STATUS_CHARS (PB_W / FONT_CHAR_WIDTH)             // 30 chars
#define PB_STATUS_X     PB_X
#define PB_STATUS_Y     (PB_Y - FONT_CHAR_HEIGHT - 4)

#define PB_LBL_CHARS 4                                       // "100%"
#define PB_LBL_W     (PB_LBL_CHARS * FONT_CHAR_WIDTH)
#define PB_LBL_X     (PB_X + (PB_W - PB_LBL_W) / 2)
#define PB_LBL_Y     (PB_Y + PB_H + 2)

// Glyph table for the label: digits '0'..'9' plus '%' and ' '. Extracted from
// font_8x8[] by a constexpr initializer so the table lands in .data (SRAM,
// filled by the pre-main copy loop) rather than in flash -- same reason the
// renderer itself is __not_in_flash_func. Nothing here is read from XIP at
// draw time.
// The whole printable ASCII range, not just digits: the status line below
// draws arbitrary text (phase, cart name) from the flash callback, so every
// glyph it might need has to already be in SRAM. FONT_N_CHARS * 8 = 760 bytes
// of .data, filled by the pre-main copy loop.
#define PB_GLYPH_COUNT  FONT_N_CHARS

struct PbGlyphs { uint8_t rows[PB_GLYPH_COUNT][FONT_CHAR_HEIGHT]; };

static constexpr PbGlyphs pb_make_glyphs()
{
    PbGlyphs g{};
    for (int i = 0; i < PB_GLYPH_COUNT; i++) {
        for (int r = 0; r < FONT_CHAR_HEIGHT; r++) {
            // Same indexing as getcharslicefrom8x8font(): the font is stored
            // row-major across all characters.
            g.rows[i][r] = (uint8_t)font_8x8[i + r * FONT_N_CHARS];
        }
    }
    return g;
}

// Map a character to a glyph index, falling back to space.
static inline int pb_glyph_index(char c)
{
    int i = (int)(unsigned char)c - FONT_FIRST_ASCII;
    return (i >= 0 && i < PB_GLYPH_COUNT) ? i : 0;
}

#if PROGRESS_BAR_IN_SRAM
#define PB_FUNC(name) __not_in_flash_func(name)
static PbGlyphs __not_in_flash("pb_glyphs") pb_glyphs = pb_make_glyphs();
#else
#define PB_FUNC(name) name
static const PbGlyphs pb_glyphs = pb_make_glyphs();   /* .rodata, in flash */
#endif

// The framebuffer both entry points paint into, or nullptr when this build
// has none to paint (RP2040 PicoDVI line-stream mode).
static uint16_t *PB_FUNC(pb_framebuffer)(void)
{
#if HSTX
    return (uint16_t *)hstx_getframebuffer();
#elif FRAMEBUFFERISPOSSIBLE
    if (!Frens::isFrameBufferUsed()) return nullptr;
    return Frens::framebuffer;
#else
    return nullptr;
#endif
}

// Blit one glyph. Bit 0 of a font slice is the leftmost pixel (matches
// DrawScreen() and ic_fb_draw_text_centered()).
static void PB_FUNC(pb_draw_glyph)(uint16_t *fb, int x, int y, int gi,
                                               uint16_t fg, uint16_t bg)
{
    for (int r = 0; r < FONT_CHAR_HEIGHT; r++) {
        uint16_t *dst  = fb + (y + r) * 320 + x;
        uint8_t   slice = pb_glyphs.rows[gi][r];
        for (int b = 0; b < FONT_CHAR_WIDTH; b++) {
            dst[b] = (slice & 1) ? fg : bg;
            slice >>= 1;
        }
    }
}

// __not_in_flash_func: invoked from the flash callback. During the flash op,
// core1 is still alive servicing HSTX scanlines and any code on core1's path
// is in SRAM. This function on core0 is also called between bootrom flash
// calls (XIP is restored by then) but we keep it in SRAM anyway to remove
// every code-path question.
extern "C" void PB_FUNC(progress_bar_draw)(uint32_t numer, uint32_t denom,
                                                      uint16_t col_fill,
                                                      uint16_t col_empty,
                                                      uint16_t col_border)
{
    // Pick the framebuffer pointer for whichever display backend is active.
    uint16_t *fb = pb_framebuffer();
    if (!fb) {
        (void)numer; (void)denom;
        (void)col_fill; (void)col_empty; (void)col_border;
        return;
    }

    // How much of the interior is filled?  Interior = BAR_W - 2 (subtract the
    // 1-px left + right border). Clamp so a >100% numer never overruns.
    uint32_t fill_px = (denom > 0) ? (numer * (PB_W - 2) / denom) : 0;
    if (fill_px > (uint32_t)(PB_W - 2)) fill_px = PB_W - 2;

    uint32_t pct = (denom > 0) ? (numer * 100u / denom) : 0;
    if (pct > 100) pct = 100;

    // Top + bottom borders: solid horizontal stripe.
    for (int x = 0; x < PB_W; x++) {
        fb[ PB_Y                * 320 + PB_X + x] = col_border;
        fb[(PB_Y + PB_H - 1)    * 320 + PB_X + x] = col_border;
    }

    // Interior rows: left border, filled portion, empty portion, right border.
    for (int y = 1; y < PB_H - 1; y++) {
        uint16_t *row = fb + (PB_Y + y) * 320 + PB_X;
        row[0]         = col_border;
        for (int x = 1; x <= (int)fill_px; x++)         row[x] = col_fill;
        for (int x = (int)fill_px + 1; x < PB_W - 1; x++) row[x] = col_empty;
        row[PB_W - 1]  = col_border;
    }

    // Percentage label, right-aligned into the fixed field: "  0%" .. "100%".
    // Text in the border colour on the bar-interior colour -- both callers pick
    // those two for contrast (black-on-white while flashing, white-on-grey
    // during image conversion), so the label reads as part of the bar.
    int gi[PB_LBL_CHARS];
    gi[3] = pb_glyph_index('%');
    gi[2] = pb_glyph_index((char)('0' + (pct % 10)));
    gi[1] = (pct >= 10)  ? pb_glyph_index((char)('0' + (pct / 10) % 10)) : pb_glyph_index(' ');
    gi[0] = (pct >= 100) ? pb_glyph_index((char)('0' + (pct / 100)))     : pb_glyph_index(' ');
    for (int i = 0; i < PB_LBL_CHARS; i++) {
        pb_draw_glyph(fb, PB_LBL_X + i * FONT_CHAR_WIDTH, PB_LBL_Y, gi[i],
                      col_border, col_empty);
    }
}

// Centre text in a field of `cells` glyphs starting at pixel (x, y). Every
// cell is painted, spaces included, so a shorter string never leaves the tail
// of a longer one behind. Text longer than the field is cut off.
static void PB_FUNC(pb_draw_centred)(uint16_t *fb, int x, int y, int cells,
                                     const char *text,
                                     uint16_t col_text, uint16_t col_bg)
{
    int len = 0;
    if (text) while (text[len] && len < cells) len++;
    int pad = (cells - len) / 2;

    for (int i = 0; i < cells; i++) {
        int  col = i - pad;
        char c   = (col >= 0 && col < len) ? text[col] : ' ';
        pb_draw_glyph(fb, x + i * FONT_CHAR_WIDTH, y,
                      pb_glyph_index(c), col_text, col_bg);
    }
}

// Status line, centred in a fixed-width field just above the bar so it
// self-clears. Same SRAM-only constraints as the bar -- the glyph table is in
// .data and nothing here reads flash -- so it is safe to call from a
// flash-write progress callback.
void PB_FUNC(progress_bar_draw_status)(const char *text,
                                                   uint16_t col_text,
                                                   uint16_t col_bg)
{
    uint16_t *fb = pb_framebuffer();
    if (!fb) return;
    pb_draw_centred(fb, PB_STATUS_X, PB_STATUS_Y, PB_STATUS_CHARS,
                    text, col_text, col_bg);
}

// A line of text across the full screen width (40 cells), centred, at pixel
// row y. For the message lines above the bar.
void PB_FUNC(progress_bar_draw_text)(int y, const char *text,
                                     uint16_t col_text, uint16_t col_bg)
{
    uint16_t *fb = pb_framebuffer();
    if (!fb || y < 0 || y + FONT_CHAR_HEIGHT > PB_SCREEN_H) return;
    pb_draw_centred(fb, 0, y, PB_SCREEN_W / FONT_CHAR_WIDTH,
                    text, col_text, col_bg);
}

// One glyph row (r = 0..7) of text centred in a field of `cells` glyphs at
// pixel x, the line version of pb_draw_centred().
static void pb_row_centred(uint16_t *row, int x, int r, int cells, const char *text,
                           uint16_t col_text, uint16_t col_bg)
{
    int len = 0;
    if (text) while (text[len] && len < cells) len++;
    int pad = (cells - len) / 2;
    uint16_t *dst = row + x;
    for (int i = 0; i < cells; i++) {
        int     col   = i - pad;
        char    c     = (col >= 0 && col < len) ? text[col] : ' ';
        uint8_t slice = pb_glyphs.rows[pb_glyph_index(c)][r];
        for (int b = 0; b < FONT_CHAR_WIDTH; b++) {
            *dst++ = (slice & 1) ? col_text : col_bg;
            slice >>= 1;
        }
    }
}

void progress_bar_render_row(uint16_t *row, int y, const progress_bar_screen_t *s)
{
    for (int x = 0; x < PB_SCREEN_W; x++)
        row[x] = s->col_bg;

    for (int k = 0; k < 3; k++) {
        int r = y - s->text_y[k];
        if (r >= 0 && r < FONT_CHAR_HEIGHT)
            pb_row_centred(row, 0, r, PB_SCREEN_W / FONT_CHAR_WIDTH, s->text[k],
                           s->col_text, s->col_bg);
    }
    if (y >= PB_STATUS_Y && y < PB_STATUS_Y + FONT_CHAR_HEIGHT)
        pb_row_centred(row, PB_STATUS_X, y - PB_STATUS_Y, PB_STATUS_CHARS, s->status,
                       s->col_text, s->col_bg);

    // The bar, as progress_bar_draw() paints it: border in the text colour,
    // the empty part in the background colour.
    if (y >= PB_Y && y < PB_Y + PB_H) {
        uint16_t *bar = row + PB_X;
        if (y == PB_Y || y == PB_Y + PB_H - 1) {
            for (int x = 0; x < PB_W; x++) bar[x] = s->col_text;
        } else {
            uint32_t fill_px = (s->denom > 0) ? (uint32_t)((uint64_t)s->numer * (PB_W - 2) / s->denom) : 0;
            if (fill_px > (uint32_t)(PB_W - 2)) fill_px = PB_W - 2;
            bar[0] = s->col_text;
            for (int x = 1; x <= (int)fill_px; x++) bar[x] = s->col_fill;
            bar[PB_W - 1] = s->col_text;
        }
    }

    if (y >= PB_LBL_Y && y < PB_LBL_Y + FONT_CHAR_HEIGHT) {
        uint32_t pct = (s->denom > 0) ? (uint32_t)((uint64_t)s->numer * 100u / s->denom) : 0;
        if (pct > 100) pct = 100;
        char lbl[PB_LBL_CHARS + 1];
        lbl[0] = (pct >= 100) ? (char)('0' + pct / 100) : ' ';
        lbl[1] = (pct >= 10) ? (char)('0' + (pct / 10) % 10) : ' ';
        lbl[2] = (char)('0' + pct % 10);
        lbl[3] = '%';
        lbl[4] = 0;
        // pb_row_centred() would centre a string, the label is right-aligned
        // in its field by its spaces: all four cells are drawn.
        uint16_t *dst = row + PB_LBL_X;
        for (int i = 0; i < PB_LBL_CHARS; i++) {
            uint8_t slice = pb_glyphs.rows[pb_glyph_index(lbl[i])][y - PB_LBL_Y];
            for (int b = 0; b < FONT_CHAR_WIDTH; b++) {
                *dst++ = (slice & 1) ? s->col_text : s->col_bg;
                slice >>= 1;
            }
        }
    }
}
