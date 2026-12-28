// ILI9341 scan-out engine. See ili9341_scan.h.
//
// When a send may start. Let N be the panel's lines per refresh (porches included), T_line one
// line, T_page the time to write one page of the send (its height in pixels on the bus), P the
// number of pages in the send, and d how many lines the refresh is past the first page of the
// send when it starts (0..N-1). The refresh moves 1 page per T_line, the writer 1 per T_page.
//   Refresh faster than the writer (T_page > T_line, the usual case): the refresh gains
//   G = P * (T_page - T_line) / T_line lines over the send. Started just behind the refresh
//   (d >= margin), the writer never catches it; the refresh must also not come round again and
//   overtake the writer: d <= N - G - margin.
//   Writer faster: G = P * (T_line - T_page) / T_line; the refresh must be far enough ahead that
//   the writer does not reach it (d >= G + margin), and not about to re-enter (d <= N - margin).
// For a 256x224 window at 64 MHz that is about 88% of all moments, for 320x240 about 78%; else
// the engine waits for the window to open, at most a few ms.
//
// The panel can lose its set-up while the board runs on (a dip in the supply when a USB device
// starts to charge resets it: the screen is lit white). Its scan line then stands still, so no
// safe moment comes: a send waits at most two refreshes. The panel's state (RDDPM) is checked
// then, and once a second before a send; a panel found reset is set up again in steps
// (ili9341_recover_step), and the next send covers the whole screen.
//
// Interrupts, all on the core that called lcd_scan_core_start():
//   DMA_IRQ_0        a block went out: start the next, transpose the one after.
//   TIMER1 alarm 1   the safe moment came / ON_DEMAND idle refresh / send watchdog / the next
//                    step of setting the panel up again.
//   TIMER1 alarm 2   forced by the other core: a present, a view or a mode change.
// All three run at the same priority, so none interrupts another.
#include "ili9341_scan.h"
#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/structs/timer.h"

#define BLOCK_PAGES 8
#define ALARM_PHASE 1
#define ALARM_KICK 2
#define ENGINE_IRQ_PRIORITY 0x40

// two transpose buffers: 8 pages of up to 240 pixels
static uint16_t buf[2][BLOCK_PAGES * ILI9341_HEIGHT] __attribute__((aligned(4)));

// ---- requests from any core (under lock) ----
static spin_lock_t *lock;
static struct
{
    lcd_source_t src;
    lcd_rect_t dst;
    bool flip_x;
} req;
static volatile uint32_t req_seq;
static volatile bool present_pending;
static bool present_full;
static lcd_rect_t present_rect;
static volatile lcd_scan_mode_t mode = LCD_SCAN_CONTINUOUS;

// ---- the view in use (engine only) ----
// volatile: lcd_scan_set_view_sync waits on core0 until the engine (core1) adopts the view
static volatile uint32_t view_seq;
static lcd_source_t vs;
static lcd_rect_t vd;     // where the source goes, clipped to the screen
static bool v_identity;   // 1:1, 16-bit pixels, no row map: the fast transposer applies
static bool v_rowblend;   // columns 1:1, rows fewer than the source's, blended: tp8b applies
static bool v_blend;      // rows or columns fewer than the source's: blended (pq, rq)
static bool v_by;         // rows fewer than the source's, blended (rq)
static bool flip_x;
static bool need_clear;   // the next send covers the whole screen (black outside vd)
static int16_t pmap[ILI9341_WIDTH];  // per x in vd: source column
static int16_t rmap[ILI9341_HEIGHT]; // per y in vd: source row, -1 black
static uint8_t pq[ILI9341_WIDTH];    // per x in vd: weight of source column pmap + 1, in eighths
static uint8_t rq[ILI9341_HEIGHT];   // per y in vd: weight of source row rmap + 1, in eighths

// ---- the send (engine only) ----
enum
{
    ST_IDLE,
    ST_WAIT,
    ST_SEND,
    ST_RECOVER // the panel is being set up again
};
enum
{
    A1_NONE,
    A1_PHASE,
    A1_IDLE,
    A1_WATCHDOG,
    A1_RECOVER
};
#define PANEL_CHECK_US 1000000u // the panel's state is read at most this often before a send
static volatile int state = ST_IDLE;
static volatile bool halted; // lcd_scan_halt(): send nothing until lcd_scan_core_start()
static int alarm1_use = A1_NONE;
static volatile bool src_in_use; // the running send still has to read the source
static uint dma_ch;
static int send_x0, send_y0, send_w, send_h;
static bool send_clear;
static int blk_next, blk_count, dma_buf, ready_buf;
static int blk_pages[2];
static uint32_t send_t0;
static bool waited;
static uint32_t wait_t0;

// ---- timing ----
static int phase_first = -1; // refresh line of page 0; -1: the panel's VBP
static int phase_margin = 4;
static int forced_phase = -1;
static uint32_t idle_refresh_us = 100000;
static uint32_t px_ns_q8; // ns * 256 per pixel on the bus
static lcd_scan_stats_t st;
static const ili9341_info_t *info; // the panel's timing (ili9341_get_info is in flash)
static bool wait_refresh;          // the send waiting for its moment is an idle refresh
static uint32_t last_start_us;     // when the last send started (now_us)
static bool panel_lost;            // found reset: set it up again before the next send
static int recover_step;           // the next ili9341_recover_step()
static uint32_t check_us;          // when the panel's state was last read (now_us)

// ---------------------------------------------------------------------------------------------
// helpers (RAM)

static __force_inline uint32_t now_us(void)
{
    return timer1_hw->timerawl;
}

static __force_inline void alarm_at(uint n, uint32_t t)
{
    timer1_hw->alarm[n] = t;
    if ((int32_t)(t - timer1_hw->timerawl) <= 0)
        hw_set_bits(&timer1_hw->intf, 1u << n);
}

static __force_inline void alarm_cancel(uint n)
{
    timer1_hw->armed = 1u << n;
    hw_clear_bits(&timer1_hw->intf, 1u << n);
    timer1_hw->intr = 1u << n;
}

static __force_inline void kick(void)
{
    hw_set_bits(&timer1_hw->intf, 1u << ALARM_KICK);
}

static __force_inline uint16_t c555(uint32_t v)
{
    return (uint16_t)(((v & 0x7FE0u) << 1) | (v & 0x1Fu));
}

static __force_inline uint32_t c555x2(uint32_t w)
{
    return ((w & 0x7FE07FE0u) << 1) | (w & 0x001F001Fu);
}

static void __not_in_flash_func(zero16)(uint16_t *p, int n)
{
    volatile uint16_t *v = p; // volatile: no call to memset in flash
    for (int i = 0; i < n; i++)
        v[i] = 0;
}

// n pixels of page x from row y on, outside the view: black, or the picture around it
static void __not_in_flash_func(outside)(uint16_t *p, int x, int y, int n)
{
#if HSTX_ZOOM
    if (vs.around)
    {
        const uint16_t *s = vs.around + y * ILI9341_WIDTH + x;
        for (int i = 0; i < n; i++, s += ILI9341_WIDTH)
            p[i] = c555(*s);
        return;
    }
#else
    (void)x;
    (void)y;
#endif
    zero16(p, n);
}

static bool rect_clip(lcd_rect_t *r)
{
    int x0 = r->x, y0 = r->y, x1 = r->x + r->w, y1 = r->y + r->h;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > ILI9341_WIDTH)
        x1 = ILI9341_WIDTH;
    if (y1 > ILI9341_HEIGHT)
        y1 = ILI9341_HEIGHT;
    r->x = (int16_t)x0;
    r->y = (int16_t)y0;
    r->w = (int16_t)(x1 > x0 ? x1 - x0 : 0);
    r->h = (int16_t)(y1 > y0 ? y1 - y0 : 0);
    return r->w > 0 && r->h > 0;
}

static void __not_in_flash_func(rect_intersect)(lcd_rect_t *r, const lcd_rect_t *b)
{
    int x0 = r->x > b->x ? r->x : b->x;
    int y0 = r->y > b->y ? r->y : b->y;
    int x1 = r->x + r->w < b->x + b->w ? r->x + r->w : b->x + b->w;
    int y1 = r->y + r->h < b->y + b->h ? r->y + r->h : b->y + b->h;
    r->x = (int16_t)x0;
    r->y = (int16_t)y0;
    r->w = (int16_t)(x1 > x0 ? x1 - x0 : 0);
    r->h = (int16_t)(y1 > y0 ? y1 - y0 : 0);
}

static void __not_in_flash_func(rect_union)(lcd_rect_t *r, const lcd_rect_t *b)
{
    int x0 = r->x < b->x ? r->x : b->x;
    int y0 = r->y < b->y ? r->y : b->y;
    int x1 = r->x + r->w > b->x + b->w ? r->x + r->w : b->x + b->w;
    int y1 = r->y + r->h > b->y + b->h ? r->y + r->h : b->y + b->h;
    r->x = (int16_t)x0;
    r->y = (int16_t)y0;
    r->w = (int16_t)(x1 - x0);
    r->h = (int16_t)(y1 - y0);
}

// Take a requested view. Only between sends.
// Screen pixel i of n_dst, n_src > n_dst source pixels: the source pixel r it starts from, and in
// *q the weight of pixel r + 1, in eighths (0: pixel r alone).
//   Up to 1.5 source pixels a screen pixel: the two around its centre, by distance.
//   More (CPS1's 384 rows on 240): the two adjacent ones that cover most of the screen pixel, by
//   how much each covers. By distance, a quarter of the rows would get no more than a quarter of
//   the weight anywhere, and a thin line on one of them would almost vanish.
static inline __attribute__((always_inline)) int16_t scale_pos(int i, int n_src, int n_dst, uint32_t *q)
{
    int r;
    uint32_t w;
    if (2 * n_src < 3 * n_dst)
    {
        const int num = (2 * i + 1) * n_src - n_dst; // the centre, in 1/(2 n_dst) of a source pixel
        const int den = 2 * n_dst;
        r = num / den;
        w = (uint32_t)(((num % den) * 8 + n_dst) / den);
    }
    else
    {
        // the screen pixel spans [s, s + n_src), in units of which a source pixel has n_dst
        const int s = i * n_src;
        const int a = s / n_dst;
        int ca = (a + 1) * n_dst - s; // of pixel a
        if (ca > n_src)
            ca = n_src;
        const int rest = n_src - ca;
        int c0, c1; // of pixels r and r + 1
        if (rest <= n_dst)
        {
            r = a;
            c0 = ca;
            c1 = rest;
        }
        else
        {
            // three pixels, the middle one whole: the larger end with it
            const int cc = rest - n_dst;
            r = ca >= cc ? a : a + 1;
            c0 = ca >= cc ? ca : n_dst;
            c1 = ca >= cc ? n_dst : cc;
        }
        w = (uint32_t)((c1 * 8 + (c0 + c1) / 2) / (c0 + c1));
    }
    if (w == 8)
    {
        r++;
        w = 0;
    }
    if (r >= n_src - 1)
    {
        r = n_src - 1;
        w = 0;
    }
    *q = w;
    return (int16_t)r;
}

// Per channel, the average of a and b, rounded down; two pixels a word, or one in the low half.
// m = 0x7BDE7BDE for RGB555, 0xF7DEF7DE for RGB565: each channel's lowest bit is left out before
// halving, so channels do not spill into each other. Exact for a == b.
static inline __attribute__((always_inline)) uint32_t avg2(uint32_t a, uint32_t b, uint32_t m)
{
    return (a & b) + (((a ^ b) & m) >> 1);
}

// a blended with b, b weighted q eighths (1..7): halved towards a or b once per bit of q, from
// the lowest up.
static inline __attribute__((always_inline)) uint32_t blend_q(uint32_t a, uint32_t b, uint32_t q, uint32_t m)
{
    uint32_t v;
    if (q & 1)
    {
        v = avg2(a, b, m);
        v = avg2(v, (q & 2) ? b : a, m);
        return avg2(v, (q & 4) ? b : a, m);
    }
    if (q & 2)
    {
        v = avg2(a, b, m);
        return avg2(v, (q & 4) ? b : a, m);
    }
    return avg2(a, b, m);
}

static void __not_in_flash_func(adopt_view)(void)
{
    if (req_seq == view_seq)
        return;
    lcd_rect_t ud;
    uint32_t save = spin_lock_blocking(lock);
    vs = req.src;
    ud = req.dst;
    const bool fx = req.flip_x;
    view_seq = req_seq;
    spin_unlock(lock, save);

    vd = ud;
    int x0 = vd.x, y0 = vd.y;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    int x1 = vd.x + vd.w, y1 = vd.y + vd.h;
    if (x1 > ILI9341_WIDTH)
        x1 = ILI9341_WIDTH;
    if (y1 > ILI9341_HEIGHT)
        y1 = ILI9341_HEIGHT;
    vd.x = (int16_t)x0;
    vd.y = (int16_t)y0;
    vd.w = (int16_t)(x1 > x0 ? x1 - x0 : 0);
    vd.h = (int16_t)(y1 > y0 ? y1 - y0 : 0);
    const int ox = vd.x - ud.x, oy = vd.y - ud.y;
    // A picture made smaller (a tall arcade canvas, one wider than the screen) leaves no row or
    // column out: a screen pixel blends two source pixels, weighted in eighths (scale_pos), as
    // the HDMI driver blends rows (hstx_scale.h). Otherwise the nearest source pixel, so an
    // enlarged picture (zoom) keeps sharp pixels. IDX8 blends the colours its indices stand for
    // (a 640x480 game on the 320x240 screen).
    const bool bx = vs.w > ud.w;
    const bool by = vs.h > ud.h && !vs.rowmap;
    // volatile: the weights are all 0 when not blending, and GCC would make that a call to
    // memset, which is in flash
    volatile uint8_t *const pqv = pq, *const rqv = rq;
    for (int i = 0; i < vd.w; i++)
    {
        uint32_t q = 0;
        pmap[i] = bx ? scale_pos(i + ox, vs.w, ud.w, &q) : (int16_t)(((2 * (i + ox) + 1) * vs.w) / (2 * ud.w));
        pqv[i] = (uint8_t)q;
    }
    for (int j = 0; j < vd.h; j++)
    {
        uint32_t q = 0;
        if (by)
            rmap[j] = scale_pos(j + oy, vs.h, ud.h, &q);
        else
        {
            const int r = ((2 * (j + oy) + 1) * vs.h) / (2 * ud.h);
            rmap[j] = vs.rowmap ? vs.rowmap[r] : (int16_t)r;
        }
        rqv[j] = (uint8_t)q;
    }
    v_identity = vs.w == ud.w && vs.h == ud.h && !vs.rowmap && vs.fmt != LCD_FMT_IDX8;
    v_rowblend = vs.w == ud.w && by && vs.fmt != LCD_FMT_IDX8;
    v_blend = bx || by;
    v_by = by;
    flip_x = fx;
    // anything outside the view is painted black once
    need_clear = true;
}

// ---------------------------------------------------------------------------------------------
// transposer (RAM)

// Row j of 8 pages (h pixels each, from out) from the 8 pixels a..d, ascending (rev: descending).
static inline __attribute__((always_inline)) void put8(uint16_t *out, int h, int j, uint32_t a, uint32_t b,
                                                       uint32_t c, uint32_t d, bool rev, bool is555)
{
    if (is555)
    {
        a = c555x2(a);
        b = c555x2(b);
        c = c555x2(c);
        d = c555x2(d);
    }
    if (!rev)
    {
        out[j] = (uint16_t)a;
        out[h + j] = (uint16_t)(a >> 16);
        out[2 * h + j] = (uint16_t)b;
        out[3 * h + j] = (uint16_t)(b >> 16);
        out[4 * h + j] = (uint16_t)c;
        out[5 * h + j] = (uint16_t)(c >> 16);
        out[6 * h + j] = (uint16_t)d;
        out[7 * h + j] = (uint16_t)(d >> 16);
    }
    else
    {
        out[j] = (uint16_t)(d >> 16);
        out[h + j] = (uint16_t)d;
        out[2 * h + j] = (uint16_t)(c >> 16);
        out[3 * h + j] = (uint16_t)c;
        out[4 * h + j] = (uint16_t)(b >> 16);
        out[5 * h + j] = (uint16_t)b;
        out[6 * h + j] = (uint16_t)(a >> 16);
        out[7 * h + j] = (uint16_t)a;
    }
}

// 8 pages from 8 source columns at p, ascending (rev: descending, p = the lowest column),
// h rows of stride pixels. p 4-byte aligned, stride even.
static inline __attribute__((always_inline)) void tp8(uint16_t *out, const uint16_t *p, uint32_t stride, int h,
                                                      bool rev, bool is555)
{
    const uint32_t *s = (const uint32_t *)p;
    const uint32_t st32 = stride >> 1;
    for (int j = 0; j < h; j++, s += st32)
        put8(out, h, j, s[0], s[1], s[2], s[3], rev, is555);
}

// As tp8, for a view with fewer rows than its source (v_rowblend): row j blends source rows
// rm[j] and rm[j] + 1, the latter weighted rq[j] eighths. p = the column in source row 0.
static inline __attribute__((always_inline)) void tp8b(uint16_t *out, const uint16_t *p, uint32_t stride,
                                                       const int16_t *rm, const uint8_t *rw, int h, bool rev,
                                                       bool is555)
{
    const uint32_t m = is555 ? 0x7BDE7BDEu : 0xF7DEF7DEu;
    const uint32_t st32 = stride >> 1;
    for (int j = 0; j < h; j++)
    {
        const uint32_t *s = (const uint32_t *)(p + rm[j] * stride);
        uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
        const uint32_t q = rw[j];
        if (q)
        {
            const uint32_t *t = s + st32;
            a = blend_q(a, t[0], q, m);
            b = blend_q(b, t[1], q, m);
            c = blend_q(c, t[2], q, m);
            d = blend_q(d, t[3], q, m);
        }
        put8(out, h, j, a, b, c, d, rev, is555);
    }
}

static void __not_in_flash_func(tp8_fwd_555)(uint16_t *o, const uint16_t *p, uint32_t s, int h)
{
    tp8(o, p, s, h, false, true);
}
static void __not_in_flash_func(tp8_rev_555)(uint16_t *o, const uint16_t *p, uint32_t s, int h)
{
    tp8(o, p, s, h, true, true);
}
static void __not_in_flash_func(tp8_fwd_565)(uint16_t *o, const uint16_t *p, uint32_t s, int h)
{
    tp8(o, p, s, h, false, false);
}
static void __not_in_flash_func(tp8_rev_565)(uint16_t *o, const uint16_t *p, uint32_t s, int h)
{
    tp8(o, p, s, h, true, false);
}
static void __not_in_flash_func(tp8b_fwd_555)(uint16_t *o, const uint16_t *p, uint32_t s, const int16_t *rm,
                                              const uint8_t *rw, int h)
{
    tp8b(o, p, s, rm, rw, h, false, true);
}
static void __not_in_flash_func(tp8b_rev_555)(uint16_t *o, const uint16_t *p, uint32_t s, const int16_t *rm,
                                              const uint8_t *rw, int h)
{
    tp8b(o, p, s, rm, rw, h, true, true);
}
static void __not_in_flash_func(tp8b_fwd_565)(uint16_t *o, const uint16_t *p, uint32_t s, const int16_t *rm,
                                              const uint8_t *rw, int h)
{
    tp8b(o, p, s, rm, rw, h, false, false);
}
static void __not_in_flash_func(tp8b_rev_565)(uint16_t *o, const uint16_t *p, uint32_t s, const int16_t *rm,
                                              const uint8_t *rw, int h)
{
    tp8b(o, p, s, rm, rw, h, true, false);
}

// screen x of the k-th page of the send
static __force_inline int page_x(int k)
{
    return flip_x ? send_x0 + send_w - 1 - k : send_x0 + k;
}

// One page, any view: black outside vd, scaled, any format.
// ---- blended RGB555 pages, two rows a word (lanes: low = row j, high = row j + 1)

typedef uint32_t __attribute__((may_alias)) u32_alias;

// Per lane, a blended with b, b weighted the lane's q in eighths (qq = q0 | q1 << 16, q 0..7,
// 0 = a alone): as blend_q, halved towards a or b once per bit of q, from the lowest up, and
// with the same result.
static inline __attribute__((always_inline)) uint32_t blend_lanes(uint32_t a, uint32_t b, uint32_t qq, uint32_t m)
{
    const uint32_t d = a ^ b;
    uint32_t v = avg2(a, a ^ (d & ((qq & 0x10001u) * 0xFFFFu)), m);
    v = avg2(v, a ^ (d & (((qq >> 1) & 0x10001u) * 0xFFFFu)), m);
    return avg2(v, a ^ (d & (((qq >> 2) & 0x10001u) * 0xFFFFu)), m);
}

// One pixel: source row r (< 0: black) of column col, the next column weighted cw, the next row
// rw eighths. Not inlined: it is only used at the ends of a page, and inlined it would be
// copied into every loop below (SRAM).
static uint16_t __attribute__((noinline)) __not_in_flash_func(px_blend555)(const uint16_t *col, uint32_t stride, int r,
                                                                            uint32_t cw, uint32_t rw)
{
    if (r < 0)
        return 0;
    const uint16_t *s = col + r * stride;
    uint32_t v = cw ? blend_q(s[0], s[1], cw, 0x7BDEu) : s[0];
    if (rw)
    {
        const uint16_t *t = s + stride;
        v = blend_q(v, cw ? blend_q(t[0], t[1], cw, 0x7BDEu) : t[0], rw, 0x7BDEu);
    }
    return c555(v);
}

// Rows j..j1 (j1 - j even, q + j 4-byte aligned), not blended: column col, the next weighted
// cq (= cw | cw << 16; 0: col alone).
static inline __attribute__((always_inline)) void page_cols555(uint16_t *q, const uint16_t *col, uint32_t stride,
                                                               const int16_t *rm, int j, int j1, uint32_t cq)
{
    for (; j < j1; j += 2)
    {
        const int r0 = rm[j], r1 = rm[j + 1];
        if ((r0 | r1) < 0)
        {
            // a row map with rows outside the source (black)
            q[j] = px_blend555(col, stride, r0, cq & 7, 0);
            q[j + 1] = px_blend555(col, stride, r1, cq & 7, 0);
            continue;
        }
        const uint16_t *s0 = col + r0 * stride, *s1 = col + r1 * stride;
        uint32_t v = s0[0] | (uint32_t)s1[0] << 16;
        if (cq)
            v = blend_lanes(v, s0[1] | (uint32_t)s1[1] << 16, cq, 0x7BDE7BDEu);
        *(u32_alias *)(q + j) = c555x2(v);
    }
}

// Rows j..j1 (as page_cols555), blended (v_by: no row map, rows never black): rows rm and
// rm + 1, the latter weighted rw eighths; column col and the next, the latter weighted cq
// (= cw | cw << 16; 0: col alone).
static inline __attribute__((always_inline)) void page_rows555(uint16_t *q, const uint16_t *col, uint32_t stride,
                                                               const int16_t *rm, const uint8_t *rw, int j, int j1,
                                                               uint32_t cq)
{
    const uint32_t m = 0x7BDE7BDEu;
    for (; j < j1; j += 2)
    {
        const uint32_t w0 = rw[j], w1 = rw[j + 1];
        const uint16_t *s0 = col + rm[j] * stride, *s1 = col + rm[j + 1] * stride;
        const uint16_t *t0 = w0 ? s0 + stride : s0, *t1 = w1 ? s1 + stride : s1;
        uint32_t a = s0[0] | (uint32_t)s1[0] << 16;
        uint32_t b = t0[0] | (uint32_t)t1[0] << 16;
        if (cq)
        {
            a = blend_lanes(a, s0[1] | (uint32_t)s1[1] << 16, cq, m);
            b = blend_lanes(b, t0[1] | (uint32_t)t1[1] << 16, cq, m);
        }
        *(u32_alias *)(q + j) = c555x2(blend_lanes(a, b, w0 | w1 << 16, m));
    }
}

// n rows of a blended RGB555 page into q: two rows at a time, the odd one at either end alone.
static inline __attribute__((always_inline)) void page_blend555(uint16_t *q, const uint16_t *col, uint32_t stride,
                                                                const int16_t *rm, const uint8_t *rw, int n,
                                                                uint32_t cw)
{
    int j = 0;
    if (n > 0 && ((uintptr_t)q & 2))
    {
        q[0] = px_blend555(col, stride, rm[0], cw, rw[0]);
        j = 1;
    }
    const int j1 = j + ((n - j) & ~1);
    if (v_by)
        page_rows555(q, col, stride, rm, rw, j, j1, cw | cw << 16);
    else
        page_cols555(q, col, stride, rm, j, j1, cw | cw << 16);
    if (j1 < n)
        q[j1] = px_blend555(col, stride, rm[j1], cw, rw[j1]);
}

static void __not_in_flash_func(page_generic)(uint16_t *o, int k)
{
    const int h = send_h;
    const int x = page_x(k);
    if (x < vd.x || x >= vd.x + vd.w)
    {
        outside(o, x, send_y0, h);
        return;
    }
    const int c = pmap[x - vd.x];
    int ya = send_y0 > vd.y ? send_y0 : vd.y;
    int yb = send_y0 + h < vd.y + vd.h ? send_y0 + h : vd.y + vd.h;
    if (yb < ya)
        yb = ya;
    outside(o, x, send_y0, ya - send_y0);
    uint16_t *q = o + (ya - send_y0);
    const int16_t *rm = rmap + (ya - vd.y);
    const int n = yb - ya;
    const uint32_t stride = vs.stride;
    if (vs.fmt == LCD_FMT_IDX8 && v_blend)
    {
        // made smaller: the RGB565 colours of the indices blended, as the RGB565 path below
        const uint8_t *col = (const uint8_t *)vs.base + c;
        const uint16_t *lut = vs.lut;
        const uint32_t cw = pq[x - vd.x];
        const uint8_t *rw = rq + (ya - vd.y);
        for (int j = 0; j < n; j++)
        {
            if (rm[j] < 0)
            {
                q[j] = 0;
                continue;
            }
            const uint8_t *s = col + rm[j] * stride;
            uint32_t v = cw ? blend_q(lut[s[0]], lut[s[1]], cw, 0xF7DEu) : lut[s[0]];
            if (rw[j])
            {
                const uint8_t *t = s + stride;
                v = blend_q(v, cw ? blend_q(lut[t[0]], lut[t[1]], cw, 0xF7DEu) : lut[t[0]], rw[j], 0xF7DEu);
            }
            q[j] = (uint16_t)v;
        }
    }
    else if (vs.fmt == LCD_FMT_IDX8)
    {
        const uint8_t *col = (const uint8_t *)vs.base + c;
        const uint16_t *lut = vs.lut;
        for (int j = 0; j < n; j++)
            q[j] = rm[j] < 0 ? 0 : lut[col[rm[j] * stride]];
    }
    else if (v_blend && vs.fmt == LCD_FMT_RGB555)
        page_blend555(q, (const uint16_t *)vs.base + c, stride, rm, rq + (ya - vd.y), n, pq[x - vd.x]);
    else if (v_blend)
    {
        // blended (rows without a row map are never black)
        const uint16_t *col = (const uint16_t *)vs.base + c;
        const bool is555 = vs.fmt == LCD_FMT_RGB555;
        const uint32_t m = is555 ? 0x7BDEu : 0xF7DEu;
        const uint32_t cw = pq[x - vd.x];
        const uint8_t *rw = rq + (ya - vd.y);
        for (int j = 0; j < n; j++)
        {
            if (rm[j] < 0)
            {
                q[j] = 0;
                continue;
            }
            const uint16_t *s = col + rm[j] * stride;
            uint32_t v = cw ? blend_q(s[0], s[1], cw, m) : s[0];
            if (rw[j])
            {
                const uint16_t *t = s + stride;
                v = blend_q(v, cw ? blend_q(t[0], t[1], cw, m) : t[0], rw[j], m);
            }
            q[j] = is555 ? c555(v) : (uint16_t)v;
        }
    }
    else
    {
        const uint16_t *col = (const uint16_t *)vs.base + c;
        if (vs.fmt == LCD_FMT_RGB555)
            for (int j = 0; j < n; j++)
                q[j] = rm[j] < 0 ? 0 : c555(col[rm[j] * stride]);
        else
            for (int j = 0; j < n; j++)
                q[j] = rm[j] < 0 ? 0 : col[rm[j] * stride];
    }
    outside(q + n, x, yb, send_y0 + h - yb);
}

static void __not_in_flash_func(fill_block)(uint16_t *out, int k0, int n)
{
    if (v_identity && !send_clear && n == BLOCK_PAGES)
    {
        // pages k0..k0+7 are 8 adjacent source columns, all inside vd
        const int xa = page_x(k0);
        const int c = pmap[xa - vd.x];
        const int r = rmap[send_y0 - vd.y];
        const uint16_t *p = (const uint16_t *)vs.base + r * vs.stride + (flip_x ? c - (BLOCK_PAGES - 1) : c);
        if (!((uintptr_t)p & 3) && !(vs.stride & 1))
        {
            if (vs.fmt == LCD_FMT_RGB555)
                (flip_x ? tp8_rev_555 : tp8_fwd_555)(out, p, vs.stride, send_h);
            else
                (flip_x ? tp8_rev_565 : tp8_fwd_565)(out, p, vs.stride, send_h);
            return;
        }
    }
    else if (v_rowblend && !send_clear && n == BLOCK_PAGES)
    {
        // the same, the rows blended: the send's rows from send_y0, all inside vd
        const int xa = page_x(k0);
        const int c = pmap[xa - vd.x];
        const uint16_t *p = (const uint16_t *)vs.base + (flip_x ? c - (BLOCK_PAGES - 1) : c);
        if (!((uintptr_t)p & 3) && !(vs.stride & 1))
        {
            const int16_t *rm = rmap + (send_y0 - vd.y);
            const uint8_t *rw = rq + (send_y0 - vd.y);
            if (vs.fmt == LCD_FMT_RGB555)
                (flip_x ? tp8b_rev_555 : tp8b_fwd_555)(out, p, vs.stride, rm, rw, send_h);
            else
                (flip_x ? tp8b_rev_565 : tp8b_fwd_565)(out, p, vs.stride, rm, rw, send_h);
            return;
        }
    }
    for (int i = 0; i < n; i++)
        page_generic(out + i * send_h, k0 + i);
}

// ---------------------------------------------------------------------------------------------
// the send (RAM)

static void try_start(bool refresh);
static void go_idle(void);

static void __not_in_flash_func(dma_go)(int b)
{
    dma_hw->ch[dma_ch].read_addr = (uintptr_t)buf[b];
    dma_hw->ch[dma_ch].al1_transfer_count_trig = (uint32_t)(blk_pages[b] * send_h);
}

static void __not_in_flash_func(next_action)(void)
{
    if (halted)
    {
        state = ST_IDLE;
        return;
    }
    if (mode == LCD_SCAN_CONTINUOUS || present_pending || need_clear)
        try_start(false);
    else
        go_idle();
}

static void __not_in_flash_func(finish_send)(void)
{
    ili9341_end_window();
    const uint32_t dur = now_us() - send_t0;
    const uint32_t px = (uint32_t)send_w * (uint32_t)send_h;
    st.last_send_us = dur;
    st.sends++;
    if (px >= 4096 && dur < 100000)
    {
        // measured bus time per pixel, smoothed
        const uint32_t q8 = (((dur << 8) * 125u) / px) << 3;
        px_ns_q8 = px_ns_q8 ? (px_ns_q8 * 7 + q8) / 8 : q8;
        st.px_ns_q8 = px_ns_q8;
    }
    alarm_cancel(ALARM_PHASE);
    alarm1_use = A1_NONE;
    state = ST_IDLE;
    adopt_view();
    next_action();
}

static void __not_in_flash_func(abort_send)(void)
{
    hw_clear_bits(&dma_hw->ch[dma_ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_hw->abort = 1u << dma_ch;
    while (dma_hw->abort & (1u << dma_ch))
        tight_loop_contents();
    dma_hw->ints0 = 1u << dma_ch;
    hw_set_bits(&dma_hw->ch[dma_ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    if (!halted)
        st.aborts++;
    src_in_use = false;
    need_clear = true;
    finish_send();
}

static void __not_in_flash_func(start_send)(const lcd_rect_t *r, bool clear, bool took_present)
{
    src_in_use = true;
    __dmb();
    if (took_present)
        present_pending = false;
    if (clear)
        need_clear = false;
    // black bands only when the send is larger than the view
    send_clear = clear && (r->x != vd.x || r->y != vd.y || r->w != vd.w || r->h != vd.h);
    wait_refresh = false;
    send_x0 = r->x;
    send_y0 = r->y;
    send_w = r->w;
    send_h = r->h;
    const int p0 = flip_x ? ILI9341_WIDTH - (send_x0 + send_w) : send_x0;
    blk_count = (send_w + BLOCK_PAGES - 1) / BLOCK_PAGES;
    const uint32_t t = now_us();
    if (waited)
    {
        const uint32_t w = t - wait_t0;
        st.waits++;
        if (w > st.max_wait_us)
            st.max_wait_us = w;
        waited = false;
    }
    send_t0 = t;
    state = ST_SEND;
    ili9341_begin_window((uint16_t)p0, (uint16_t)(p0 + send_w - 1), (uint16_t)send_y0,
                         (uint16_t)(send_y0 + send_h - 1));
    blk_pages[0] = send_w < BLOCK_PAGES ? send_w : BLOCK_PAGES;
    fill_block(buf[0], 0, blk_pages[0]);
    dma_buf = 0;
    dma_go(0);
    if (blk_count > 1)
    {
        const int rest = send_w - BLOCK_PAGES;
        blk_pages[1] = rest < BLOCK_PAGES ? rest : BLOCK_PAGES;
        fill_block(buf[1], BLOCK_PAGES, blk_pages[1]);
        ready_buf = 1;
        blk_next = 2;
    }
    else
    {
        ready_buf = -1;
        blk_next = 1;
    }
    if (blk_next >= blk_count)
        src_in_use = false;
    // watchdog: three times the expected time, at least 20 ms
    uint32_t expect = (uint32_t)(((uint64_t)send_w * send_h * (px_ns_q8 ? px_ns_q8 : 256u * 260u)) >> 18);
    expect = expect * 3 + 2000;
    if (expect < 20000)
        expect = 20000;
    alarm1_use = A1_WATCHDOG;
    alarm_at(ALARM_PHASE, t + expect);
}

// Lines to wait until d (lines past the window start) is a safe start; 0 = now; -1 = no safe
// moment exists for this send (start anyway).
static int __not_in_flash_func(lines_to_safe)(int d, int n_lines, int pages, int h)
{
    if (forced_phase >= 0)
        return (forced_phase - d + n_lines) % n_lines;
    const uint32_t tl = info->line_ns;
    const uint32_t tp = (uint32_t)(((uint64_t)h * (px_ns_q8 ? px_ns_q8 : 256u * 260u)) >> 8);
    const int m = phase_margin;
    int lo, hi;
    if (tp >= tl)
    {
        const int g = (int)((uint32_t)pages * (tp - tl) / tl);
        lo = m;
        hi = n_lines - g - m;
    }
    else
    {
        const int g = (int)((uint32_t)pages * (tl - tp) / tl);
        lo = g + m;
        hi = n_lines - m;
    }
    if (hi < lo)
        return -1;
    if (d >= lo && d <= hi)
        return 0;
    return (lo - d + n_lines) % n_lines;
}

// Nothing to send after all: back to idle (ON_DEMAND: with the idle refresh armed).
static void __not_in_flash_func(go_idle)(void)
{
    state = ST_IDLE;
    waited = false;
    if (mode == LCD_SCAN_ON_DEMAND && idle_refresh_us)
    {
        alarm1_use = A1_IDLE;
        alarm_at(ALARM_PHASE, now_us() + idle_refresh_us);
    }
}

// The steps of setting the panel up again, from recover_step: the ones without a wait at once,
// then the alarm for the next. When all are done, sends resume with the whole screen.
static void __not_in_flash_func(recover_run)(void)
{
    int32_t wait;
    while ((wait = ili9341_recover_step(recover_step++)) == 0)
        ;
    if (wait > 0)
    {
        alarm1_use = A1_RECOVER;
        alarm_at(ALARM_PHASE, now_us() + (uint32_t)wait);
        return;
    }
    panel_lost = false;
    need_clear = true;
    check_us = now_us();
    st.recoveries_done++;
    state = ST_IDLE;
    next_action();
}

// Between sends only. panel_lost stays set until the last step, so a halt on the way (the
// engine's core reset, for instance) starts again from the first step at the next send.
static void __not_in_flash_func(start_recovery)(void)
{
    panel_lost = true;
    waited = false;
    wait_refresh = false;
    state = ST_RECOVER;
    recover_step = 0;
    recover_run();
}

// The panel was found reset (RDDPM value dpm): counted for the console log
// (lcd_video_poll_log on core0), then set up again.
static void __not_in_flash_func(panel_found_lost)(uint8_t dpm, bool on_wait)
{
    st.lost_dpm = dpm;
    st.lost_on_wait = on_wait;
    __dmb();
    st.recoveries++;
    check_us = now_us();
    start_recovery();
}

static void __not_in_flash_func(try_start)(bool refresh)
{
    if (halted)
    {
        state = ST_IDLE;
        return;
    }
    if (panel_lost)
    {
        start_recovery();
        return;
    }
    refresh = refresh || wait_refresh;
    adopt_view();
    lcd_rect_t r;
    bool clear = false, took_present = false;
    if (need_clear && (vd.x != 0 || vd.y != 0 || vd.w != ILI9341_WIDTH || vd.h != ILI9341_HEIGHT))
    {
        r.x = 0;
        r.y = 0;
        r.w = ILI9341_WIDTH;
        r.h = ILI9341_HEIGHT;
        clear = true;
    }
    else if (mode == LCD_SCAN_CONTINUOUS || refresh || need_clear)
    {
        r = vd;
        clear = need_clear; // a full view: the send itself is the clear
        took_present = present_pending;
    }
    else
    {
        if (!present_pending)
        {
            go_idle();
            return;
        }
        uint32_t save = spin_lock_blocking(lock);
        r = present_full ? vd : present_rect;
        spin_unlock(lock, save);
        rect_intersect(&r, &vd);
        took_present = true;
    }
    if (r.w <= 0 || r.h <= 0)
    {
        if (took_present)
            present_pending = false;
        go_idle();
        return;
    }
    if (mode == LCD_SCAN_CONTINUOUS && !clear && info->lines)
    {
        // Continuous sends at most once per refresh of the panel (less a little, so the safe
        // moment below decides): it shows no more. A small view, sent in less than a refresh,
        // would otherwise be sent up to half as often again, for nothing, at the cost of core1
        // time the app may need (CPS1's sound board).
        const uint32_t frame_us = (uint32_t)info->lines * info->line_ns / 1000u;
        const uint32_t min_us = frame_us - frame_us / 32u;
        const uint32_t now = now_us();
        const uint32_t since = now - last_start_us;
        if (since < min_us)
        {
            state = ST_WAIT;
            wait_refresh = refresh;
            alarm1_use = A1_PHASE;
            alarm_at(ALARM_PHASE, now + (min_us - since));
            return;
        }
    }
    // the panel's state, once a second (a read of a few µs): a reset panel is set up again first
    if (now_us() - check_us >= PANEL_CHECK_US)
    {
        uint8_t dpm;
        check_us = now_us();
        if (!ili9341_panel_ok(&dpm))
        {
            panel_found_lost(dpm, false);
            return;
        }
    }
    if (info->scan_shift >= 0 && info->lines)
    {
        uint32_t t;
        const int s = ili9341_get_scanline(&t);
        if (s >= 0)
        {
            const int n = info->lines;
            const int first = phase_first >= 0 ? phase_first : info->vbp;
            const int p0 = flip_x ? ILI9341_WIDTH - (r.x + r.w) : r.x;
            const int d = ((s - first - p0) % n + n) % n;
            int w = lines_to_safe(d, n, r.w, r.h);
            if (w > 0)
            {
                if (!waited)
                {
                    waited = true;
                    wait_t0 = t;
                }
                // A safe moment comes within one refresh. None in two: the scan line stands
                // still, as on a panel that was reset. Its state decides: set up again, or the
                // send starts now, unlocked.
                if (t - wait_t0 < 2u * (uint32_t)n * info->line_ns / 1000u)
                {
                    state = ST_WAIT;
                    wait_refresh = refresh;
                    alarm1_use = A1_PHASE;
                    alarm_at(ALARM_PHASE, t + (uint32_t)w * info->line_ns / 1000u);
                    return;
                }
                uint8_t dpm;
                if (!ili9341_panel_ok(&dpm))
                {
                    panel_found_lost(dpm, true);
                    return;
                }
                st.wait_timeouts++;
                w = -1;
            }
            if (w < 0)
                st.unlocked++;
            st.last_phase = d;
        }
        else
            st.unlocked++;
    }
    else
        st.unlocked++;
    if (refresh)
        st.idle_refreshes++;
    last_start_us = now_us();
    start_send(&r, clear, took_present);
}

// ---------------------------------------------------------------------------------------------
// interrupts (RAM)

static void __not_in_flash_func(dma_irq)(void)
{
    if (!(dma_hw->ints0 & (1u << dma_ch)))
        return;
    const uint32_t t = now_us();
    dma_hw->ints0 = 1u << dma_ch;
    if (state == ST_SEND)
    {
        if (ready_buf >= 0)
        {
            const int done = dma_buf;
            dma_buf = ready_buf;
            dma_go(dma_buf);
            if (blk_next < blk_count)
            {
                const int rest = send_w - blk_next * BLOCK_PAGES;
                blk_pages[done] = rest < BLOCK_PAGES ? rest : BLOCK_PAGES;
                fill_block(buf[done], blk_next * BLOCK_PAGES, blk_pages[done]);
                blk_next++;
                ready_buf = done;
                if (blk_next >= blk_count)
                    src_in_use = false;
            }
            else
                ready_buf = -1;
        }
        else
            finish_send();
    }
    st.irq_us += now_us() - t;
}

static void __not_in_flash_func(alarm1_irq)(void)
{
    // a cancelled alarm can leave the interrupt pending in the NVIC
    if (!(timer1_hw->ints & (1u << ALARM_PHASE)))
        return;
    const uint32_t t = now_us();
    alarm_cancel(ALARM_PHASE);
    const int use = alarm1_use;
    alarm1_use = A1_NONE;
    if (use == A1_WATCHDOG && state == ST_SEND)
        abort_send();
    else if (use == A1_PHASE && state == ST_WAIT)
        try_start(false);
    else if (use == A1_IDLE && state == ST_IDLE)
        try_start(true);
    else if (use == A1_RECOVER && state == ST_RECOVER)
    {
        if (halted)
            state = ST_IDLE; // panel_lost stays: the steps start again after lcd_scan_core_start()
        else
            recover_run();
    }
    st.irq_us += now_us() - t;
}

static void __not_in_flash_func(kick_irq)(void)
{
    if (!(timer1_hw->ints & (1u << ALARM_KICK)))
        return;
    const uint32_t t = now_us();
    hw_clear_bits(&timer1_hw->intf, 1u << ALARM_KICK);
    timer1_hw->intr = 1u << ALARM_KICK;
    if (halted)
    {
        if (state == ST_SEND)
            abort_send();
        else if (state == ST_WAIT || state == ST_RECOVER)
        {
            // a recovery cut short keeps panel_lost: it starts again at the next send
            alarm_cancel(ALARM_PHASE);
            alarm1_use = A1_NONE;
            state = ST_IDLE;
            waited = false;
        }
    }
    else if (state == ST_RECOVER)
        adopt_view(); // no send reads the view: lcd_scan_set_view_sync() need not wait for the panel
    else if (state == ST_IDLE)
    {
        if (alarm1_use == A1_IDLE)
        {
            alarm_cancel(ALARM_PHASE);
            alarm1_use = A1_NONE;
        }
        adopt_view();
        next_action();
    }
    st.irq_us += now_us() - t;
}

// ---------------------------------------------------------------------------------------------
// API

void lcd_scan_init(void)
{
    if (!lock)
        lock = spin_lock_instance(spin_lock_claim_unused(true));
    px_ns_q8 = 0;
    info = ili9341_get_info();
    if (info->fill_us)
        px_ns_q8 = (uint32_t)(((uint64_t)info->fill_us * 256000u) / (ILI9341_WIDTH * ILI9341_HEIGHT));
    req.flip_x = ili9341_get_config()->flip_x;
}

void lcd_scan_core_start(uint ch)
{
    dma_ch = ch;
    if (!dma_channel_is_claimed(dma_ch))
        dma_channel_claim(dma_ch);
    state = ST_IDLE;
    alarm1_use = A1_NONE;
    waited = false;
    wait_refresh = false;
    src_in_use = false;
    need_clear = true;
    halted = false;
    dma_channel_config c = dma_channel_get_default_config(dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, ili9341_tx_dreq());
    dma_channel_configure(dma_ch, &c, ili9341_tx_fifo(), buf[0], 0, false);
    dma_hw->ints0 = 1u << dma_ch;
    dma_channel_set_irq0_enabled(dma_ch, true);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq);
    irq_set_priority(DMA_IRQ_0, ENGINE_IRQ_PRIORITY);
    irq_set_enabled(DMA_IRQ_0, true);

    alarm_cancel(ALARM_PHASE);
    alarm_cancel(ALARM_KICK);
    irq_set_exclusive_handler(TIMER1_IRQ_1, alarm1_irq);
    irq_set_exclusive_handler(TIMER1_IRQ_2, kick_irq);
    irq_set_priority(TIMER1_IRQ_1, ENGINE_IRQ_PRIORITY);
    irq_set_priority(TIMER1_IRQ_2, ENGINE_IRQ_PRIORITY);
    hw_set_bits(&timer1_hw->inte, (1u << ALARM_PHASE) | (1u << ALARM_KICK));
    irq_set_enabled(TIMER1_IRQ_1, true);
    irq_set_enabled(TIMER1_IRQ_2, true);
    kick();
}

void lcd_scan_halt(bool engine_core_running)
{
    halted = true;
    if (engine_core_running)
    {
        kick();
        const uint32_t t0 = now_us();
        while (state != ST_IDLE && now_us() - t0 < 50000)
            tight_loop_contents();
        if (state == ST_IDLE)
            return;
    }
    // the engine's core is stopped (or does not answer): stop the hardware from here
    hw_clear_bits(&dma_hw->ch[dma_ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_hw->abort = 1u << dma_ch;
    while (dma_hw->abort & (1u << dma_ch))
        tight_loop_contents();
    dma_hw->ints0 = 1u << dma_ch;
    hw_set_bits(&dma_hw->ch[dma_ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    if (state == ST_SEND)
        ili9341_end_window();
    alarm_cancel(ALARM_PHASE);
    alarm_cancel(ALARM_KICK);
    alarm1_use = A1_NONE;
    src_in_use = false;
    state = ST_IDLE;
}

#if LCD_ST7789
bool lcd_scan_pause(void)
{
    if (halted)
        return false;
    lcd_scan_halt(true);
    return true;
}

void lcd_scan_resume(void)
{
    need_clear = true;
    __dmb();
    halted = false;
    kick();
}
#endif

static void set_req(const lcd_source_t *src, const lcd_rect_t *dst, int flip)
{
    uint32_t save = spin_lock_blocking(lock);
    if (src)
        req.src = *src;
    if (dst)
        req.dst = *dst;
    if (flip >= 0)
        req.flip_x = flip != 0;
    req_seq++;
    spin_unlock(lock, save);
    kick();
}

void lcd_scan_set_view(const lcd_source_t *src, const lcd_rect_t *dst)
{
    set_req(src, dst, -1);
}

void lcd_scan_set_view_sync(const lcd_source_t *src, const lcd_rect_t *dst)
{
    set_req(src, dst, -1);
    const uint32_t want = req_seq;
    // adopted at the end of the running send, or at once when none runs
    while ((int32_t)(view_seq - want) < 0)
        tight_loop_contents();
}

void lcd_scan_set_flip_x(bool flip)
{
    set_req(NULL, NULL, flip);
}

// RAM: lcd_video.c's tick calls it on core1
void __not_in_flash_func(lcd_scan_set_mode)(lcd_scan_mode_t m)
{
    mode = m;
    kick();
}

lcd_scan_mode_t lcd_scan_get_mode(void)
{
    return mode;
}

void lcd_scan_present(const lcd_rect_t *r)
{
    lcd_rect_t c;
    if (r)
    {
        c = *r;
        if (!rect_clip(&c))
            return;
    }
    uint32_t save = spin_lock_blocking(lock);
    if (!r)
        present_full = true;
    else if (!present_pending)
    {
        present_full = false;
        present_rect = c;
    }
    else if (!present_full)
        rect_union(&present_rect, &c);
    present_pending = true;
    spin_unlock(lock, save);
    st.presents++;
    kick();
}

bool __not_in_flash_func(lcd_scan_fb_busy)(void)
{
    return mode == LCD_SCAN_ON_DEMAND && (present_pending || src_in_use);
}

void __not_in_flash_func(lcd_scan_wait_fb_free)(void)
{
    while (lcd_scan_fb_busy())
        tight_loop_contents();
}

bool lcd_scan_idle(void)
{
    return !present_pending && state == ST_IDLE;
}

void lcd_scan_wait_idle(void)
{
    while (!lcd_scan_idle())
        tight_loop_contents();
}

void lcd_scan_set_idle_refresh_ms(uint32_t ms)
{
    idle_refresh_us = ms * 1000u;
}

void lcd_scan_set_phase(int first_line, int margin)
{
    phase_first = first_line;
    if (margin >= 0)
        phase_margin = margin;
}

void lcd_scan_force_phase(int lines)
{
    forced_phase = lines;
}

void lcd_scan_get_stats(lcd_scan_stats_t *out)
{
    *out = st;
}
