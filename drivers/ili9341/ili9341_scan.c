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
// Interrupts, all on the core that called lcd_scan_core_start():
//   DMA_IRQ_0        a block went out: start the next, transpose the one after.
//   TIMER1 alarm 1   the safe moment came / ON_DEMAND idle refresh / send watchdog.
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
static uint32_t view_seq;
static lcd_source_t vs;
static lcd_rect_t vd;     // where the source goes, clipped to the screen
static bool v_identity;   // 1:1, 16-bit pixels, no row map: the fast transposer applies
static bool flip_x;
static bool need_clear;   // the next send covers the whole screen (black outside vd)
static int16_t pmap[ILI9341_WIDTH];  // per x in vd: source column
static int16_t rmap[ILI9341_HEIGHT]; // per y in vd: source row, -1 black

// ---- the send (engine only) ----
enum
{
    ST_IDLE,
    ST_WAIT,
    ST_SEND
};
enum
{
    A1_NONE,
    A1_PHASE,
    A1_IDLE,
    A1_WATCHDOG
};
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

// ---------------------------------------------------------------------------------------------
// helpers (RAM)

static inline uint32_t now_us(void)
{
    return timer1_hw->timerawl;
}

static inline void alarm_at(uint n, uint32_t t)
{
    timer1_hw->alarm[n] = t;
    if ((int32_t)(t - timer1_hw->timerawl) <= 0)
        hw_set_bits(&timer1_hw->intf, 1u << n);
}

static inline void alarm_cancel(uint n)
{
    timer1_hw->armed = 1u << n;
    hw_clear_bits(&timer1_hw->intf, 1u << n);
    timer1_hw->intr = 1u << n;
}

static inline void kick(void)
{
    hw_set_bits(&timer1_hw->intf, 1u << ALARM_KICK);
}

static inline uint16_t c555(uint32_t v)
{
    return (uint16_t)(((v & 0x7FE0u) << 1) | (v & 0x1Fu));
}

static inline uint32_t c555x2(uint32_t w)
{
    return ((w & 0x7FE07FE0u) << 1) | (w & 0x001F001Fu);
}

static void __not_in_flash_func(zero16)(uint16_t *p, int n)
{
    volatile uint16_t *v = p; // volatile: no call to memset in flash
    for (int i = 0; i < n; i++)
        v[i] = 0;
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
    // nearest source column/row for the centre of each screen pixel
    for (int i = 0; i < vd.w; i++)
        pmap[i] = (int16_t)(((2 * (i + ox) + 1) * vs.w) / (2 * ud.w));
    for (int j = 0; j < vd.h; j++)
    {
        const int r = ((2 * (j + oy) + 1) * vs.h) / (2 * ud.h);
        rmap[j] = vs.rowmap ? vs.rowmap[r] : (int16_t)r;
    }
    v_identity = vs.w == ud.w && vs.h == ud.h && !vs.rowmap && vs.fmt != LCD_FMT_IDX8;
    flip_x = fx;
    // anything outside the view is painted black once
    need_clear = true;
}

// ---------------------------------------------------------------------------------------------
// transposer (RAM)

// 8 pages from 8 source columns at p, ascending (rev: descending, p = the lowest column),
// h rows of stride pixels. p 4-byte aligned, stride even.
static inline __attribute__((always_inline)) void tp8(uint16_t *out, const uint16_t *p, uint32_t stride, int h,
                                                      bool rev, bool is555)
{
    uint16_t *o0 = out, *o1 = out + h, *o2 = out + 2 * h, *o3 = out + 3 * h;
    uint16_t *o4 = out + 4 * h, *o5 = out + 5 * h, *o6 = out + 6 * h, *o7 = out + 7 * h;
    const uint32_t *s = (const uint32_t *)p;
    const uint32_t st32 = stride >> 1;
    for (int j = 0; j < h; j++, s += st32)
    {
        uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
        if (is555)
        {
            a = c555x2(a);
            b = c555x2(b);
            c = c555x2(c);
            d = c555x2(d);
        }
        if (!rev)
        {
            o0[j] = (uint16_t)a;
            o1[j] = (uint16_t)(a >> 16);
            o2[j] = (uint16_t)b;
            o3[j] = (uint16_t)(b >> 16);
            o4[j] = (uint16_t)c;
            o5[j] = (uint16_t)(c >> 16);
            o6[j] = (uint16_t)d;
            o7[j] = (uint16_t)(d >> 16);
        }
        else
        {
            o0[j] = (uint16_t)(d >> 16);
            o1[j] = (uint16_t)d;
            o2[j] = (uint16_t)(c >> 16);
            o3[j] = (uint16_t)c;
            o4[j] = (uint16_t)(b >> 16);
            o5[j] = (uint16_t)b;
            o6[j] = (uint16_t)(a >> 16);
            o7[j] = (uint16_t)a;
        }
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

// screen x of the k-th page of the send
static inline int page_x(int k)
{
    return flip_x ? send_x0 + send_w - 1 - k : send_x0 + k;
}

// One page, any view: black outside vd, scaled, any format.
static void __not_in_flash_func(page_generic)(uint16_t *o, int k)
{
    const int h = send_h;
    const int x = page_x(k);
    if (x < vd.x || x >= vd.x + vd.w)
    {
        zero16(o, h);
        return;
    }
    const int c = pmap[x - vd.x];
    int ya = send_y0 > vd.y ? send_y0 : vd.y;
    int yb = send_y0 + h < vd.y + vd.h ? send_y0 + h : vd.y + vd.h;
    if (yb < ya)
        yb = ya;
    zero16(o, ya - send_y0);
    uint16_t *q = o + (ya - send_y0);
    const int16_t *rm = rmap + (ya - vd.y);
    const int n = yb - ya;
    const uint32_t stride = vs.stride;
    if (vs.fmt == LCD_FMT_IDX8)
    {
        const uint8_t *col = (const uint8_t *)vs.base + c;
        const uint16_t *lut = vs.lut;
        for (int j = 0; j < n; j++)
            q[j] = rm[j] < 0 ? 0 : lut[col[rm[j] * stride]];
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
    zero16(q + n, send_y0 + h - yb);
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

static void __not_in_flash_func(try_start)(bool refresh)
{
    if (halted)
    {
        state = ST_IDLE;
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
            const int w = lines_to_safe(d, n, r.w, r.h);
            if (w > 0)
            {
                if (!waited)
                {
                    waited = true;
                    wait_t0 = t;
                }
                state = ST_WAIT;
                wait_refresh = refresh;
                alarm1_use = A1_PHASE;
                alarm_at(ALARM_PHASE, t + (uint32_t)w * info->line_ns / 1000u);
                return;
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
        else if (state == ST_WAIT)
        {
            alarm_cancel(ALARM_PHASE);
            alarm1_use = A1_NONE;
            state = ST_IDLE;
            waited = false;
        }
    }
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

void lcd_scan_set_mode(lcd_scan_mode_t m)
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

void lcd_scan_wait_idle(void)
{
    while (present_pending || state != ST_IDLE)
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
