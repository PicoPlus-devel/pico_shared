// menusim: draws the graphical menu's screens (menu_gfx.cpp) on a PC, with a real rom folder and
// a real metadata pack, and writes them as PPM pictures.
//
//   menusim <card> <system> <rom folder> <crc offset> <game picture.ppm> <out folder> [game [version]]
//
// card holds Metadata/<system>/..., as the SD card does. The game picture (256x240) is what the
// settings are drawn over. game: (part of) the name of the rom that is selected.
#include "menu_gfx.h"
#include <algorithm>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <vector>

using namespace MenuGfx;

namespace Frens // (declared in browser_host.h)
{
    void *f_malloc(size_t size) { return malloc(size); }
    void f_free(void *p) { free(p); }
}

static frens_pixel_t fb[HEIGHT][WIDTH];
static frens_pixel_t *fbLine(int y)
{
    if (y < 0 || y >= HEIGHT)
        abort(); // a drawing error: on the board this would write outside the framebuffer
    return fb[y];
}

static std::string outDir;
static void save(const char *name)
{
    FILE *f = fopen((outDir + "/" + name + ".ppm").c_str(), "wb");
    if (!f)
        exit(1);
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

static std::vector<uint8_t> readFile(const std::string &path)
{
    std::vector<uint8_t> v;
    if (FILE *f = fopen(path.c_str(), "rb"))
    {
        uint8_t b[65536];
        size_t n;
        while ((n = fread(b, 1, sizeof(b), f)) > 0)
            v.insert(v.end(), b, b + n);
        fclose(f);
    }
    return v;
}

static uint32_t crcOf(const std::vector<uint8_t> &v, size_t offset)
{
    uint32_t c = ~0u;
    for (size_t i = offset; i < v.size(); i++)
    {
        c ^= v[i];
        for (int k = 0; k < 8; k++)
            c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0);
    }
    return ~c;
}

static std::string tag(const std::string &xml, const char *name)
{
    const std::string open = std::string("<") + name + ">", close = std::string("</") + name + ">";
    const size_t a = xml.find(open), b = xml.find(close);
    if (a == std::string::npos || b == std::string::npos)
        return "";
    std::string s = xml.substr(a + open.size(), b - a - open.size());
    cleanText(&s[0]);
    s.resize(strlen(s.c_str()));
    return s;
}

struct Entry
{
    std::string name;
    bool folder;
};
static std::vector<Entry> entries;
static std::string stripped; // the name in the list has no extension
static void listRow(void *, int i, ListRow &r)
{
    static std::string names[64];
    const Entry &e = entries[i];
    const size_t dot = e.name.rfind('.');
    std::string &s = names[i % 64];
    s = e.folder || dot == std::string::npos ? e.name : e.name.substr(0, dot);
    const char *ext = dot == std::string::npos ? "" : e.name.c_str() + dot;
    r.name = s.c_str();
    r.icon = e.folder ? Icon::FOLDER : !strcasecmp(ext, ".fds") ? Icon::DISK
             : !strcasecmp(ext, ".wav") || !strcasecmp(ext, ".nsf") ? Icon::MUSIC : Icon::ROM;
}

static void drawArt(const Game &g, const std::vector<uint8_t> &art, bool info)
{
    if (!g.artWidth)
        return;
    int x, y;
    artAt(g, info, x, y);
    for (int r = 0; r < g.artHeight; r++)
        memcpy(fb[y + r] + x, art.data() + 4 + r * g.artWidth * 2, g.artWidth * 2);
}

// The NES settings of a board with HDMI, in game
static const Setting inGame[] = {
    {Setting::ACTION, "Quit game", "", 0},
    {Setting::ACTION, "Reset game", "", 0},
    {Setting::ACTION, "Save/Load State", "", 0},
    {Setting::GROUP, "Display", "", 0},
    {Setting::CHOICE, "Screen Mode", "8:7 NO SCANLINES", 0},
    {Setting::CHOICE, "Scanline Type", "Simple", 0},
    {Setting::CHOICE, "Palette", "Composite Direct (FBX)", 0},
    {Setting::SWITCH, "Framerate Overlay", "OFF", 0},
    {Setting::GROUP, "Sound", "", 0},
    {Setting::SLIDER, "Volume", "16", 91},
    {Setting::GROUP, "Controls", "", 0},
    {Setting::CHOICE, "Button Layout", "NES", 0},
    {Setting::SWITCH, "Rapid Fire on A", "ON", 1},
    {Setting::SWITCH, "Rapid Fire on B", "OFF", 0},
    {Setting::ACTION, "Controller Test", "", 0},
    {Setting::GROUP, "Menu", "", 0},
    {Setting::CHOICE, "Theme", "Dark", 0},
    {Setting::CHOICE, "Overscan", "Off", 0},
};
static void draw(Settings &s, Paint paint)
{
    s.rows = settingsRows(s);
    drawSettings(s, paint);
    for (int i = 0; i < s.count; i++)
        drawSetting(s, i, inGame[i], paint);
}

int main(int argc, char **argv)
{
    if (argc < 7)
    {
        fprintf(stderr, "menusim <card> <system> <rom folder> <crc offset> <game picture.ppm> <out folder> [game]\n");
        return 1;
    }
    const std::string pack = std::string(argv[1]) + "/Metadata/" + argv[2], folder = argv[3];
    const int offset = atoi(argv[4]);
    outDir = argv[6];

    if (DIR *d = opendir(folder.c_str()))
    {
        while (dirent *e = readdir(d))
            if (e->d_name[0] != '.')
            {
                struct stat st;
                stat((folder + "/" + e->d_name).c_str(), &st);
                entries.push_back({e->d_name, S_ISDIR(st.st_mode)});
            }
        closedir(d);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        return a.folder != b.folder ? a.folder : strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    int selected = 0;
    for (size_t i = 0; argc > 7 && i < entries.size(); i++)
        if (strstr(entries[i].name.c_str(), argv[7]))
        {
            selected = (int)i;
            break;
        }

    // The selected game
    const std::vector<uint8_t> rom = readFile(folder + "/" + entries[selected].name);
    char crc[16];
    snprintf(crc, sizeof(crc), "%08X", crcOf(rom, offset));
    const std::vector<uint8_t> art = readFile(pack + "/Images/160/" + crc[0] + "/" + crc + FRENS_ASSET_EXT);
    const std::vector<uint8_t> raw = readFile(pack + "/Descr/" + crc[0] + "/" + crc + ".txt");
    const std::string xml(raw.begin(), raw.end());
    const std::string title = tag(xml, "name"), genre = tag(xml, "genre"), maker = tag(xml, "developer"),
                      players = tag(xml, "players"), date = tag(xml, "releasedate"), text = tag(xml, "desc");
    const std::string year = date.substr(0, 4);
    const std::string released = date.size() < 8 ? "" : std::to_string(atoi(date.substr(4, 2).c_str())) + "-" + year;
    const std::string rating = tag(xml, "rating");
    printf("%s: CRC %s, art %zu bytes, description %zu characters\n", entries[selected].name.c_str(), crc, art.size(), text.size());

    Game game = {};
    game.state = entries[selected].folder ? Game::FOLDER : xml.empty() ? Game::PLAIN : Game::KNOWN;
    game.title = title.c_str();
    game.genre = genre.c_str();
    game.maker = maker.c_str();
    game.year = year.c_str();
    game.released = released.c_str();
    game.players = players.c_str();
    game.rating = rating.empty() ? -1 : (int)lround(atof(rating.c_str()) * 10);
    game.sizeKB = (int)(rom.size() / 1024);
    if (art.size() > 4)
    {
        game.artWidth = art[0] | art[1] << 8;
        game.artHeight = art[2] | art[3] << 8;
    }

    const std::string path = "/roms/" + std::string(argv[2]) + "/" + folder.substr(folder.rfind('/') + 1);
    Browser b = {};
    b.path = path.c_str();
    b.clock = "12:41";
    b.display = "HDMI";
    b.keys = "A Play  B Back  START Info  SELECT Settings";
    b.status = "No USB GamePad   252 MHz   F15872K";
    b.version = (argc > 8 ? argv[8] : "v1.0");
    b.count = (int)entries.size();
    b.selected = selected;
    b.row = listRow;

    std::vector<uint16_t> start(400);
    std::vector<uint8_t> len(400);
    Info info = {};
    info.text = text.c_str();
    info.lineStart = start.data();
    info.lineLength = len.data();
    info.keys = "A Play  B Back  UP/DOWN Scroll";

    static const char *const themeNames[THEMES] = {"dark", "light", "nes"};
    for (int t = 0; t < THEMES; t++)
    {
        char name[64];
        begin(fbLine, t, 0, 0);
        b.first = std::max(0, std::min(selected - 6, b.count - browserRows()));
        drawBrowser(b, game, ALL);
        drawArt(game, art, false);
        snprintf(name, sizeof(name), "browser-%s", themeNames[t]);
        save(name);

        info.lines = wrapText(info.text, infoWidth(), start.data(), len.data(), 400);
        info.top = 0;
        drawInfo(info, game, ALL);
        drawArt(game, art, true);
        snprintf(name, sizeof(name), "info-%s", themeNames[t]);
        save(name);
    }
    printf("list: %d rows, names %d pixels wide; description: %d lines, %d in sight\n", browserRows(), browserNameWidth(),
           info.lines, infoRows());

    // The other states of the card, and the overscan margins
    begin(fbLine, 0, 0, 0);
    Game other = game;
    other.state = Game::READING;
    other.progress = 60;
    other.artWidth = other.artHeight = 0;
    drawBrowser(b, other, ALL);
    save("browser-reading");
    other.state = Game::PLAIN;
    drawBrowser(b, other, ALL);
    save("browser-plain");
    begin(fbLine, 0, 8, 8);
    b.first = std::max(0, std::min(selected - 6, b.count - browserRows()));
    drawBrowser(b, game, ALL);
    drawArt(game, art, false);
    save("browser-overscan");
    // Without the box art beside it, as with an emulator that has no metadata pack
    begin(fbLine, 0, 0, 0);
    browserWide(true);
    b.keys = "A Play  B Back  SELECT Settings";
    b.first = std::max(0, std::min(selected - 6, b.count - browserRows()));
    drawBrowser(b, game, ALL);
    save("browser-wide");
    browserWide(false);
    begin(fbLine, 0, 0, 0);
    if (info.lines > infoRows())
    {
        info.top = info.lines - infoRows();
        drawInfo(info, game, ALL);
        drawArt(game, art, true);
        save("info-scrolled");
    }

    // The settings over a game, then moved on a few times: the picture must survive that
    const std::vector<uint8_t> ppm = readFile(argv[5]);
    size_t at = 0;
    for (int fields = 0; fields < 4 && at < ppm.size(); at++)
        if (ppm[at] == '\n' || ppm[at] == ' ')
            fields++;
    Settings s = {};
    s.title = "Settings";
    s.note = "HDMI";
    s.keys = "<> Change  B Save  SELECT Undo";
    s.count = sizeof(inGame) / sizeof(inGame[0]);
    auto picture = [&]() {
        memset(fb, 0, sizeof(fb));
        for (int y = 0; y < 240; y++)
            for (int x = 0; x < 256; x++)
            {
                const uint8_t *p = &ppm[at + (y * 256 + x) * 3];
                fb[y][x + 32] = FRENS_RGB(p[0], p[1], p[2]);
            }
    };
    int x0, y0, x1, y1;
    settingsBox(x0, y0, x1, y1);
    struct
    {
        const char *name;
        int selected, first, button;
        const char *help;
    } const steps[] = {{"settings-game", 6, 0, 0, "Colors used to draw the game"},
                       {"settings-game-switch", 12, 6, 0, "Enable rapid fire for this button"},
                       {"settings-game-undo", -1, 6, 0, "Take back what was changed since the settings were opened"}};
    picture();
    glassArea(x0, y0, x1, y1);
    const std::vector<frens_pixel_t> dark(&fb[0][0], &fb[0][0] + WIDTH * HEIGHT);
    for (const auto &step : steps)
    {
        s.selected = step.selected;
        s.first = step.first;
        s.button = step.button;
        s.help = step.help;
        draw(s, Paint::GLASS);
        save(step.name);
    }
    // Off the menu, and dark again: what was under it
    glassOff();
    glassArea(x0, y0, x1, y1);
    printf("the picture under the settings: %s\n", memcmp(&fb[0][0], dark.data(), sizeof(fb)) ? "DAMAGED" : "unharmed");
    glassOff();
    // The settings opened from the rom browser
    for (int t = 0; t < THEMES; t++)
    {
        char name[64];
        begin(fbLine, t, 0, 0);
        b.first = std::max(0, std::min(selected - 6, b.count - browserRows()));
        drawBrowser(b, game, ALL);
        drawArt(game, art, false);
        s.selected = 9;
        s.first = 0;
        s.help = "On: no tearing, but games can run slower"; // the longest of menu_settings.h
        draw(s, Paint::OPAQUE);
        snprintf(name, sizeof(name), "settings-%s", themeNames[t]);
        save(name);
    }

    for (int t = 0; t < THEMES; t++)
    {
        char name[64];
        begin(fbLine, t, 0, 0);
        drawProgress({"Writing game to flash memory", t == 1 ? "DuckTales (USA).nes" : "Castlevania III - Dracula's Curse (USA) (Rev A) (Virtual Console, Wii).nes", 0, 0, false}, true);
        drawProgress({nullptr, nullptr, t ? 131072u : 4096u, 393232, false}, false);
        if (t == 2)
            drawProgress({nullptr, nullptr, 0, 0, true}, false);
        snprintf(name, sizeof(name), "progress-%s", themeNames[t]);
        save(name);
    }

#ifdef SPLASH
    Splash page = {};
    splashPage(page);
    page.version = (argc > 8 ? argv[8] : "v1.0");
    drawSplash(page);
    save("splash");
#endif
    return 0;
}
