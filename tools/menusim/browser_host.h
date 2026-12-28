// What menu_browser.cpp needs of the board, on a PC: the card is a folder, FatFs is stdio.
#ifndef BROWSER_HOST_H
#define BROWSER_HOST_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define ROMLISTER_MAXPATH 80
namespace Frens
{
    struct RomLister
    {
        struct RomEntry
        {
            char Path[ROMLISTER_MAXPATH];
            bool IsDirectory;
        };
    };
    void *f_malloc(size_t size);
    void f_free(void *p);
}

typedef unsigned int UINT;
typedef uint64_t FSIZE_t;
enum FRESULT
{
    FR_OK,
    FR_DISK_ERR,
    FR_NO_FILE
};
enum
{
    FA_READ = 1,
    FA_WRITE = 2,
    FA_OPEN_ALWAYS = 16
};
struct FIL
{
    FILE *f;
};
struct FILINFO
{
    FSIZE_t fsize;
    uint16_t fdate, ftime;
};

struct HostCard
{
    std::string card, folder; // the card, and the current folder on the PC
    int opens, reads, writes;
    int openFiles;
    uint32_t us;
};
extern HostCard host;

inline std::string hostPath(const char *p) { return p[0] == '/' ? host.card + p : host.folder + "/" + p; }
inline uint64_t time_us_64() { return host.us; }
inline uint32_t time_us_32() { return host.us += 2; }
inline FRESULT f_stat(const char *p, FILINFO *i)
{
    struct stat st;
    if (stat(hostPath(p).c_str(), &st))
        return FR_NO_FILE;
    const tm *t = localtime(&st.st_mtime);
    i->fsize = st.st_size;
    i->fdate = (uint16_t)((t->tm_year - 80) << 9 | (t->tm_mon + 1) << 5 | t->tm_mday);
    i->ftime = (uint16_t)(t->tm_hour << 11 | t->tm_min << 5 | t->tm_sec / 2);
    return FR_OK;
}
inline FRESULT f_open(FIL *f, const char *p, int mode)
{
    const std::string path = hostPath(p);
    host.opens++;
    f->f = (mode & FA_WRITE) ? fopen(path.c_str(), "r+b") : fopen(path.c_str(), "rb");
    if (!f->f && (mode & FA_OPEN_ALWAYS))
        f->f = fopen(path.c_str(), "w+b");
    if (f->f)
        host.openFiles++;
    return f->f ? FR_OK : FR_NO_FILE;
}
inline FRESULT f_close(FIL *f)
{
    fclose(f->f);
    host.openFiles--;
    return FR_OK;
}
inline FSIZE_t f_size(FIL *f)
{
    struct stat st;
    fflush(f->f);
    fstat(fileno(f->f), &st);
    return st.st_size;
}
inline FRESULT f_read(FIL *f, void *to, UINT n, UINT *got)
{
    host.reads++;
    host.us += 300 + n * 8 / 20; // the command, then 20 MHz
    *got = (UINT)fread(to, 1, n, f->f);
    return ferror(f->f) ? FR_DISK_ERR : FR_OK;
}
inline FRESULT f_write(FIL *f, const void *from, UINT n, UINT *done)
{
    host.writes++;
    *done = (UINT)fwrite(from, 1, n, f->f);
    return *done == n ? FR_OK : FR_DISK_ERR;
}
inline FRESULT f_lseek(FIL *f, FSIZE_t at) { return fseek(f->f, (long)at, SEEK_SET) ? FR_DISK_ERR : FR_OK; }
inline FRESULT f_truncate(FIL *f)
{
    fflush(f->f);
    return ftruncate(fileno(f->f), ftell(f->f)) ? FR_DISK_ERR : FR_OK;
}
uint32_t update_crc32(uint32_t crc, const uint8_t *data, UINT length);
#endif
