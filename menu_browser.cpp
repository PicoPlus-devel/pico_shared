// The graphical rom browser and info screen, see menu_browser.h.
#include "menu_browser.h"

#if FRENS_GFX_MENU
#ifndef MENU_GFX_HOST
#include "FrensHelpers.h"
#include "crc32.h"
#include "ff.h"
#endif
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

using namespace MenuGfx;

namespace MenuBrowser
{
    constexpr int REST_FRAMES = 18;         // the selection rests this long before its rom is read
    // Time a frame of 16.7 ms may spend on the card: what drawing, USB and sound leave, and less while
    // a WAV file is read from the card as well
    constexpr uint32_t FRAME_US = 12000, FRAME_US_MUSIC = 7000;
    constexpr UINT PIECE = 4096;            // read at a time
    constexpr int TEXT_SIZE = 6144;         // a description file; the longest of the NES pack is 5510
    constexpr int MAX_LINES = 320;          // lines of a description
    constexpr FSIZE_t MAX_ROM = 8u << 20;   // larger files (disc images) are not looked up
    constexpr int SCROLL_WAIT = 60;         // frames a long name stands still at either end

    // ---- the CRC file ------------------------------------------------------------------------
    // One sector of heading, then sectors of 32 entries; the name of a rom decides its sector. So
    // looking a rom up is one sector read, and a full sector loses an entry, not the file.
    constexpr UINT SECTOR = 512;
    constexpr UINT ROM_SECTORS = (TEXT_SIZE + PIECE) / SECTOR; // of a rom, read at a time: at most
    constexpr UINT ROM_SECTORS_MIN = 8;                        // and at least
    constexpr int CRC_SECTORS = 128;
    struct CrcEntry
    {
        uint32_t key1, key2, crc, check;
    };
    constexpr int CRC_ENTRIES = SECTOR / sizeof(CrcEntry);
    struct CrcHeading
    {
        char magic[8];
        int32_t crcOffset;
    };

    enum class Step : uint8_t
    {
        IDLE, // nothing to do, or done
        REST, // the selection has just moved
        FIND, // is the CRC known?
        CRC,  // reading the rom
        KEEP, // writing its CRC down
        TEXT, // the description file
        ART   // the picture
    };

    struct State
    {
        char system[12];
        int crcOffset;
        bool pack;
        const Code *code; // shown when there is no pack
        bool wide;

        uint8_t pending; // Parts to draw
        enum : uint8_t
        {
            NONE,
            START,
            RUNS
        } reveal;
        uint32_t revealAt; // ms
        uint32_t key;    // the selected entry: path and name
        int first, count, selected;
        int scrollFrames, scrollRoom, scroll;
        const Frens::RomLister::RomEntry *entries;
        char name[ROMLISTER_MAXPATH]; // the selected file
        char row[ROMLISTER_MAXPATH];  // a row's name without its extension
        Look look;                    // as drawn

        Step step;
        int rest;
        bool fileOpen;
        FIL fil;
        FILINFO info;
        uint32_t crc, key1, key2;
        FSIZE_t at;
        int artRow;
        Game game;
        char title[80], genre[64], maker[64], year[5], released[8], players[8];

        const char *text; // the description, in textFile
        uint16_t lineStart[MAX_LINES];
        uint8_t lineLength[MAX_LINES];
        int lines, top;
        bool infoScreen;
        char infoKeys[56];
        uint16_t sectorUs; // what a sector of a rom took the last time

        // A rom is read before there is a text, so it has the room of both
        union
        {
            struct
            {
                char textFile[TEXT_SIZE];
                alignas(4) uint8_t piece[PIECE];
            };
            uint8_t rom[TEXT_SIZE + PIECE];
        };
    };
    static State *S = nullptr;

    // ---- small helpers -----------------------------------------------------------------------

    static uint32_t hash(const char *s, uint32_t h)
    {
        for (; *s; s++)
            h = (h ^ (uint8_t)*s) * 16777619u;
        return h;
    }

    static void copy(char *to, size_t size, const char *from)
    {
        strncpy(to, from, size - 1);
        to[size - 1] = 0;
    }

    static const char *extensionOf(const char *name)
    {
        const char *dot = strrchr(name, '.');
        return dot ? dot : "";
    }

    static bool isDisc(const char *name)
    {
        const char *e = extensionOf(name);
        return !strcasecmp(e, ".cue") || !strcasecmp(e, ".chd");
    }

    // The size to show. Not that of a cue sheet, a small text file beside the disc image.
    static int sizeInKB(const char *name, uint32_t size)
    {
        return strcasecmp(extensionOf(name), ".cue") ? (int)(size / 1024) : 0;
    }

    static void withoutExtension(char *to, size_t size, const char *name)
    {
        copy(to, size, name);
        char *dot = strrchr(to, '.');
        if (dot && dot != to)
            *dot = 0;
    }

    static void closeFile()
    {
        if (S->fileOpen)
            f_close(&S->fil);
        S->fileOpen = false;
    }

    static bool openFile(const char *path)
    {
        closeFile();
        S->fileOpen = f_open(&S->fil, path, FA_READ) == FR_OK;
        return S->fileOpen;
    }

    static bool read(void *to, UINT n, UINT &got)
    {
        got = 0;
        return f_read(&S->fil, to, n, &got) == FR_OK;
    }

    // "Sports-Sports / Baseball" and "Shoot'em Up / Vertical-Shoot'em Up": the pack's genres hold
    // the main one twice. Keeps the longer half; two different genres get a comma.
    static void tidyGenre(char *s)
    {
        char *dash = strchr(s, '-');
        if (!dash || dash == s || !dash[1])
            return;
        const size_t a = dash - s, b = strlen(dash + 1);
        if (b >= a && !strncmp(s, dash + 1, a))
            memmove(s, dash + 1, b + 1);
        else if (a > b && !strncmp(s, dash + 1, b))
            *dash = 0;
        else
            *dash = ',';
    }

    // The text between <tag> and </tag>
    static char *tagOf(char *xml, const char *tag, size_t &length)
    {
        char open[20], end[20];
        snprintf(open, sizeof(open), "<%s>", tag);
        snprintf(end, sizeof(end), "</%s>", tag);
        char *a = strstr(xml, open);
        if (!a)
            return nullptr;
        a += strlen(open);
        char *b = strstr(a, end);
        length = b ? (size_t)(b - a) : strlen(a); // a file cut off at TEXT_SIZE
        return a;
    }

    static void tagCopy(char *xml, const char *tag, char *to, size_t size)
    {
        size_t n = 0;
        const char *from = tagOf(xml, tag, n);
        to[0] = 0;
        if (!from)
            return;
        if (n > size - 1)
            n = size - 1;
        memcpy(to, from, n);
        to[n] = 0;
        cleanText(to);
    }

    // "0.75" is 8 of 10 (half stars)
    static int ratingOf(const char *s)
    {
        if (s[0] < '0' || s[0] > '1' || s[1] != '.' || s[2] < '0' || s[2] > '9')
            return -1;
        const int hundredths = (s[0] - '0') * 100 + (s[2] - '0') * 10 + (s[3] >= '0' && s[3] <= '9' ? s[3] - '0' : 0);
        return hundredths > 100 ? -1 : (hundredths + 5) / 10;
    }

    // ---- the CRC file ------------------------------------------------------------------------

    static void crcPath(char *path, size_t size)
    {
        snprintf(path, size, "/Metadata/%s/romcrc.dat", S->system);
    }

    static UINT crcSector() { return 1 + S->key1 % CRC_SECTORS; }

    // Reads the rom's sector into piece. False when there is no (good) file.
    static bool crcSectorRead()
    {
        UINT got;
        CrcHeading heading;
        return f_size(&S->fil) == (FSIZE_t)SECTOR * (1 + CRC_SECTORS) && read(&heading, sizeof(heading), got) &&
               got == sizeof(heading) && !memcmp(heading.magic, "ROMCRC1", 8) && heading.crcOffset == S->crcOffset &&
               f_lseek(&S->fil, (FSIZE_t)crcSector() * SECTOR) == FR_OK && read(S->piece, SECTOR, got) && got == SECTOR;
    }

    static uint32_t checkOf(const CrcEntry &e) { return e.key1 ^ e.key2 ^ e.crc ^ 0x5A17C0DEu; }

    static bool crcFind()
    {
        char path[48];
        crcPath(path, sizeof(path));
        bool found = false;
        if (openFile(path) && crcSectorRead())
        {
            const CrcEntry *e = (const CrcEntry *)S->piece;
            for (int i = 0; i < CRC_ENTRIES && !found; i++)
                if (e[i].key1 == S->key1 && e[i].key2 == S->key2 && e[i].check == checkOf(e[i]))
                {
                    S->crc = e[i].crc;
                    found = true;
                }
        }
        closeFile();
        return found;
    }

    static void crcKeep()
    {
        char path[48];
        crcPath(path, sizeof(path));
        closeFile();
        UINT done;
        if (f_open(&S->fil, path, FA_READ | FA_WRITE | FA_OPEN_ALWAYS) != FR_OK)
            return;
        bool good = crcSectorRead();
        if (!good)
        {
            // New, or of another version: a heading and empty sectors
            memset(S->piece, 0, PIECE);
            good = f_lseek(&S->fil, 0) == FR_OK && f_truncate(&S->fil) == FR_OK;
            for (int left = 1 + CRC_SECTORS, first = 1; good && left > 0; first = 0)
            {
                const int n = left < (int)(PIECE / SECTOR) ? left : (int)(PIECE / SECTOR);
                CrcHeading heading = {"ROMCRC1", S->crcOffset};
                if (first)
                    memcpy(S->piece, &heading, sizeof(heading));
                good = f_write(&S->fil, S->piece, n * SECTOR, &done) == FR_OK && done == n * SECTOR;
                memset(S->piece, 0, sizeof(heading));
                left -= n;
            }
        }
        if (good)
        {
            CrcEntry *e = (CrcEntry *)S->piece;
            int place = S->key2 % CRC_ENTRIES; // a full sector: this one goes
            for (int i = 0; i < CRC_ENTRIES; i++)
                if (e[i].check != checkOf(e[i]) || (e[i].key1 == S->key1 && e[i].key2 == S->key2))
                {
                    place = i;
                    break;
                }
            e[place] = {S->key1, S->key2, S->crc, 0};
            e[place].check = checkOf(e[place]);
            if (f_lseek(&S->fil, (FSIZE_t)crcSector() * SECTOR) == FR_OK)
                f_write(&S->fil, S->piece, SECTOR, &done);
        }
        f_close(&S->fil);
    }

    // ---- finding the game --------------------------------------------------------------------

    static void noGame()
    {
        S->game.state = Game::PLAIN;
        S->step = Step::IDLE;
        S->pending |= CARD;
        closeFile();
    }

    static void textPath(char *path, size_t size)
    {
        char digits[9];
        snprintf(digits, sizeof(digits), "%08lX", (unsigned long)S->crc);
        snprintf(path, size, "/Metadata/%s/Descr/%c/%s.txt", S->system, digits[0], digits);
    }

    // The CRC32 of the first length bytes of a name: its letters and digits, in lower case, without what is
    // between brackets, and "usa" after it for the American edition.
    static uint32_t crcOfName(const char *name, size_t length, bool usa)
    {
        uint32_t crc = 0;
        // Genesis cartridge games with CD music are kept apart from the Sega CD games of the same name: "MD+ Streets
        // of Rage 2", "Streets of Rage 2 MD+" and "Streets of Rage 2 [MD+]" are all "mdstreetsofrage2"
        const char *plus = strstr(name, "MD+");
        if (plus)
            crc = update_crc32(crc, (const uint8_t *)"md", 2);
        int depth = 0;
        for (size_t i = 0; i < length; i++)
        {
            const char c = name[i];
            if (plus && name + i >= plus && name + i < plus + 3)
                continue;
            if (c == '(' || c == '[')
                depth++;
            else if ((c == ')' || c == ']') && depth)
                depth--;
            else if (!depth && isalnum((unsigned char)c))
            {
                const uint8_t low = (uint8_t)tolower((unsigned char)c);
                crc = update_crc32(crc, &low, 1);
            }
        }
        return usa ? update_crc32(crc, (const uint8_t *)"usa", 3) : crc;
    }

    // Disc images are looked up by name: the checksum of a cue sheet differs from dump to dump, and that of a disc
    // takes too long. Tried without the last " - part" as well, for names with something added.
    static void findDisc(const char *name)
    {
        char path[64];
        size_t length = strlen(name) - strlen(extensionOf(name));
        const bool usa = strstr(name, "(USA") != nullptr;
        while (length)
        {
            for (int i = usa ? 0 : 1; i < 2; i++)
            {
                S->crc = crcOfName(name, length, i == 0);
                textPath(path, sizeof(path));
                if (f_stat(path, &S->info) == FR_OK)
                    return;
            }
            do
                length--;
            while (length && !(name[length] == '-' && strchr(" _", name[length - 1]) && strchr(" _", name[length + 1])));
        }
    }

    static void readText()
    {
        char path[64];
        textPath(path, sizeof(path));
        UINT got = 0;
        bool there = openFile(path) && read(S->textFile, TEXT_SIZE - 1, got) && got > 0;
        if (there && got >= 9 && S->textFile[0] == '=') // another name of a game: =CRC of that game
        {
            S->textFile[9] = 0;
            S->crc = strtoul(S->textFile + 1, nullptr, 16);
            textPath(path, sizeof(path));
            got = 0;
            there = openFile(path) && read(S->textFile, TEXT_SIZE - 1, got) && got > 0;
        }
        S->textFile[got] = 0;
        closeFile();
        S->game.state = there ? Game::KNOWN : Game::PLAIN;
        if (!there)
            return;
        char date[10], rating[6];
        char *xml = S->textFile;
        tagCopy(xml, "name", S->title, sizeof(S->title));
        tagCopy(xml, "genre", S->genre, sizeof(S->genre));
        tidyGenre(S->genre);
        tagCopy(xml, "developer", S->maker, sizeof(S->maker));
        if (!S->maker[0])
            tagCopy(xml, "publisher", S->maker, sizeof(S->maker));
        tagCopy(xml, "players", S->players, sizeof(S->players));
        tagCopy(xml, "releasedate", date, sizeof(date)); // 19900212T000000
        if (strlen(date) >= 8)
        {
            memcpy(S->year, date, 4);
            S->year[4] = 0;
            const int month = (date[4] - '0') * 10 + date[5] - '0';
            if (month >= 1 && month <= 12)
                snprintf(S->released, sizeof(S->released), "%d-%s", month, S->year);
        }
        tagCopy(xml, "rating", rating, sizeof(rating));
        S->game.rating = ratingOf(rating);
        size_t n = 0;
        char *text = tagOf(xml, "desc", n);
        if (text)
        {
            text[n] = 0;
            cleanText(text);
            S->text = text;
        }
        if (!S->title[0])
            withoutExtension(S->title, sizeof(S->title), S->name);
    }

    // Opens the picture and reads its size. Its rows follow in readArt().
    static void openArt()
    {
        char path[64], digits[9];
        snprintf(digits, sizeof(digits), "%08lX", (unsigned long)S->crc);
        snprintf(path, sizeof(path), "/Metadata/%s/Images/160/%c/%s" FRENS_ASSET_EXT, S->system, digits[0], digits);
        uint16_t size[2] = {0, 0};
        UINT got;
        S->game.artWidth = S->game.artHeight = 0;
        S->step = Step::IDLE;
        if (openFile(path) && read(size, sizeof(size), got) && got == sizeof(size) && size[0] > 0 && size[0] <= ART_MAX_W &&
            size[1] > 0 && f_size(&S->fil) >= 4 + (FSIZE_t)size[0] * size[1] * sizeof(frens_pixel_t))
        {
            S->game.artWidth = size[0];
            S->game.artHeight = size[1] < ART_MAX_H ? size[1] : ART_MAX_H; // some are a row too high
            S->artRow = 0;
            S->step = Step::ART;
        }
        else
            closeFile();
    }

    static void readArt()
    {
        const int w = S->game.artWidth, rowBytes = w * (int)sizeof(frens_pixel_t);
        int rows = (int)PIECE / rowBytes, x, y;
        if (rows > S->game.artHeight - S->artRow)
            rows = S->game.artHeight - S->artRow;
        UINT got;
        if (!read(S->piece, rows * rowBytes, got) || got != (UINT)(rows * rowBytes))
        {
            S->step = Step::IDLE;
            closeFile();
            return;
        }
        artAt(S->game, S->infoScreen, x, y);
        for (int i = 0; i < rows; i++)
            memcpy(lineAt(y + S->artRow + i) + x, S->piece + i * rowBytes, rowBytes);
        S->artRow += rows;
        if (S->artRow >= S->game.artHeight)
        {
            S->step = Step::IDLE;
            closeFile();
        }
    }

    // One step of the search, in a frame that began at start and has limit us for it. False: enough
    // for this frame.
    static bool search(uint32_t start, uint32_t limit)
    {
        switch (S->step)
        {
        case Step::IDLE:
            return false;
        case Step::REST:
            if (++S->rest >= REST_FRAMES)
                S->step = Step::FIND;
            return false;
        case Step::FIND:
        {
            // By its name in the current folder, as the list has it
            if (f_stat(S->name, &S->info) != FR_OK)
            {
                noGame();
                return false;
            }
            S->game.sizeKB = sizeInKB(S->name, (uint32_t)S->info.fsize);
            if (S->pack && isDisc(S->name))
            {
                findDisc(S->name);
                S->step = Step::TEXT;
                return true;
            }
            if (!S->pack || S->info.fsize > MAX_ROM || S->info.fsize <= (FSIZE_t)S->crcOffset)
            {
                noGame();
                return false;
            }
            const uint32_t stamp = (uint32_t)S->info.fdate << 16 | S->info.ftime;
            S->key1 = hash(S->name, 2166136261u);
            S->key2 = (hash(S->name, 0x9E3779B9u) ^ (uint32_t)S->info.fsize) * 2654435761u ^ stamp;
            if (crcFind())
            {
                S->step = Step::TEXT;
                return true;
            }
            if (!openFile(S->name) || f_lseek(&S->fil, S->crcOffset) != FR_OK)
            {
                noGame();
                return false;
            }
            S->crc = 0;
            S->at = S->crcOffset;
            S->game.state = Game::READING;
            S->game.progress = 0;
            S->pending |= CARD;
            S->step = Step::CRC;
            return false; // show the bar first
        }
        case Step::CRC:
        {
            // As much as fits in this frame, by the time the last read took. In large pieces, and
            // whole sectors after the first piece: every read costs the card a new command.
            const uint32_t begin = time_us_32(), used = begin - start;
            UINT sectors = !S->sectorUs ? ROM_SECTORS_MIN : used < limit ? (limit - used) / S->sectorUs : 0;
            sectors = sectors < ROM_SECTORS_MIN ? ROM_SECTORS_MIN : sectors > ROM_SECTORS ? ROM_SECTORS : sectors;
            const UINT size = sectors * SECTOR - (UINT)(S->at % SECTOR);
            UINT got;
            if (!read(S->rom, size, got))
            {
                noGame();
                return false;
            }
            S->crc = update_crc32(S->crc, S->rom, got);
            S->at += got;
            const uint32_t now = time_us_32(), each = (now - begin) / sectors + 1;
            S->sectorUs = each > 0xFFFF ? 0xFFFF : (uint16_t)each;
            const int progress = (int)(S->at * 100 / S->info.fsize);
            if (progress / 4 != S->game.progress / 4)
                S->pending |= CARD;
            S->game.progress = progress;
            if (got == size && S->at < S->info.fsize)
                return now - start + ROM_SECTORS_MIN * each <= limit;
            S->step = Step::KEEP; // in a frame of its own: a write takes the card longer than a read
            return false;
        }
        case Step::KEEP:
            crcKeep();
            S->step = Step::TEXT;
            return false;
        case Step::TEXT:
            readText();
            openArt();
            S->pending |= CARD | (S->infoScreen ? LIST | HEADER : 0);
            S->lines = -1; // to be broken into lines
            return false;  // the frame around the picture first
        case Step::ART:
            readArt();
            return true;
        }
        return false;
    }

    static void searchFrame()
    {
        const uint32_t start = time_us_32(), limit = S->look.music ? FRAME_US_MUSIC : FRAME_US;
        while (search(start, limit) && time_us_32() - start < limit)
            ;
    }

    // Another entry is selected
    static void select(const Frens::RomLister::RomEntry *e)
    {
        closeFile();
        Game &g = S->game;
        memset(&g, 0, sizeof(g));
        g.rating = -1;
        g.title = S->title;
        g.genre = S->genre;
        g.maker = S->maker;
        g.year = S->year;
        g.released = S->released;
        g.players = S->players;
        g.code = S->pack ? nullptr : S->code;
        S->title[0] = S->genre[0] = S->maker[0] = S->year[0] = S->released[0] = S->players[0] = 0;
        S->text = nullptr;
        S->lines = -1;
        S->rest = 0;
        S->step = Step::IDLE;
        S->scroll = S->scrollFrames = S->scrollRoom = 0;
        S->name[0] = 0;
        if (!e)
        {
            g.state = Game::EMPTY;
            return;
        }
        copy(S->name, sizeof(S->name), e->Path);
        if (e->IsDirectory)
        {
            g.state = Game::FOLDER;
            copy(S->row, sizeof(S->row), e->Path);
        }
        else
        {
            const bool music = !strcasecmp(extensionOf(e->Path), ".wav");
            g.state = music ? Game::MUSIC : Game::WAITING;
            S->step = music || S->wide ? Step::IDLE : Step::REST;
            withoutExtension(S->row, sizeof(S->row), e->Path);
            copy(S->title, sizeof(S->title), S->row);
        }
        const int room = textWidth(S->row) - browserNameWidth();
        S->scrollRoom = room > 0 ? room : 0;
    }

    // ---- the browser -------------------------------------------------------------------------

    static void rowOf(void *, int index, ListRow &out)
    {
        const Frens::RomLister::RomEntry &e = S->entries[index];
        if (e.IsDirectory)
        {
            out = {e.Path, Icon::FOLDER};
            return;
        }
        const char *ext = extensionOf(e.Path);
        withoutExtension(S->row, sizeof(S->row), e.Path);
        out.name = S->row;
        out.icon = !strcasecmp(ext, ".wav") || !strcasecmp(ext, ".nsf")                                      ? Icon::MUSIC
                   : !strcasecmp(ext, ".fds") || !strcasecmp(ext, ".cue") || !strcasecmp(ext, ".chd") ? Icon::DISK
                                                                                                       : Icon::ROM;
    }

    void open(const char *system, int crcOffset, bool pack, const Code *code)
    {
        if (!S)
            S = (State *)Frens::f_malloc(sizeof(State));
        memset(S, 0, sizeof(State));
        copy(S->system, sizeof(S->system), system);
        S->crcOffset = crcOffset;
        S->pack = pack;
        S->code = code;
        S->pending = ALL;
        S->key = 0;
        S->selected = -1;
        S->game.rating = -1;
    }

    void close()
    {
        if (!S)
            return;
        closeFile();
        Frens::f_free(S);
        S = nullptr;
    }

    void redraw()
    {
        if (!S)
            return;
        S->pending = ALL;
        S->infoScreen = false;
        S->reveal = State::NONE;
        if (S->wide)
        {
            // Nothing more is looked up, and no picture may come into the list. A search that was
            // not finished starts again with the next info screen.
            closeFile();
            S->step = Step::IDLE;
            if (S->game.state == Game::READING)
                S->game.state = Game::WAITING;
        }
        // The picture is not kept: from the card again
        else if (S->game.artWidth)
            openArt();
    }

    void forget(bool pack)
    {
        if (!S)
            return;
        S->pack = pack;
        S->key = 0;
    }

    // The texts around the list; a changed one is drawn again
    static uint8_t lookChanges(const Look &l)
    {
        uint8_t parts = 0;
        Look &old = S->look;
        if (l.path != old.path || l.display != old.display || strcmp(l.clock, old.clock))
            parts |= HEADER;
        if (strcmp(l.keys, old.keys) || strcmp(l.status, old.status))
            parts |= FOOTER;
        if (parts)
            old = l;
        return parts;
    }

    // A name that is too long: it stands still, moves to its end, stands still, starts again
    static bool scrollName()
    {
        if (!S->scrollRoom)
            return false;
        S->scrollFrames++;
        int at = (S->scrollFrames - SCROLL_WAIT) / 2;
        if (at > S->scrollRoom + SCROLL_WAIT / 2)
            at = S->scrollFrames = 0;
        at = at < 0 ? 0 : at > S->scrollRoom ? S->scrollRoom : at;
        const bool moved = at != S->scroll;
        S->scroll = at;
        return moved;
    }

    static void draw(int circle = 0)
    {
        if (!S->pending)
            return;
        Browser b = {};
        b.path = S->look.path;
        b.clock = S->look.clock;
        b.display = S->look.display;
        b.keys = S->look.keys;
        b.status = S->look.status;
        b.version = S->look.version;
        b.count = S->count;
        b.first = S->first;
        b.selected = S->selected;
        b.scroll = S->scroll;
        b.row = rowOf;
        b.circle = circle;
        drawBrowser(b, S->game, S->pending);
        S->pending = 0;
    }

    void reveal()
    {
        if (S)
            S->reveal = State::START;
    }

    void finish()
    {
        if (!S || S->reveal == State::NONE)
            return;
        S->reveal = State::NONE;
        S->pending = ALL;
        draw();
    }

    // The radius for this frame, by the clock: the same speed when drawing takes longer than a frame
    static int circleNow()
    {
        constexpr uint32_t TIME_MS = 667;
        const uint32_t now = (uint32_t)(time_us_64() / 1000);
        if (S->reveal == State::START)
            S->revealAt = now;
        S->reveal = State::RUNS;
        const uint32_t t = now - S->revealAt;
        S->pending = ALL;
        if (t < TIME_MS)
            return 1 + (int)(t * t * (CIRCLE_ALL - 1) / (TIME_MS * TIME_MS));
        S->reveal = State::NONE;
        return 0;
    }

    void frame(const Frens::RomLister::RomEntry *entries, int count, int first, int selected, const Look &look)
    {
        if (!S)
            return;
        const Frens::RomLister::RomEntry *e = selected >= 0 && selected < count ? &entries[selected] : nullptr;
        if (look.wide != S->wide)
        {
            S->wide = look.wide;
            S->key = 0;
            S->pending = ALL;
        }
        browserWide(S->wide);
        const uint32_t key = e ? hash(e->Path, hash(look.path, 2166136261u)) | 1 : 1;
        if (key != S->key)
        {
            S->key = key;
            S->entries = entries;
            select(e);
            S->pending |= CARD | LIST | HEADER;
        }
        if (first != S->first || count != S->count || selected != S->selected || entries != S->entries)
            S->pending |= LIST;
        S->first = first;
        S->count = count;
        S->selected = selected;
        S->entries = entries;
        S->pending |= lookChanges(look);
        S->look.music = look.music;
        if (S->reveal != State::NONE)
        {
            draw(circleNow());
            return;
        }
        searchFrame();
        if (scrollName())
            S->pending |= SELECTED;
        draw();
    }

    // ---- the info screen ---------------------------------------------------------------------

    void infoOpen()
    {
        if (!S)
            return;
        S->infoScreen = true;
        S->pending = ALL;
        S->top = 0;
        S->lines = -1;
        if (S->step == Step::REST || (S->step == Step::IDLE && S->game.state == Game::WAITING))
            S->step = Step::FIND;
        else if (S->game.artWidth)
            openArt(); // at its other place
    }

    void infoOpen(const char *name, uint32_t crc, uint32_t size)
    {
        if (!S)
            return;
        Frens::RomLister::RomEntry e = {};
        copy(e.Path, sizeof(e.Path), name);
        select(&e);
        S->key = 0; // the browser looks its own game up again
        S->game.sizeKB = sizeInKB(name, size);
        S->crc = crc;
        if (S->pack && isDisc(name))
            findDisc(name);
        if (S->pack && (crc || isDisc(name)))
            S->step = Step::TEXT;
        else
            noGame();
        infoOpen();
    }

    void infoFrame(uint8_t keys, const char *buttons)
    {
        if (!S)
            return;
        searchFrame();
        const bool done = S->game.state == Game::PLAIN || S->game.state == Game::KNOWN;
        const char *text = S->text ? S->text : done ? "There is no description of this game." : "";
        if (S->lines < 0)
        {
            S->lines = wrapText(text, infoWidth(), S->lineStart, S->lineLength, MAX_LINES);
            S->pending |= LIST;
        }
        const int rows = infoRows(), last = S->lines > rows ? S->lines - rows : 0;
        int top = S->top;
        if (keys & INFO_DOWN)
            top++;
        else if (keys & INFO_UP)
            top--;
        else if (keys & INFO_PAGE_DOWN)
            top += rows - 1;
        else if (keys & INFO_PAGE_UP)
            top -= rows - 1;
        top = top < 0 ? 0 : top > last ? last : top;
        if (top != S->top)
            S->pending |= LIST;
        S->top = top;
        char line[sizeof(S->infoKeys)];
        snprintf(line, sizeof(line), "%s%s", buttons, last ? "  UP/DOWN Scroll" : "");
        if (strcmp(line, S->infoKeys))
        {
            copy(S->infoKeys, sizeof(S->infoKeys), line);
            S->pending |= FOOTER;
        }
        if (!S->pending)
            return;
        Info i = {};
        i.text = text;
        i.lineStart = S->lineStart;
        i.lineLength = S->lineLength;
        i.lines = S->lines;
        i.top = top;
        i.keys = S->infoKeys;
        drawInfo(i, S->game, S->pending);
        S->pending = 0;
    }
}

#endif // FRENS_GFX_MENU
