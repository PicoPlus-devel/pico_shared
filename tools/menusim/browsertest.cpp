// browsertest: runs the rom browser (menu_browser.cpp) on a PC with a real rom folder and a real
// metadata pack, and checks what it reads, writes and draws.
//
//   browsertest <card> <rom folder> <out folder> <game> [<system> <CRC offset>]
//
// card holds Metadata/<system>/... and must be a copy: the CRC file is written there. System and
// CRC offset are NES and 16 when left out.
#include "menu_browser.h"
#include <algorithm>
#include <dirent.h>
#include <string.h>
#include <strings.h>
#include <vector>
#ifdef CODE
#include CODE // metadataCode, an application's metadata_code.h
#endif

using namespace MenuGfx;
typedef Frens::RomLister::RomEntry Entry;

HostCard host;
static size_t heapNow, heapMost;
void *Frens::f_malloc(size_t n)
{
    size_t *p = (size_t *)malloc(n + 16);
    *p = n;
    heapNow += n;
    heapMost = std::max(heapMost, heapNow);
    memset(p + 2, 0xAA, n);
    return p + 2;
}
void Frens::f_free(void *p)
{
    if (!p)
        return;
    heapNow -= ((size_t *)p)[-2];
    free((size_t *)p - 2);
}
uint32_t update_crc32(uint32_t crc, const uint8_t *data, UINT length)
{
    crc = ~crc;
    while (length--)
    {
        crc ^= *data++;
        for (int k = 0; k < 8; k++)
            crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320 : 0);
    }
    return ~crc;
}

static frens_pixel_t fb[HEIGHT][WIDTH];
static frens_pixel_t *fbLine(int y)
{
    if (y < 0 || y >= HEIGHT)
        abort();
    return fb[y];
}
static std::string outDir;
static void save(const char *name)
{
    FILE *f = fopen((outDir + "/" + name + ".ppm").c_str(), "wb");
    fprintf(f, "P6\n%d %d\n255\n", WIDTH, HEIGHT);
    for (auto &row : fb)
        for (frens_pixel_t p : row)
        {
#if HSTX
            const int r = p >> 10 & 31, g = p >> 5 & 31, b = p & 31, top = 31;
#else
            const int r = p >> 8 & 15, g = p >> 4 & 15, b = p & 15, top = 15;
#endif
            const uint8_t c[3] = {(uint8_t)(r * 255 / top), (uint8_t)(g * 255 / top), (uint8_t)(b * 255 / top)};
            fwrite(c, 1, 3, f);
        }
    fclose(f);
}

static std::vector<Entry> list(const std::string &folder)
{
    std::vector<Entry> v;
    host.folder = folder;
    if (DIR *d = opendir(folder.c_str()))
    {
        while (dirent *e = readdir(d))
            if (e->d_name[0] != '.' && strlen(e->d_name) < ROMLISTER_MAXPATH)
            {
                Entry r = {};
                strcpy(r.Path, e->d_name);
                struct stat st;
                stat((folder + "/" + e->d_name).c_str(), &st);
                r.IsDirectory = S_ISDIR(st.st_mode);
                v.push_back(r);
            }
        closedir(d);
    }
    std::sort(v.begin(), v.end(), [](const Entry &a, const Entry &b) {
        return a.IsDirectory != b.IsDirectory ? a.IsDirectory : strcasecmp(a.Path, b.Path) < 0;
    });
    return v;
}

static int failures;
static void check(bool good, const char *what)
{
    printf("%s  %s\n", good ? "ok  " : "FAIL", what);
    failures += !good;
}

static std::vector<Entry> entries;
static MenuBrowser::Look look;
static int first, selected;
static void frames(int n)
{
    while (n--)
        MenuBrowser::frame(entries.data(), (int)entries.size(), first, selected, look);
}
static void go(int to)
{
    selected = to;
    first = std::max(0, std::min(first, to));
    first = std::max(first, to - browserRows() + 1);
}

static const char *pack = "NES"; // the folder in Metadata
static int crcOffset = 16;        // bytes the CRC leaves out at the start of a rom

// The picture of the pack is on the screen, pixel for pixel. info: at its place on the info screen
static bool artShown(uint32_t crc, bool info)
{
    char name[80];
    snprintf(name, sizeof(name), "/Metadata/%s/Images/160/%X/%08X" FRENS_ASSET_EXT, pack, crc >> 28, crc);
    FILE *f = fopen((host.card + name).c_str(), "rb");
    if (!f)
        return false;
    uint16_t size[2];
    if (fread(size, 2, 2, f) != 2)
        return false;
    std::vector<frens_pixel_t> px(size[0] * size[1]);
    const bool all = fread(px.data(), sizeof(frens_pixel_t), px.size(), f) == px.size();
    fclose(f);
    Game g = {};
    g.artWidth = size[0];
    g.artHeight = size[1];
    int x, y;
    artAt(g, info, x, y);
    for (int r = 0; all && r < size[1]; r++)
        if (memcmp(&fb[y + r][x], &px[r * size[0]], size[0] * sizeof(frens_pixel_t)))
            return false;
    return all;
}

static uint32_t crcOfFile(const std::string &path)
{
    std::vector<uint8_t> v(8 << 20);
    FILE *f = fopen(path.c_str(), "rb");
    const size_t n = fread(v.data(), 1, v.size(), f);
    fclose(f);
    return update_crc32(0, v.data() + crcOffset, (UINT)(n - crcOffset));
}

namespace MenuGfx { bool glyphTableOk(); }

int main(int argc, char **argv)
{
    if (!MenuGfx::glyphTableOk())
    {
        printf("FAIL: glyphTable in menu_gfx.cpp does not match the font, it should be the one above\n");
        return 1;
    }
    if (argc < 5)
        return 1;
    host.card = argv[1];
    outDir = argv[3];
    entries = list(argv[2]);
    if (argc > 6)
    {
        pack = argv[5];
        crcOffset = atoi(argv[6]);
    }
    const std::string cache = host.card + "/Metadata/" + pack + "/romcrc.dat";
    remove(cache.c_str());
    int game = -1;
    for (size_t i = 0; i < entries.size() && game < 0; i++)
        if (strstr(entries[i].Path, argv[4]))
            game = (int)i;
    if (game < 0)
        return 1;
    const uint32_t crc = crcOfFile(host.folder + "/" + entries[game].Path);

    look.path = "/roms/NES/1 US - A-F";
    look.display = "HDMI";
    strcpy(look.clock, "12:41");
    strcpy(look.keys, "A Play  B Back  START Info  SELECT Settings");
    strcpy(look.status, "No USB GamePad  252MHz  F15872K WL");
    strcpy(look.version, "26/12 14:33");
    begin(fbLine, 0, 0, 0);
    MenuBrowser::open(pack, crcOffset, true);

    // Every pixel is drawn, whatever was there: twice, over two different screens
    go(game);
    static frens_pixel_t once[HEIGHT][WIDTH];
    memset(fb, 0x55, sizeof(fb));
    frames(1);
    memcpy(once, fb, sizeof(fb));
    memset(fb, 0x2A, sizeof(fb));
    MenuBrowser::redraw();
    frames(1);
    check(!memcmp(once, fb, sizeof(fb)), "the browser covers the whole screen");
    save("t-waiting");

    // After the splash screen it opens as a growing circle
    for (int how = 0; how < 3; how++) // to its end, cut short by a button, by another screen
    {
        static frens_pixel_t before[HEIGHT][WIDTH];
        memset(fb, 0x55, sizeof(fb));
        MenuBrowser::redraw();
        MenuBrowser::reveal();
        const int reads = host.reads, opens = host.opens;
        int n = 0, last = 0, edge = 0;
        bool good = true;
        for (; n < 100; n++)
        {
            memcpy(before, fb, sizeof(fb));
            frames(1);
            host.us += 16667;
            int open = 0, other = 0;
            for (int y = 0; y < HEIGHT; y++)
                for (int x = 0; x < WIDTH; x++)
                {
                    const bool drawn = memcmp(&fb[y][x], "\x55\x55", 2);
                    open += drawn;
                    other += drawn && fb[y][x] != once[y][x]; // the glowing edge
                    // what is open stays open
                    good &= drawn || !memcmp(&before[y][x], "\x55\x55", 2);
                }
            good &= open >= last && open - last < WIDTH * HEIGHT / 8;
            last = open;
            edge = std::max(edge, other);
            if (n == 24)
                save("t-circle");
            if (!memcmp(once, fb, sizeof(fb)) || (how && n == 20))
                break;
        }
        printf("      circle: %d frames, edge of at most %d pixels\n", n, edge);
        if (!how)
            check(good && n > 36 && n < 43 && edge > 500 && edge < 3500, "the browser opens as a growing circle");
        else
        {
            check(memcmp(once, fb, sizeof(fb)), "   halfway");
            if (how == 1)
                MenuBrowser::finish();
            else
            {
                MenuBrowser::redraw();
                frames(1);
            }
            check(!memcmp(once, fb, sizeof(fb)), how == 1 ? "   a button completes it at once" : "   another screen ends it");
        }
        check(host.reads == reads && host.opens == opens, "   the card is left alone meanwhile");
    }

    // The first visit reads the rom
    int n = 2;
    for (; n < 1000 && !artShown(crc, false); n++)
    {
        frames(1);
        if (n == 21)
            save("t-reading");
    }
    printf("      %s: %zu bytes, picture complete after %d frames, %d reads\n", entries[game].Path,
           [&] { struct stat st; stat(hostPath(entries[game].Path).c_str(), &st); return (size_t)st.st_size; }(), n, host.reads);
    check(artShown(crc, false), "the box art is on the screen, pixel for pixel");
    check(host.openFiles == 0, "no file is left open");
    struct stat st;
    check(!stat(cache.c_str(), &st) && st.st_size == 129 * 512, "the CRC file is there, 64.5 KB");
    frames(3);
    save("t-known");

    // Nothing to do: nothing is read
    int opens = host.opens, reads = host.reads;
    frames(200);
    check(opens == host.opens && reads == host.reads, "a resting browser leaves the card alone");

    // Away and back: from the CRC file
    go(game + 1);
    frames(5);
    go(game);
    host.reads = 0;
    for (n = 0; n < 1000 && !artShown(crc, false); n++)
        frames(1);
    printf("      second visit: picture complete after %d frames, %d reads\n", n, host.reads);
    check(host.reads < 20, "the second visit does not read the rom again");

    // Back from another screen
    memset(fb, 0x11, sizeof(fb));
    MenuBrowser::redraw();
    for (n = 0; n < 100 && !artShown(crc, false); n++)
        frames(1);
    check(n < 10, "the picture is back at once after another screen");
    MenuBrowser::forget(true);
    frames(60);
    check(artShown(crc, false), "and after the card may have changed");

    // Scrolling fast, as with the button held down
    opens = host.opens;
    for (int i = 0; i < (int)entries.size(); i++)
    {
        go(i);
        frames(3);
    }
    check(host.opens == opens, "scrolling fast reads nothing");
    // and stopping halfway a rom, a text or a picture, at every possible frame
    for (int i = 0; i < 120; i++)
    {
        go(i % (int)entries.size());
        frames(18 + i % 40);
    }
    go(game);
    frames(100);
    check(host.openFiles == 0 && artShown(crc, false), "moving on at any moment leaves no file open");

    // A damaged CRC file
    for (int damage = 0; damage < 3; damage++)
    {
        FILE *f = fopen(cache.c_str(), "r+b");
        if (damage == 0)
            for (int i = 0; i < 129 * 512; i++)
                fputc(rand(), f);
        else if (damage == 1)
        {
            fseek(f, 512, SEEK_SET);
            for (int i = 0; i < 128 * 512; i++)
                fputc(rand(), f);
        }
        fclose(f);
        if (damage == 2 && truncate(cache.c_str(), 1000))
            return 1;
        MenuBrowser::forget(true);
        frames(300);
        check(artShown(crc, false), damage == 0 ? "a CRC file full of noise is replaced" : damage == 1 ? "noise in its entries is not believed" : "a CRC file cut short is replaced");
        host.reads = 0;
        MenuBrowser::forget(true);
        frames(100);
        check(host.reads < 20 && artShown(crc, false), "   and works again");
    }

    // The info screen
    const char *const buttons = "A Play  B Back";
    auto info = [&](int count, uint8_t keys) {
        while (count--)
            MenuBrowser::infoFrame(keys, buttons);
    };
    for (int state = 0; state < 2; state++)
    {
        // Before anything is known, and with the picture in place
        for (int fill = 0; fill < 2; fill++)
        {
            memset(fb, fill ? 0x55 : 0x2A, sizeof(fb));
            if (state == 0)
                MenuBrowser::infoOpen("Not in the pack.nes", 0, 40976);
            else
                MenuBrowser::infoOpen("A recent game.nes", crc, 131088);
            info(30, 0);
            if (!fill)
                memcpy(once, fb, sizeof(fb));
        }
        check(!memcmp(once, fb, sizeof(fb)), state ? "the info screen covers the whole screen" : "   and without metadata as well");
        save(state ? "t-info-recent" : "t-info-none");
    }
    check(artShown(crc, true), "the info screen of a recent game");
    MenuBrowser::redraw();
    frames(60);
    check(artShown(crc, false), "   and the browser finds its own game again");
    MenuBrowser::infoOpen();
    info(30, 0);
    check(artShown(crc, true), "the info screen of the selected game");
    save("t-info");
    memcpy(once, fb, sizeof(fb));
    info(1, MenuBrowser::INFO_DOWN);
    const bool scrolls = memcmp(once, fb, sizeof(fb));
    info(1, MenuBrowser::INFO_UP);
    check(!memcmp(once, fb, sizeof(fb)), scrolls ? "   a line down and up again" : "   all of the text fits");
    info(2, MenuBrowser::INFO_PAGE_DOWN);
    info(2, MenuBrowser::INFO_PAGE_UP);
    check(!memcmp(once, fb, sizeof(fb)), "   two pages down and up again");
    info(400, MenuBrowser::INFO_DOWN);
    save("t-info-end");
    check(artShown(crc, true), "   the picture stays while the text scrolls");
    MenuBrowser::redraw();
    frames(20);
    check(artShown(crc, false), "   and the browser comes back");
    // Opened before the lookup has started, and halfway a rom that is not in the CRC file
    remove(cache.c_str());
    MenuBrowser::forget(true);
    frames(3);
    MenuBrowser::infoOpen();
    info(2, 0);
    save("t-info-reading");
    info(400, 0);
    check(artShown(crc, true) && host.openFiles == 0, "the info screen opened before the game was looked up");
    MenuBrowser::redraw();
    frames(20);

    // The overscan margins: every pixel of both screens again, in all three themes
    for (int m = 1; m < 6; m++)
    {
        begin(fbLine, m % THEMES, m >= 3 ? 8 : 0, 8);
        go(game);
        first = std::max(0, game - browserRows() + 1);
        bool browser = true, infoToo = true;
        for (int fill = 0; fill < 2; fill++)
        {
            static frens_pixel_t onceInfo[HEIGHT][WIDTH];
            memset(fb, fill ? 0x55 : 0x2A, sizeof(fb));
            MenuBrowser::redraw();
            MenuBrowser::forget(true); // a long name starts to scroll after 60 frames
            frames(50);
            if (fill)
                browser = !memcmp(once, fb, sizeof(fb));
            memcpy(once, fb, sizeof(fb));
            if (m == 3 && fill)
                save("t-overscan");
            memset(fb, fill ? 0x55 : 0x2A, sizeof(fb));
            MenuBrowser::infoOpen();
            info(30, 0);
            if (fill)
                infoToo = !memcmp(onceInfo, fb, sizeof(fb));
            memcpy(onceInfo, fb, sizeof(fb));
            if (m == 3 && fill)
                save("t-info-overscan");
        }
        check(browser && infoToo, m >= 3 ? "overscan on all sides: both screens are complete" : "overscan above and below: both screens are complete");
    }
    begin(fbLine, 0, 0, 0);
    MenuBrowser::redraw();
    frames(30);

    // The other entries
    for (size_t i = 0; i < entries.size(); i++)
        if (entries[i].IsDirectory || strlen(entries[i].Path) > 60)
        {
            go((int)i);
            for (int f = 0; f < 600 && (f < 140 || host.openFiles); f++)
                frames(1);
            save(entries[i].IsDirectory ? "t-folder" : "t-long");
            check(host.openFiles == 0, entries[i].IsDirectory ? "a folder" : "a long name");
            break;
        }
    std::vector<Entry> none;
    entries.swap(none);
    first = selected = 0;
    strcpy(look.keys, "B Back  SELECT Settings");
    frames(100);
    save("t-empty");
    check(host.openFiles == 0, "an empty folder");
    entries.swap(none);
    MenuBrowser::close();
    check(heapNow == WIDTH * sizeof(frens_pixel_t), "the browser gives its memory back, the line that is drawn stays");
    MenuGfx::end();
    check(heapNow == 0, "all memory is given back");
    printf("      memory while open: %zu bytes\n", heapMost);

    // Without a metadata pack nothing is read
    MenuGfx::begin(fbLine, 0, 0, 0);
    MenuBrowser::open(pack, crcOffset, false);
    host.reads = host.writes = 0;
    go(game);
    frames(200);
    save("t-nopack");
    check(host.reads == 0 && host.writes == 0, "without a metadata pack nothing is read or written");
    // The link to it in place of the box art, on white, and gone once there is a pack
#ifdef CODE
    MenuBrowser::close();
    MenuBrowser::open(pack, crcOffset, false, &metadataCode);
    const auto codeShown = [&] {
        const int side = 2 * metadataCode.size + 16;
        for (int y0 = 0; y0 + side <= HEIGHT; y0++)
            for (int x0 = WIDTH / 2; x0 + side <= WIDTH; x0++)
            {
                bool all = true;
                for (int y = 0; all && y < side; y++)
                    for (int x = 0; all && x < side; x++)
                    {
                        const int row = (y - 8) / 2, col = (x - 8) / 2;
                        const bool inside = y >= 8 && x >= 8 && row < metadataCode.size && col < metadataCode.size;
                        const bool dark = inside && (metadataCode.bits[row * ((metadataCode.size + 7) / 8) + col / 8] >> (7 - col % 8) & 1);
                        all = fb[y0 + y][x0 + x] == (dark ? FRENS_RGB(0, 0, 0) : FRENS_RGB(255, 255, 255));
                    }
                if (all)
                    return true;
            }
        return false;
    };
    for (int theme = 0; theme < THEMES; theme++)
    {
        begin(fbLine, theme, theme == 2 ? 8 : 0, theme == 2 ? 8 : 0);
        MenuBrowser::redraw();
        go(theme == 1 ? 0 : game);
        frames(200);
        check(codeShown(), "without a pack the QR code is there, module for module, with its white edge");
        save(theme == 0 ? "t-code-0" : theme == 1 ? "t-code-1" : "t-code-2");
    }
    begin(fbLine, 0, 0, 0);
    MenuBrowser::redraw();
    MenuBrowser::forget(true);
    go(game);
    frames(400);
    check(!codeShown() && artShown(crc, false), "a pack was put on the card: the box art in place of the code");
#endif
    // The list alone, over the full width
    look.wide = true;
    const int narrow = browserNameWidth();
    bool complete = true;
    for (int m = 0; m < 6; m++)
    {
        begin(fbLine, m % THEMES, m >= 3 ? 8 : 0, m >= 3 ? 8 : 0);
        for (int fill = 0; fill < 2; fill++)
        {
            memset(fb, fill ? 0x55 : 0x2A, sizeof(fb));
            MenuBrowser::redraw();
            MenuBrowser::forget(true);
            frames(50);
            if (fill)
                complete = complete && !memcmp(once, fb, sizeof(fb));
            memcpy(once, fb, sizeof(fb));
        }
        if (m == 0 || m == 4)
            save(m ? "t-wide-overscan" : "t-wide");
    }
    check(complete, "the wide list covers the whole screen, in every theme, with and without overscan");
    begin(fbLine, 0, 0, 0);
    MenuBrowser::redraw();
    frames(2);
    check(browserNameWidth() > narrow + 100, "the names have the width of the box art too");
    host.reads = host.opens = 0;
    for (int i = 0; i < (int)entries.size(); i++)
    {
        go(i);
        frames(40);
    }
    check(!host.reads && !host.opens, "and nothing is looked up for it");
    go(game);
    frames(40);
    memcpy(once, fb, sizeof(fb));
    for (int visit = 0; visit < 3; visit++)
    {
        MenuBrowser::infoOpen();
        info(visit == 1 ? 3 : 400, 0); // the second time closed before it was complete
        const bool there = visit == 1 || artShown(crc, true);
        MenuBrowser::redraw();
        frames(3);
        // A name that is too long scrolls meanwhile
        int other = 0;
        for (int y = 0; y < HEIGHT; y++)
            other += memcmp(once[y], fb[y], sizeof(fb[y])) != 0;
        check(there && other <= (strlen(entries[game].Path) > 40 ? 8 : 0) && host.openFiles == 0, "   but its info screen has everything, and the list comes back alone");
        frames(40);
        check(host.openFiles == 0, "   and nothing goes on behind it");
    }
    for (size_t i = 0; i < entries.size(); i++)
        if (!entries[i].IsDirectory && strlen(entries[i].Path) > 60)
        {
            go((int)i);
            frames(140);
            save("t-wide-long");
            break;
        }
    go(game);
    look.wide = false;
    frames(400);
    check(artShown(crc, false) && browserNameWidth() == narrow, "and the box art back beside the list");
    MenuBrowser::close();
    // Closed in the middle of a rom
    remove(cache.c_str());
    MenuBrowser::open(pack, crcOffset, true);
    frames(21);
    MenuBrowser::close();
    MenuGfx::end();
    check(host.openFiles == 0 && heapNow == 0, "closing halfway a rom");
    printf("%d failures\n", failures);
    return failures != 0;
}
