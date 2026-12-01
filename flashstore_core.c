/*
 * flashstore_core.c - see flashstore_core.h.
 *
 * From pico-system16's s16_store.c, the streaming of its romload.c (after
 * pico-cps1's zip_stream) and the window code of its s16_load.c.
 */
#include "flashstore_core.h"

#include <string.h>

#include "miniz.h"

/* ---------------------------------------------------------------------------
 * Where the files are
 * ------------------------------------------------------------------------ */
void fs_locs_clear(fs_locs_t *l)
{
    memset(l, 0, sizeof(*l));
    for (int i = 0; i < FS_MAX_FILES; i++)
        l->file[i].path = -1;
}

void fs_locs_note(fs_locs_t *l, int idx, const char *path, int loose, uint8_t method, uint32_t lfh_ofs,
                  uint32_t comp_size)
{
    if (idx < 0 || idx >= FS_MAX_FILES)
        return;
    int at = -1;
    for (uint32_t o = 0; o < l->pool_used; o += (uint32_t)strlen(l->pool + o) + 1)
        if (!strcmp(l->pool + o, path))
        {
            at = (int)o;
            break;
        }
    const size_t n = strlen(path) + 1;
    if (at < 0 && l->pool_used + n <= sizeof(l->pool))
    {
        at = l->pool_used;
        memcpy(l->pool + at, path, n);
        l->pool_used = (uint16_t)(l->pool_used + n);
    }
    fs_loc_t *f = &l->file[idx];
    f->path = (int16_t)at; /* -1 when the pool is full: the file cannot be streamed */
    f->loose = (uint8_t)loose;
    f->method = method;
    f->lfh_ofs = lfh_ofs;
    f->comp_size = comp_size;
}

/* ---------------------------------------------------------------------------
 * Streaming a file
 * ------------------------------------------------------------------------ */
_Static_assert(sizeof(tinfl_decompressor) <= FS_STREAM_STATE, "FS_STREAM_STATE holds the inflate state");
_Static_assert(FS_STREAM_DICT == TINFL_LZ_DICT_SIZE, "the inflate window");

#define ZIP_LFH_SIG 0x04034b50u

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void fs_stream_slot(fs_stream_t *st, int k, uint8_t *dict, void *state, uint8_t *chunk)
{
    fs_slot_t *sl = &st->slot[k];
    memset(sl, 0, sizeof(*sl));
    sl->dict = dict;
    sl->state = state;
    sl->chunk = chunk;
    sl->file = -1;
    if (st->nslots < k + 1)
        st->nslots = k + 1;
}

static void slot_close(fs_slot_t *sl)
{
    if (sl->fh)
        sl->rd->close(sl->rd->ctx, sl->fh);
    sl->fh = NULL;
    sl->file = -1;
}

void fs_stream_end(fs_stream_t *st)
{
    for (int k = 0; k < st->nslots; k++)
        slot_close(&st->slot[k]);
}

/* the slot opened on file i, from its beginning; 0 when it cannot be */
static int slot_open(fs_slot_t *sl, const fs_reader_t *rd, const fs_locs_t *locs, int i, uint32_t size,
                     uint32_t crc)
{
    slot_close(sl);
    const fs_loc_t *l = &locs->file[i];
    if (l->path < 0)
        return 0;
    void *fh = rd->open(rd->ctx, locs->pool + l->path);
    if (!fh)
        return 0;
    uint32_t data_ofs = 0;
    int stored = 1;
    if (!l->loose)
    {
        uint8_t lfh[30];
        if (rd->read_at(rd->ctx, fh, l->lfh_ofs, lfh, sizeof(lfh)) != (int)sizeof(lfh) || le32(lfh) != ZIP_LFH_SIG)
        {
            rd->close(rd->ctx, fh);
            return 0;
        }
        data_ofs = l->lfh_ofs + 30 + le16(lfh + 26) + le16(lfh + 28);
        if (l->method == 8)
            stored = 0;
        else if (l->method != 0 || l->comp_size != size)
        {
            rd->close(rd->ctx, fh);
            return 0;
        }
    }
    sl->file = i;
    sl->fh = fh;
    sl->rd = rd;
    sl->size = size;
    sl->crc_want = crc;
    sl->data_ofs = data_ofs;
    sl->stored = (uint8_t)stored;
    sl->done = 0;
    sl->in_ofs = sl->in_len = sl->in_pos = 0;
    sl->produced = sl->delivered = sl->pend = sl->pend_at = sl->dict_ofs = 0;
    sl->crc = (uint32_t)MZ_CRC32_INIT;
    if (!stored)
        tinfl_init((tinfl_decompressor *)sl->state);
    return 1;
}

/* hands out n bytes at s (the file's bytes sl->delivered..), up to `until` */
static void hand_out(fs_stream_t *st, fs_slot_t *sl, const uint8_t *s, uint32_t n, fs_put_fn put, void *arg)
{
    sl->crc = (uint32_t)mz_crc32(sl->crc, s, n);
    put(arg, sl->file, sl->delivered, s, n);
    sl->delivered += n;
    st->bytes += n;
}

int fs_stream_file(const fs_reader_t *rd, const fs_locs_t *locs, int i, uint32_t size, uint32_t crc,
                   fs_stream_t *st, uint32_t from, uint32_t until, fs_put_fn put, void *arg)
{
    if (i < 0 || i >= FS_MAX_FILES || st->nslots < 1)
        return 0;
    if (until > size)
        until = size;
    /* the slot to read it with: of those that hold it and are not past
     * `from`, the nearest. When that one is still more than FS_RANGE_GAP
     * short of `from` and another slot is free or holds another file, a new
     * stream goes there instead, so that the near one keeps its place for
     * the next window (a file read at two places, such as its two halves). */
    fs_slot_t *sl = NULL;
    for (int k = 0; k < st->nslots; k++)
    {
        fs_slot_t *c = &st->slot[k];
        if (c->file == i && c->rd == rd && c->delivered <= from && (!sl || c->delivered > sl->delivered))
            sl = c;
    }
    if (!sl || from - sl->delivered > FS_RANGE_GAP)
    {
        /* another slot: a free one, else the oldest that holds another file,
         * else the oldest that holds this one past `from` */
        fs_slot_t *other = NULL;
        int rank = 3;
        for (int k = 0; k < st->nslots; k++)
        {
            fs_slot_t *c = &st->slot[k];
            if (c == sl)
                continue;
            const int r = c->file < 0 ? 0 : (c->file != i || c->rd != rd) ? 1 : c->delivered > from ? 2 : 3;
            if (r < rank || (r == rank && other && c->used < other->used))
            {
                other = c;
                rank = r;
            }
        }
        if (other && (rank < 3 || !sl))
            sl = other;
        if (!sl)
            sl = &st->slot[0];
        if (sl->file != i || sl->rd != rd || sl->delivered > from)
            if (!slot_open(sl, rd, locs, i, size, crc))
                return 0;
    }
    sl->used = ++st->clock;

    int ok = 1;
    if (sl->stored)
    {
        uint8_t *const in = sl->chunk;
        while (sl->delivered < until)
        {
            const uint32_t n = until - sl->delivered < FS_STREAM_CHUNK ? until - sl->delivered : FS_STREAM_CHUNK;
            if (rd->read_at(rd->ctx, sl->fh, sl->data_ofs + sl->delivered, in, n) != (int)n)
            {
                ok = 0;
                break;
            }
            hand_out(st, sl, in, n, put, arg);
        }
    }
    else
    {
        /* first what was inflated last time and not handed out */
        if (sl->pend)
        {
            uint32_t n = sl->pend;
            if (sl->delivered + n > until)
                n = until - sl->delivered;
            hand_out(st, sl, sl->dict + sl->pend_at, n, put, arg);
            sl->pend -= n;
            sl->pend_at += n;
        }
        uint8_t *const in = sl->chunk;
        tinfl_decompressor *d = (tinfl_decompressor *)sl->state;
        const uint32_t comp_size = locs->file[i].comp_size;
        while (sl->delivered < until)
        {
            if (sl->done)
            {
                ok = 0; /* the file ended before `until` */
                break;
            }
            if (sl->in_pos == sl->in_len && sl->in_ofs < comp_size)
            {
                sl->in_len = comp_size - sl->in_ofs < FS_STREAM_CHUNK ? comp_size - sl->in_ofs : FS_STREAM_CHUNK;
                if (rd->read_at(rd->ctx, sl->fh, sl->data_ofs + sl->in_ofs, in, sl->in_len) != (int)sl->in_len)
                {
                    ok = 0;
                    break;
                }
                sl->in_ofs += sl->in_len;
                sl->in_pos = 0;
            }
            size_t in_sz = sl->in_len - sl->in_pos, out_sz = TINFL_LZ_DICT_SIZE - sl->dict_ofs;
            const int more = sl->in_ofs < comp_size ? TINFL_FLAG_HAS_MORE_INPUT : 0;
            const tinfl_status ts =
                tinfl_decompress(d, in + sl->in_pos, &in_sz, sl->dict, sl->dict + sl->dict_ofs, &out_sz, more);
            sl->in_pos += (uint32_t)in_sz;
            if (out_sz)
            {
                if (sl->produced + out_sz > size)
                {
                    ok = 0;
                    break;
                }
                const uint32_t at = sl->dict_ofs;
                sl->produced += (uint32_t)out_sz;
                sl->dict_ofs = (sl->dict_ofs + (uint32_t)out_sz) & (TINFL_LZ_DICT_SIZE - 1);
                uint32_t n = (uint32_t)out_sz;
                if (sl->delivered + n > until)
                    n = until - sl->delivered;
                hand_out(st, sl, sl->dict + at, n, put, arg);
                /* the rest waits for the next call, before tinfl overwrites it */
                sl->pend = (uint32_t)out_sz - n;
                sl->pend_at = at + n;
            }
            if (ts == TINFL_STATUS_DONE)
                sl->done = 1;
            else if (ts < 0 ||
                     (ts == TINFL_STATUS_NEEDS_MORE_INPUT && sl->in_pos == sl->in_len && sl->in_ofs >= comp_size))
            {
                ok = 0;
                break;
            }
        }
    }
    if (ok && sl->delivered == size && sl->crc != sl->crc_want)
        ok = 0; /* the whole file: its CRC */
    if (!ok)
        slot_close(sl);
    return ok;
}

/* ---------------------------------------------------------------------------
 * A window
 * ------------------------------------------------------------------------ */
typedef struct
{
    const fs_window_t *w;
    fs_run_t runs[FS_MAX_RUNS];
    int nruns;
} fill_t;

static void window_put(void *arg, int i, uint32_t ofs, const uint8_t *src, uint32_t n)
{
    (void)i;
    const fill_t *f = (const fill_t *)arg;
    const fs_window_t *w = f->w;
    for (int r = 0; r < f->nruns; r++)
    {
        const fs_run_t *run = &f->runs[r];
        const uint32_t a = ofs > run->fa ? ofs : run->fa, b = ofs + n < run->fb ? ofs + n : run->fb;
        if (a >= b)
            continue;
        for (int k = 0; k < w->nwant; k++)
        {
            const fs_want_t *wt = &w->want[k];
            if (wt->key != run->key)
                continue;
            uint32_t x = run->ra + (a - run->fa), y = run->ra + (b - run->fa);
            if (x < wt->r0)
                x = wt->r0;
            if (y > wt->r1)
                y = wt->r1;
            if (x >= y)
                continue;
            const uint8_t *from = src + (run->fa + (x - run->ra) - ofs);
            if (wt->stride == 1)
                memcpy(wt->dst + (x - wt->r0), from, y - x);
            else if (wt->group <= 1)
            {
                uint8_t *to = wt->dst + (x - wt->r0) * wt->stride;
                for (uint32_t q = 0; q < y - x; q++)
                    to[q * wt->stride] = from[q];
            }
            else
                for (uint32_t q = x - wt->r0, e = y - wt->r0; q < e; q++, from++)
                    wt->dst[q / wt->group * wt->stride + q % wt->group] = *from;
        }
    }
}

/* The file's bytes a window needs: ranges in file order, those less than
 * FS_RANGE_GAP apart joined (a stream inflates the bytes between them anyway). */
#define MAX_RANGES 8
typedef struct
{
    uint32_t a, b;
} range_t;

/* adds a..b to the n ranges g (room for MAX_RANGES + 1); returns their number */
static int add_range(range_t *g, int n, uint32_t a, uint32_t b)
{
    int k = n++;
    while (k > 0 && g[k - 1].a > a)
    {
        g[k] = g[k - 1];
        k--;
    }
    g[k].a = a;
    g[k].b = b;
    int m = 0;
    for (int j = 1; j < n; j++)
        if (g[j].a <= g[m].b + FS_RANGE_GAP)
        {
            if (g[j].b > g[m].b)
                g[m].b = g[j].b;
        }
        else
            g[++m] = g[j];
    n = m + 1;
    if (n > MAX_RANGES)
    {
        /* too many: the two nearest joined */
        int best = 0;
        for (int j = 1; j + 1 < n; j++)
            if (g[j + 1].a - g[j].b < g[best + 1].a - g[best].b)
                best = j;
        g[best].b = g[best + 1].b;
        for (int j = best + 1; j + 1 < n; j++)
            g[j] = g[j + 1];
        n--;
    }
    return n;
}

static int window_ranges(const fs_window_t *w, const fs_run_t *runs, int nruns, range_t *g)
{
    int n = 0;
    for (int r = 0; r < nruns; r++)
    {
        const fs_run_t *run = &runs[r];
        for (int k = 0; k < w->nwant; k++)
        {
            const fs_want_t *wt = &w->want[k];
            if (wt->key != run->key)
                continue;
            const uint32_t end = run->ra + (run->fb - run->fa);
            const uint32_t x = run->ra > wt->r0 ? run->ra : wt->r0;
            const uint32_t y = end < wt->r1 ? end : wt->r1;
            if (x < y)
                n = add_range(g, n, run->fa + (x - run->ra), run->fa + (y - run->ra));
        }
    }
    return n;
}

int fs_window_fill(const fs_window_t *w, const fs_reader_t *rd, const fs_locs_t *locs, fs_stream_t *st)
{
    fill_t f;
    f.w = w;
    for (int i = 0; i < w->nfiles; i++)
    {
        uint32_t size = 0, crc = 0;
        f.nruns = w->file(w->ctx, i, &size, &crc, f.runs);
        if (f.nruns <= 0)
            continue;
        range_t g[MAX_RANGES + 1];
        const int n = window_ranges(w, f.runs, f.nruns, g);
        for (int k = 0; k < n; k++)
            if (!fs_stream_file(rd, locs, i, size, crc, st, g[k].a, g[k].b, window_put, &f))
                return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * The store
 * ------------------------------------------------------------------------ */
#define MAGIC 0x4f545346u /* "FSTO" */
#define VERSION 1u        /* the slot's format */

typedef struct
{
    uint32_t magic, version, layout;
    char owner[48];
    uint32_t files_crc;
    uint32_t nparts;
    uint32_t part_ofs[FS_MAX_PARTS]; /* from the slot's start, 0: none */
    uint32_t part_size[FS_MAX_PARTS];
    uint32_t crc_data; /* the parts, in order */
} hdr_t;

_Static_assert(sizeof(hdr_t) <= 256, "the header is programmed as one page");

static uint32_t align_up(uint32_t x, uint32_t n)
{
    return (x + n - 1) / n * n;
}

uint32_t fs_crc_add(uint32_t c, uint32_t file_crc)
{
    return (uint32_t)mz_crc32(c ? c : MZ_CRC32_INIT, (const uint8_t *)&file_crc, 4);
}

/* the header a copy of the set has, but for the data's CRC */
static void header_for(hdr_t *h, const fs_set_t *s)
{
    memset(h, 0, sizeof(*h));
    h->magic = MAGIC;
    h->version = VERSION;
    h->layout = s->layout;
    memcpy(h->owner, s->owner, sizeof(h->owner));
    h->owner[sizeof(h->owner) - 1] = 0;
    h->files_crc = s->files_crc;
    h->nparts = (uint32_t)s->nparts;
    uint32_t o = FS_HEADER;
    for (int p = 0; p < s->nparts && p < FS_MAX_PARTS; p++)
        if (s->part_size[p])
        {
            h->part_ofs[p] = o;
            h->part_size[p] = s->part_size[p];
            o += align_up(s->part_size[p], 4096);
        }
}

uint32_t fs_need(const fs_set_t *s)
{
    hdr_t h;
    header_for(&h, s);
    uint32_t end = FS_HEADER;
    for (int p = 0; p < FS_MAX_PARTS; p++)
        if (h.part_size[p])
            end = h.part_ofs[p] + align_up(h.part_size[p], 4096);
    return align_up(end, FS_BLOCK);
}

static uint32_t data_crc(const uint8_t *slot, const hdr_t *h)
{
    mz_ulong c = MZ_CRC32_INIT;
    for (int p = 0; p < FS_MAX_PARTS; p++)
        if (h->part_size[p])
            c = mz_crc32(c, slot + h->part_ofs[p], h->part_size[p]);
    return (uint32_t)c;
}

int fs_holds(const fs_flash_t *fl, const fs_set_t *s)
{
    if (!fl->base || fs_need(s) > fl->room)
        return 0;
    hdr_t want;
    header_for(&want, s);
    return memcmp(fl->base, &want, offsetof(hdr_t, crc_data)) == 0;
}

int fs_valid(const fs_flash_t *fl, const fs_set_t *s)
{
    if (!fs_holds(fl, s))
        return 0;
    const hdr_t *have = (const hdr_t *)fl->base;
    return data_crc(fl->base, have) == have->crc_data;
}

void fs_parts(const fs_flash_t *fl, const fs_set_t *s, const uint8_t **parts, uint32_t *sizes)
{
    hdr_t h;
    header_for(&h, s);
    for (int p = 0; p < s->nparts && p < FS_MAX_PARTS; p++)
    {
        parts[p] = h.part_size[p] ? fl->base + h.part_ofs[p] : NULL;
        sizes[p] = h.part_size[p];
    }
}

typedef struct
{
    const fs_flash_t *fl;
    uint32_t span;   /* the bytes the copy takes */
    uint32_t erased; /* the slot's bytes erased so far */
    uint32_t done;   /* the data written so far (for step) */
    uint32_t total;
} writer_t;

/* data (len bytes, SRAM) to the slot at `at`: the blocks it reaches erased
 * first; len padded to whole pages with 0xff past it (data has room) */
static void program(writer_t *w, uint32_t at, uint8_t *data, uint32_t len)
{
    const fs_flash_t *fl = w->fl;
    while (w->erased < w->span && w->erased < at + len)
    {
        fl->erase(fl->ctx, fl->offset + w->erased, FS_BLOCK);
        w->erased += FS_BLOCK;
        if (fl->step)
            fl->step(fl->ctx, w->done, w->total);
    }
    const uint32_t padded = align_up(len, 256);
    memset(data + len, 0xff, padded - len);
    fl->program(fl->ctx, fl->offset + at, data, padded);
}

int fs_write(const fs_flash_t *fl, fs_set_t *s, uint8_t *window, uint32_t window_size)
{
    const uint32_t need = fs_need(s);
    if (!fl->base || need > fl->room)
        return FS_NOROOM;
    /* every part's window: a multiple of FS_PIECE, as large as the buffer takes */
    uint32_t win[FS_MAX_PARTS];
    for (int p = 0; p < s->nparts && p < FS_MAX_PARTS; p++)
    {
        const uint32_t q8 = s->part_buf_q8[p] ? s->part_buf_q8[p] : 256;
        win[p] = (uint32_t)((uint64_t)window_size * 256 / q8) / FS_PIECE * FS_PIECE;
        if (s->part_size[p] && !win[p])
            return FS_MEMORY;
    }
    if (s->prepare && !s->prepare(s))
    {
        fs_stream_end(&s->work->stream);
        return FS_FILES;
    }

    hdr_t h;
    header_for(&h, s);
    writer_t w;
    memset(&w, 0, sizeof(w));
    w.fl = fl;
    w.span = need;
    for (int p = 0; p < FS_MAX_PARTS; p++)
        w.total += h.part_size[p];
    mz_ulong crc = MZ_CRC32_INIT;
    for (int p = 0; p < s->nparts && p < FS_MAX_PARTS; p++)
    {
        const uint32_t size = h.part_size[p];
        for (uint32_t o = 0; o < size; o += win[p])
        {
            const uint32_t n = size - o < win[p] ? size - o : win[p];
            if (!s->window(s, p, o, n, window))
            {
                fs_stream_end(&s->work->stream);
                return FS_FILES;
            }
            crc = mz_crc32(crc, window, n);
            for (uint32_t k = 0; k < n; k += FS_PIECE)
            {
                const uint32_t len = n - k < FS_PIECE ? n - k : FS_PIECE;
                program(&w, h.part_ofs[p] + o + k, window + k, len);
                w.done += len;
                if (fl->step)
                    fl->step(fl->ctx, w.done, w.total);
            }
        }
    }
    fs_stream_end(&s->work->stream);
    h.crc_data = (uint32_t)crc;
    uint8_t page[256];
    memset(page, 0xff, sizeof(page));
    memcpy(page, &h, sizeof(h));
    fl->program(fl->ctx, fl->offset, page, sizeof(page));
    if (fl->sync)
        fl->sync(fl->ctx);
    return fs_valid(fl, s) ? FS_OK : FS_VERIFY;
}
