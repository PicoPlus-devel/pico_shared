/*
 * flashstore.cpp - see flashstore.h.
 *
 * From pico-system16's main.cpp ("The flash store"), which followed
 * pico-cps1's flash part (writeFlashPart, restartToStart).
 */
#include "flashstore.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "pico/stdlib.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "hardware/xip_cache.h"

#include "ff.h"
#include "tusb.h"

#include "FrensHelpers.h"
#include "FlashParams.h"
#include "attract.h"
#include "video_output.h"

#if !HSTX
#error "flashstore needs HSTX video output (its copy uses the HSTX framebuffer)"
#endif
#if FRENS_LCD
#include "lcd_video_ext.h"
#endif

#ifndef FRENS_FLASH_STORE_TEST
#define FRENS_FLASH_STORE_TEST 0
#endif
#ifndef FRENS_FLASH_STORE_LIMIT_KB
#define FRENS_FLASH_STORE_LIMIT_KB 0
#endif
#ifndef FRENS_FLASH_STORE_ATTRACT_TEST
#define FRENS_FLASH_STORE_ATTRACT_TEST 0
#endif

extern "C" uint16_t *hstx_getlineFromFramebuffer(int scanline);
extern "C" void scanline_callbackfunc(uint32_t v_scanline, uint32_t active_line, uint32_t *buff);

namespace FlashStore
{
    static fs_flash_t slot; // base nullptr: no slot

    bool usePsram()
    {
        return Frens::isPsramEnabled() && !FRENS_FLASH_STORE_TEST;
    }

    uint32_t room()
    {
        return slot.base ? slot.room : 0;
    }

    const uint8_t *base()
    {
        return slot.base;
    }

    // -----------------------------------------------------------------------
    // Writing flash
    // -----------------------------------------------------------------------
    static uint32_t shown; // the progress screen's last update

    static void erase(void *, uint32_t ofs, uint32_t len)
    {
        Frens::flashEraseSafe(ofs, len);
    }

    static void program(void *, uint32_t ofs, const uint8_t *data, uint32_t len)
    {
        Frens::flashProgramSafe(ofs, data, len);
    }

    static void sync(void *)
    {
        xip_cache_invalidate_range(slot.offset, slot.room);
    }

    // Between the steps of a copy: the USB host stack (the interrupts are off
    // during each erase and program, as when pico_shared writes a ROM) and the
    // progress screen, every 64 KB.
    static void step(void *, uint32_t done, uint32_t total)
    {
        tuh_task();
        if (done - shown >= 0x10000 || done == total)
        {
            shown = done;
            Frens::flashProgressUpdate(done, total);
        }
    }

    // -----------------------------------------------------------------------
    // The attract-mode test (FRENS_FLASH_STORE_ATTRACT_TEST, bootloader builds)
    // -----------------------------------------------------------------------
#if FRENS_FLASH_STORE_ATTRACT_TEST && FRENS_ATTRACT_APP
#define ATTRACT_TEST_FILE "/FSATTR.TXT"
    // The starts from the loader's menu are counted in ATTRACT_TEST_FILE; each
    // sets the attract word as the loader's attract mode does (1 minute), and
    // every second one limits the slot to 1 MB, so that no set fits. A restart
    // after a copy keeps the word and its start's limit. Returns the limit in
    // KB, 0 for none.
    static uint32_t attractTest()
    {
        if (!Frens::isLaunchedFromBootloader())
            return 0;
        FIL f;
        UINT n = 0;
        char buf[12] = {};
        unsigned runs = 0;
        if (f_open(&f, ATTRACT_TEST_FILE, FA_READ) == FR_OK)
        {
            if (f_read(&f, buf, sizeof(buf) - 1, &n) == FR_OK)
                runs = (unsigned)atoi(buf);
            f_close(&f);
        }
        if (!frens_attract_word_valid(watchdog_hw->scratch[FRENS_ATTRACT_SCRATCH]))
        {
            runs++; // a start from the loader's menu: a new run
            if (f_open(&f, ATTRACT_TEST_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
            {
                snprintf(buf, sizeof(buf), "%u\n", runs);
                f_write(&f, buf, (UINT)strlen(buf), &n);
                f_close(&f);
            }
            watchdog_hw->scratch[FRENS_ATTRACT_SCRATCH] = FRENS_ATTRACT_MAGIC | 1;
        }
        const uint32_t limit = runs % 2 == 0 ? 1024 : 0;
        printf("FRENS_FLASH_STORE_ATTRACT_TEST: run %u, attract mode for 1 minute, flash store %s\n", runs,
               limit ? "limited to 1 MB (no set fits)" : "whole");
        return limit;
    }
#endif

    // -----------------------------------------------------------------------
    // The slot
    // -----------------------------------------------------------------------
    void open()
    {
        uint32_t limitKB = FRENS_FLASH_STORE_LIMIT_KB;
#if FRENS_FLASH_STORE_ATTRACT_TEST && FRENS_ATTRACT_APP
        if (const uint32_t l = attractTest())
            limitKB = l;
#endif
        if (usePsram() || slot.base)
            return;
        const uint32_t exp = Frens::storage_get_flash_jedec_id() & 0xff;
        const uint32_t chip = exp >= 20 && exp < 32 ? (1u << exp) : 0;
        const uintptr_t start = (FLASHPARAM_ADDRESS + FLASH_SECTOR_SIZE + (FS_BLOCK - 1)) & ~(uintptr_t)(FS_BLOCK - 1);
        uintptr_t end = XIP_BASE + (chip > 16u * 1024 * 1024 ? 16u * 1024 * 1024 : chip);
        if (end > XIP_BASE + FLASH_RESERVED_TOP)
            end -= FLASH_RESERVED_TOP;
        if (end <= start + FS_BLOCK)
        {
            printf("Flash store: no room after the program\n");
            return;
        }
        uint32_t r = (uint32_t)(end - start) & ~(uint32_t)(FS_BLOCK - 1);
        if (limitKB && r > limitKB * 1024u)
            r = (limitKB * 1024u) & ~(uint32_t)(FS_BLOCK - 1);
        slot.base = (const uint8_t *)start;
        slot.offset = (uint32_t)(start - XIP_BASE);
        slot.room = r;
        slot.erase = erase;
        slot.program = program;
        slot.sync = sync;
        slot.step = step;
        printf("Flash store: %lu KB at 0x%08lx%s\n", (unsigned long)(r / 1024), (unsigned long)start,
               limitKB ? " (limited)" : "");
    }

    // The set checked this boot (a hash of its owner; 0: none yet), and
    // whether the slot holds it whole. One is enough: only the set the slot's
    // header names gets this far.
    static uint32_t checkedOwner;
    static bool checkedWhole;

    static uint32_t ownerHash(const fs_set_t *s)
    {
        uint32_t h = 2166136261u; // FNV-1a
        for (size_t i = 0; i < sizeof(s->owner) && s->owner[i]; i++)
            h = (h ^ (uint8_t)s->owner[i]) * 16777619u;
        return h | 1; // never 0
    }

    bool valid(const fs_set_t *s)
    {
        if (!slot.base || !fs_holds(&slot, s))
            return false; // the header names another set: no need to check the data
        const uint32_t h = ownerHash(s);
        if (checkedOwner != h)
        {
            const uint64_t t0 = Frens::time_us();
            checkedWhole = fs_valid(&slot, s) != 0;
            checkedOwner = h;
            printf("Flash store: %s, %s, checked in %lu ms\n", s->owner, checkedWhole ? "whole" : "BAD",
                   (unsigned long)((Frens::time_us() - t0) / 1000));
        }
        return checkedWhole;
    }

    void parts(const fs_set_t *s, const uint8_t **p, uint32_t *sizes)
    {
        fs_parts(&slot, s, p, sizes);
    }

    // -----------------------------------------------------------------------
    // A copy
    // -----------------------------------------------------------------------

    // The rows of the framebuffer the progress screen does not draw: shown as
    // BLANK_ROW while a copy uses them (see flashstore.h). The screen draws
    // rows 96 to 189: its text from row 96, the bar at 160..179 and the
    // percentage under it at 182..189 (progress_bar.cpp: PB_LBL_Y). The graphical
    // menu's box is rows 97 to 189, with a row of the background above it.
    static constexpr int FREE_TOP_ROWS = 96;     // rows 0..95: 61,440 bytes
    static constexpr int FREE_BOTTOM_FROM = 192; // rows 192..239: 30,720 bytes
#if FRENS_GFX_MENU
    static constexpr int BLANK_ROW = 96;
#else
    static constexpr int BLANK_ROW = 140;        // between "Do not power off." and the status line
#endif
    static constexpr int ROW_BYTES = 320 * 2;
    static constexpr uint32_t MIN_WINDOW_2 = 24 * 1024; // the window a second stream must leave

#if FRENS_LCD
    // The LCD back-end shows BLANK_ROW in their place through its row map instead.
    static int16_t bandRows[240];
#else
    static void __not_in_flash_func(bandScanline)(uint32_t v_scanline, uint32_t active_line, uint32_t *buff)
    {
        const int top = MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES;
        const int load = (int)v_scanline - top;
        if (load >= 0 && load < MODE_V_ACTIVE_LINES)
        {
            const int row = load >> 1;
            if (row < FREE_TOP_ROWS || row >= FREE_BOTTOM_FROM)
                v_scanline = (uint32_t)(top + 2 * BLANK_ROW + (load & 1));
        }
        scanline_callbackfunc(v_scanline, active_line, buff);
    }
#endif

    // The buffers of a copy, carved from free regions: best fit for each, the
    // window from the largest piece left.
    struct Carver
    {
        Region free[8];
        int n = 0;

        void add(void *p, uint32_t size)
        {
            // 8-byte aligned
            const uintptr_t a = ((uintptr_t)p + 7) & ~(uintptr_t)7;
            const uint32_t lost = (uint32_t)(a - (uintptr_t)p);
            if (size > lost + 8 && n < 8)
                free[n++] = {(void *)a, (size - lost) & ~7u};
        }

        void *take(uint32_t size)
        {
            size = (size + 7) & ~7u;
            int best = -1;
            for (int i = 0; i < n; i++)
                if (free[i].size >= size && (best < 0 || free[i].size < free[best].size))
                    best = i;
            if (best < 0)
                return nullptr;
            void *p = free[best].p;
            free[best].p = (uint8_t *)free[best].p + size;
            free[best].size -= size;
            return p;
        }

        Region largest()
        {
            int best = -1;
            for (int i = 0; i < n; i++)
                if (best < 0 || free[i].size > free[best].size)
                    best = i;
            return best < 0 ? Region{nullptr, 0} : free[best];
        }
    };

    int write(fs_set_t *s, const char *title, const Region *lend, int nlend)
    {
        if (!slot.base || fs_need(s) > slot.room)
            return FS_NOROOM;
        printf("Copying %s into flash: %lu KB\n", s->owner, (unsigned long)(fs_need(s) / 1024));
        const uint64_t t0 = Frens::time_us();
        shown = 0;
        Frens::flashProgressBegin("Copying game to flash memory", title, true);

        // the buffers: the framebuffer's free rows, and what the port lends
        uint8_t *fb = (uint8_t *)hstx_getlineFromFramebuffer(0);
#if FRENS_LCD
        for (int row = 0; row < 240; row++)
            bandRows[row] = (int16_t)((row < FREE_TOP_ROWS || row >= FREE_BOTTOM_FROM) ? BLANK_ROW : row);
        lcd_video_set_rowmap_sync(bandRows); // returns once no send reads those rows any more
#else
        video_output_set_scanline_callback(bandScanline);
#endif
        Carver c;
        c.add(fb, FREE_TOP_ROWS * ROW_BYTES);
        c.add(fb + FREE_BOTTOM_FROM * ROW_BYTES, (240 - FREE_BOTTOM_FROM) * ROW_BYTES);
        for (int i = 0; i < nlend; i++)
            c.add(lend[i].p, lend[i].size);
        fs_work_t work;
        memset(&work, 0, sizeof(work));
        uint8_t *dict = (uint8_t *)c.take(FS_STREAM_DICT);
        void *state = c.take(FS_STREAM_STATE);
        uint8_t *chunk = (uint8_t *)c.take(FS_STREAM_CHUNK);
        work.locs = (fs_locs_t *)c.take(sizeof(fs_locs_t));
        work.extra = s->extra_bytes ? (uint8_t *)c.take(s->extra_bytes) : nullptr;
        const bool ok = dict && state && chunk && work.locs && (work.extra || !s->extra_bytes);
        if (ok)
            fs_stream_slot(&work.stream, 0, dict, state, chunk);
        // A second stream (two files going at once, each read once) when the
        // window keeps at least MIN_WINDOW_2 bytes.
        const Carver one = c;
        uint8_t *dict2 = (uint8_t *)c.take(FS_STREAM_DICT);
        void *state2 = c.take(FS_STREAM_STATE);
        uint8_t *chunk2 = (uint8_t *)c.take(FS_STREAM_CHUNK);
        if (ok && dict2 && state2 && chunk2 && c.largest().size >= MIN_WINDOW_2)
            fs_stream_slot(&work.stream, 1, dict2, state2, chunk2);
        else
            c = one;
        const Region win = c.largest();
        int r = FS_MEMORY;
        if (ok)
        {
            s->work = &work;
            r = fs_write(&slot, s, (uint8_t *)win.p, win.size);
            s->work = nullptr;
        }
        // the rows the copy used: the background again before they show
        for (int row = 0; row < 240; row++)
            if (row < FREE_TOP_ROWS || row >= FREE_BOTTOM_FROM)
                memcpy(fb + row * ROW_BYTES, fb + BLANK_ROW * ROW_BYTES, ROW_BYTES);
#if FRENS_LCD
        lcd_video_set_rowmap_sync(nullptr);
#else
        video_output_set_scanline_callback(scanline_callbackfunc);
#endif
        Frens::flashProgressEnd(r == FS_OK);
        printf("Copy %s: %lu ms, window %lu bytes, %d stream(s), %lu KB inflated\n", r == FS_OK ? "done" : "FAILED",
               (unsigned long)((Frens::time_us() - t0) / 1000), (unsigned long)win.size, work.stream.nslots,
               (unsigned long)(work.stream.bytes / 1024));
        checkedOwner = 0; // the slot has changed
        return r;
    }

    // -----------------------------------------------------------------------
    // The restart after a copy (watchdog scratch 0 and 1: the application's
    // own; the SDK uses 4-7, pico_shared 6 and 7 for pico-bootLoader; a power
    // cycle clears them)
    // -----------------------------------------------------------------------
    static constexpr uint32_t START_AFTER_RESTART = 0x53525346u; // "FSRS"

    void restartToStart(int set)
    {
        watchdog_hw->scratch[0] = START_AFTER_RESTART;
        watchdog_hw->scratch[1] = (uint32_t)set;
        printf("Restarting to start set %d\n", set);
        sleep_ms(20); // the message out
        // watchdog_enable(): pico-bootLoader resumes the application after it
        watchdog_enable(1, true);
        while (true)
            tight_loop_contents();
    }

    int takeRestartStart()
    {
        if (watchdog_hw->scratch[0] != START_AFTER_RESTART)
            return -1;
        watchdog_hw->scratch[0] = 0;
        return (int)watchdog_hw->scratch[1];
    }
}
