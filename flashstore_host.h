/*
 * flashstore_host.h - the flash store in the ports' host harnesses: a set
 * copied into a flash of its own (memory, 0xff when erased, programmed only
 * where erased), through buffers of the board's sizes, compared with the
 * parts the port's loader makes, and given back to run the machine from.
 * Host only (malloc, printf); include it in one source file.
 */
#ifndef FLASHSTORE_HOST_H
#define FLASHSTORE_HOST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flashstore_core.h"

#define FS_HOST_FLASH (16u * 1024 * 1024)
#define FS_HOST_SLOT 0x100000u /* the slot's offset, as after a 1 MB program */

/* The window the board gives when the port lends nothing: the framebuffer's
 * top rows (96 x 640 bytes) less the inflate window (32 KB); the other
 * buffers go to its bottom rows (48 x 640 bytes). */
static inline uint32_t fs_host_board_window(const fs_set_t *s)
{
    (void)s;
    return 96u * 640 - FS_STREAM_DICT;
}

static uint8_t *fs_host_flash;
static unsigned fs_host_bad;

static void fs_host_erase(void *ctx, uint32_t ofs, uint32_t len)
{
    (void)ctx;
    if (ofs % FS_BLOCK || len % FS_BLOCK || ofs + len > FS_HOST_FLASH)
    {
        fs_host_bad++;
        return;
    }
    memset(fs_host_flash + ofs, 0xff, len);
}

static void fs_host_program(void *ctx, uint32_t ofs, const uint8_t *data, uint32_t len)
{
    (void)ctx;
    if (ofs % 256 || len % 256 || ofs + len > FS_HOST_FLASH)
    {
        fs_host_bad++;
        return;
    }
    for (uint32_t i = 0; i < len; i++)
        if (fs_host_flash[ofs + i] != 0xff)
        {
            fs_host_bad++;
            return;
        }
    memcpy(fs_host_flash + ofs, data, len);
}

/* Copies the set (window_size bytes of window, 0: the board's smallest) and
 * compares each part the store holds with ref/ref_size (the port's
 * loader's); parts/sizes get the copy's (size 0 for a part not in the
 * store). Prints a line; returns 0 when the copy is whole and equal. */
static int fs_host_slots = 1; /* the streams a copy gets (FS_MAX_SLOTS at most) */

static int fs_host_copy(fs_set_t *s, uint32_t window_size, const uint8_t *const *ref, const uint32_t *ref_size,
                        const uint8_t **parts, uint32_t *sizes)
{
    if (!fs_host_flash)
        fs_host_flash = (uint8_t *)malloc(FS_HOST_FLASH);
    memset(fs_host_flash, 0xff, FS_HOST_FLASH);
    fs_host_bad = 0;
    if (!window_size)
        window_size = fs_host_board_window(s);
    fs_work_t work;
    memset(&work, 0, sizeof(work));
    work.locs = (fs_locs_t *)malloc(sizeof(fs_locs_t));
    work.extra = s->extra_bytes ? (uint8_t *)malloc(s->extra_bytes) : NULL;
    for (int k = 0; k < fs_host_slots && k < FS_MAX_SLOTS; k++)
        fs_stream_slot(&work.stream, k, (uint8_t *)malloc(FS_STREAM_DICT), malloc(FS_STREAM_STATE),
                       (uint8_t *)malloc(FS_STREAM_CHUNK));
    uint8_t *window = (uint8_t *)malloc(window_size);
    fs_flash_t fl;
    memset(&fl, 0, sizeof(fl));
    fl.offset = FS_HOST_SLOT;
    fl.base = fs_host_flash + FS_HOST_SLOT;
    fl.room = FS_HOST_FLASH - FS_HOST_SLOT;
    fl.erase = fs_host_erase;
    fl.program = fs_host_program;
    s->work = &work;
    const int r = fs_write(&fl, s, window, window_size);
    s->work = NULL;
    int fails = r != FS_OK || fs_host_bad;
    int differ = 0;
    uint32_t total = 0;
    if (r == FS_OK)
    {
        fs_parts(&fl, s, parts, sizes);
        for (int p = 0; p < s->nparts; p++)
        {
            if (!s->part_size[p])
                continue; /* not in the store (the game's RAM, or a part the version lacks) */
            total += sizes[p];
            if (sizes[p] != ref_size[p] || memcmp(parts[p], ref[p], sizes[p]))
            {
                uint32_t at = 0;
                while (sizes[p] == ref_size[p] && at < sizes[p] && parts[p][at] == ref[p][at])
                    at++;
                printf("  part %d differs: size %u, the loader's %u, first difference at %u\n", p, sizes[p],
                       ref_size[p], at);
                differ = 1;
            }
        }
        /* a changed byte makes the copy invalid; put back, it is whole again */
        uint8_t *poke = fs_host_flash + FS_HOST_SLOT + FS_HEADER + total / 2;
        *poke ^= 1;
        const int caught = !fs_valid(&fl, s);
        *poke ^= 1;
        if (!caught || !fs_valid(&fl, s))
            fails = 1;
    }
    printf("flash store: %s, %s; %u KB in flash, window %u bytes, %d stream(s), %.1f MB inflated (%.1fx)%s\n",
           s->owner, r != FS_OK ? "COPY FAILED" : differ ? "PARTS DIFFER" : "parts equal to the loader's",
           fs_need(s) / 1024, window_size, work.stream.nslots, work.stream.bytes / 1048576.0,
           total ? work.stream.bytes / (double)total : 0.0, fs_host_bad ? ", BAD FLASH OPERATIONS" : "");
    free(work.locs);
    free(work.extra);
    for (int k = 0; k < work.stream.nslots; k++)
    {
        free(work.stream.slot[k].dict);
        free(work.stream.slot[k].state);
        free(work.stream.slot[k].chunk);
    }
    free(window);
    return fails || differ;
}

#endif
