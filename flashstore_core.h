/*
 * flashstore_core.h - a game's data built in flash, for the arcade ports on
 * boards without PSRAM (the plain C part, without Pico dependencies, so that
 * the ports' host harnesses build it as well; the board side is flashstore.h).
 *
 * A port keeps its game data as read-only parts, which it builds in PSRAM at
 * every start. Without PSRAM they are built in flash once, from the ROM set on
 * the SD card, a window of a part at a time, and the machine runs from them
 * there (XIP) as from PSRAM. One set at a time: another set's copy replaces it.
 * From pico-system16, whose store followed pico-cps1's flash part.
 *
 * The slot:
 *   0x0000  header (a 4 KB sector, written last, so that a copy cut short is
 *           never taken for a whole one): magic, version, the port's layout,
 *           the owner (which set and version), the CRC of the set's files,
 *           where each part is and its size, the CRC of the data
 *   0x1000  the parts, each from a 4 KB boundary
 *
 * A port describes a set's version as an fs_set_t: its parts' sizes, and two
 * functions, prepare (find the files, read what every window needs, such as a
 * decryption key) and window (build bytes ofs..ofs+size-1 of a part). To build
 * a window it streams the ROM files that hold its bytes (fs_stream_file),
 * keeping only those bytes (fs_window_fill), and decodes them as its loader
 * does. A file is inflated through a 32 KB window and never held whole, so a
 * copy needs little memory; a file that reaches several windows is read again
 * for each, up to the window's last byte.
 *
 * Needs miniz.h on the include path (the ports' third_party/miniz).
 */
#ifndef FLASHSTORE_CORE_H
#define FLASHSTORE_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FS_MAX_PARTS 12
#define FS_MAX_FILES 64
#define FS_HEADER 4096   /* the header's sector */
#define FS_BLOCK 65536   /* erased at a time; a slot starts on one */
#define FS_PIECE 4096    /* programmed at a time */

/* --- Where the files of a set are --------------------------------------------
 * Found once by the port's loader (its *_locate, the probe of its romload.c,
 * which notes each file with fs_locs_note), so that a file can be streamed
 * many times without a scan of the folders. */
#define FS_LOC_POOL 4096 /* the paths, each once */
typedef struct
{
    int16_t path;       /* in the pool; -1: not found */
    uint8_t loose;      /* 1: a file of its own, 0: a zip entry */
    uint8_t method;     /* a zip entry's: 0 stored, 8 deflated */
    uint32_t lfh_ofs;   /* a zip entry's local header */
    uint32_t comp_size; /* a zip entry's compressed size */
} fs_loc_t;

typedef struct
{
    fs_loc_t file[FS_MAX_FILES];
    uint16_t pool_used;
    char pool[FS_LOC_POOL];
} fs_locs_t;

void fs_locs_clear(fs_locs_t *l);
void fs_locs_note(fs_locs_t *l, int idx, const char *path, int loose, uint8_t method, uint32_t lfh_ofs,
                  uint32_t comp_size);

/* The file system: the port's own io functions (the same in every port). */
typedef struct
{
    void *ctx;
    void *(*open)(void *ctx, const char *path);
    int (*read_at)(void *ctx, void *file, uint32_t ofs, void *buf, uint32_t len);
    void (*close)(void *ctx, void *file);
} fs_reader_t;

/* The streams of a copy: up to FS_MAX_SLOTS files open at a time, each with
 * its buffers (the caller's: the inflate window, the inflate state, the read
 * buffer). A file streamed again carries on where it stopped when its slot
 * still holds it and the bytes wanted are not behind it (the windows of a
 * part go forward through its files), so a file that reaches many windows is
 * read and inflated once; otherwise it starts again from its beginning. One
 * slot is enough; two keep two places going at once (a part made from two
 * lanes or two halves, of two files or of one). fs_stream_end closes the
 * files. */
#define FS_STREAM_DICT 32768
#define FS_STREAM_STATE 8448 /* at least sizeof(tinfl_decompressor) (checked) */
#define FS_STREAM_CHUNK 4096
#define FS_STREAM_SLOT (FS_STREAM_DICT + FS_STREAM_STATE + FS_STREAM_CHUNK) /* a slot's buffers */
#define FS_MAX_SLOTS 2
/* A file's ranges further apart than this are streamed apart: from a second
 * stream when there is one (fs_stream_file). */
#define FS_RANGE_GAP 65536u
typedef struct
{
    uint8_t *dict;  /* FS_STREAM_DICT bytes */
    void *state;    /* FS_STREAM_STATE bytes, 8-byte aligned */
    uint8_t *chunk; /* FS_STREAM_CHUNK bytes */
    /* the file it holds (set by fs_stream_file) */
    int file;          /* -1: none */
    void *fh;          /* open */
    const fs_reader_t *rd; /* what opened it */
    uint32_t size, crc_want;
    uint32_t data_ofs; /* its data in the file */
    uint8_t stored;    /* not deflated */
    uint8_t done;      /* inflated to its end */
    uint32_t in_ofs, in_len, in_pos; /* the compressed bytes read, and the read buffer's */
    uint32_t produced;  /* bytes inflated */
    uint32_t delivered; /* bytes handed out */
    uint32_t pend;      /* inflated, not handed out yet: dict[pend_at..] */
    uint32_t pend_at;
    uint32_t dict_ofs;  /* where tinfl writes next */
    uint32_t crc;       /* of the bytes handed out */
    uint32_t used;      /* when last used (the slot to reuse: the oldest) */
} fs_slot_t;

typedef struct
{
    fs_slot_t slot[FS_MAX_SLOTS];
    int nslots;     /* the slots with buffers (at least 1) */
    uint32_t clock;
    uint64_t bytes; /* the bytes handed out (a statistic) */
} fs_stream_t;

/* Bytes ofs..ofs+n-1 of file i, in order. */
typedef void (*fs_put_fn)(void *arg, int i, uint32_t ofs, const uint8_t *s, uint32_t n);

/* Streams bytes of file i (size bytes, crc) to put, up to `until`, from
 * where it was found: from where its slot stopped when that is not past
 * `from` (the first byte wanted), else from its beginning. Its CRC is checked
 * once it has been handed out whole. Returns 1 when done. */
int fs_stream_file(const fs_reader_t *rd, const fs_locs_t *locs, int i, uint32_t size, uint32_t crc,
                   fs_stream_t *st, uint32_t from, uint32_t until, fs_put_fn put, void *arg);

/* Closes the files the slots hold, and forgets them. */
void fs_stream_end(fs_stream_t *st);

/* Sets up a slot's buffers (slot k < FS_MAX_SLOTS; nslots follows). */
void fs_stream_slot(fs_stream_t *st, int k, uint8_t *dict, void *state, uint8_t *chunk);

/* --- A window: the bytes of a part it needs, from the files ------------------
 * The port names, for each file, the runs of its bytes and where they go in
 * a space of its own (key: a region, or a region and a lane), and for the
 * window the ranges of those spaces it wants, with where each goes in its
 * buffer (every stride-th byte). fs_window_fill streams each file that holds
 * wanted bytes up to the last of them and puts them in place; what no file
 * covers is left as the port filled it. */
#define FS_MAX_RUNS 16
typedef struct
{
    int key;             /* the space the bytes go to */
    uint32_t fa, fb, ra; /* the file's bytes fa..fb-1 go there from ra */
} fs_run_t;

typedef struct
{
    int key;
    uint32_t r0, r1; /* the wanted bytes of the space */
    uint8_t *dst;    /* where byte r0 goes */
    /* the bytes go in groups of `group` (0 or 1: one at a time), the groups
     * `stride` bytes apart: 1 for contiguous, 2 for a lane of 16-bit words,
     * stride 4 with group 2 for a 16-bit lane of 32-bit words, ... */
    uint32_t stride;
    uint32_t group;
} fs_want_t;

/* File i of the set: its size and CRC, and its runs (at most FS_MAX_RUNS);
 * returns the number of runs, 0 when the version does not use the file. */
typedef int (*fs_file_fn)(void *ctx, int i, uint32_t *size, uint32_t *crc, fs_run_t *runs);

#define FS_MAX_WANTS 8
typedef struct
{
    fs_want_t want[FS_MAX_WANTS];
    int nwant;
    fs_file_fn file; /* the port's */
    void *ctx;
    int nfiles;
} fs_window_t;

/* Streams the window's wanted bytes into place. Returns 1 when done. */
int fs_window_fill(const fs_window_t *w, const fs_reader_t *rd, const fs_locs_t *locs, fs_stream_t *st);

/* --- The store ------------------------------------------------------------- */

/* What a copy works in, set up by the board side (flashstore.cpp) before
 * prepare: the stream's buffers, where the files are, and extra_bytes for the
 * port (a key, a PROM). */
typedef struct
{
    fs_stream_t stream;
    fs_locs_t *locs;
    uint8_t *extra;
} fs_work_t;

typedef struct fs_set fs_set_t;
struct fs_set
{
    char owner[48];     /* the program, set and version: "picoSystem16 GOLDNAXE goldnaxe" */
    uint32_t layout;    /* the port's format of its parts: a change invalidates every copy */
    uint32_t files_crc; /* of the version's files' CRCs (fs_crc_add) */
    int nparts;
    uint32_t part_size[FS_MAX_PARTS]; /* 0: the version has no such part */
    /* a window's buffer per byte of the window, in 256ths (256: the window
     * only; 448: the window and 3/4 of it of raw bytes after it), and the
     * multiple its offset and size must be of (at most FS_PIECE) */
    uint16_t part_buf_q8[FS_MAX_PARTS];
    uint16_t part_align[FS_MAX_PARTS];
    uint32_t extra_bytes; /* work->extra, for prepare and window */
    /* before the first window: find the files (work->locs), read the key.
     * 1 when done */
    int (*prepare)(fs_set_t *s);
    /* bytes ofs..ofs+size-1 of part p into buf. 1 when done */
    int (*window)(fs_set_t *s, int p, uint32_t ofs, uint32_t size, uint8_t *buf);
    void *ctx;     /* the port's */
    fs_work_t *work; /* set by the board side during a copy */
};

/* For files_crc: a file's CRC added to the running value (start at 0). */
uint32_t fs_crc_add(uint32_t c, uint32_t file_crc);

/* The flash the slot is in, and what writes it. */
typedef struct
{
    const uint8_t *base; /* the slot as the CPU reads it (XIP), on a block */
    uint32_t offset;     /* the slot's offset in flash */
    uint32_t room;       /* the bytes the slot may take */
    void *ctx;
    void (*erase)(void *ctx, uint32_t ofs, uint32_t len); /* a block at a time */
    void (*program)(void *ctx, uint32_t ofs, const uint8_t *data, uint32_t len); /* whole pages, SRAM */
    void (*sync)(void *ctx);                                                /* after writing: NULL for none */
    void (*step)(void *ctx, uint32_t done, uint32_t total);                 /* between steps: NULL for none */
} fs_flash_t;

typedef enum
{
    FS_OK = 0,
    FS_NOROOM, /* the set needs more than the slot's room */
    FS_FILES,  /* its files could not be found or read */
    FS_VERIFY, /* what was written does not read back */
    FS_MEMORY  /* the window buffer is too small for a part */
} fs_result_t;

/* The bytes the set's copy takes, header included, whole blocks. */
uint32_t fs_need(const fs_set_t *s);

/* Whether the slot's header names the set (the data is not checked). */
int fs_holds(const fs_flash_t *fl, const fs_set_t *s);

/* Whether the slot holds the set, whole (header, and the data's CRC). */
int fs_valid(const fs_flash_t *fl, const fs_set_t *s);

/* The parts in the slot, as the machine takes them (NULL for a part the
 * version does not have). */
void fs_parts(const fs_flash_t *fl, const fs_set_t *s, const uint8_t **parts, uint32_t *sizes);

/* Copies the set into the slot (fs_result_t), its windows built in window
 * (window_size bytes); s->work must be set up. */
int fs_write(const fs_flash_t *fl, fs_set_t *s, uint8_t *window, uint32_t window_size);

#ifdef __cplusplus
}
#endif

#endif
