// The text menu of the RP2040 with PicoDVI, drawn by core1 while the display shows it
// (Frens::setLineStreamFill). Core0 only changes the characters, so the picture stays when it reads
// the SD card or writes to flash memory. Everything used here is in SRAM: the menu copies the font
// and the colors, because flash memory cannot be read while it is written.
#pragma once
struct MenuPicture
{
    charCell cells[MAX_SCREEN_ROWS * MAX_SCREEN_COLS]; // rows * cols of them are used
    uint8_t font[FONT_N_CHARS * FONT_CHAR_HEIGHT];
    uint16_t palette[64];
    uint16_t selectedFg, selectedBg;
    const uint16_t *image;
    int16_t imageW, imageH, imageX, imageY; // imageW: also with no image left
    int8_t rows, cols, rowOffset, colOffset, marginColor, selectedRow;
    bool moving; // the screen saver: only the image
    volatile uint32_t frames;
};
static MenuPicture *menuPicture = nullptr;

// from: the first pixel of the text; an image is left of it
static inline __attribute__((always_inline, optimize("no-tree-loop-distribute-patterns"))) void menuTextLine(const MenuPicture &m, int line, uint16_t *dst, int from)
{
    const uint16_t margin = m.palette[(int)m.marginColor];
    const int row = line / FONT_CHAR_HEIGHT - m.rowOffset;
    uint16_t *const right = dst + SCREENWIDTH;
    if ((unsigned)row >= (unsigned)m.rows)
    {
        for (uint16_t *p = dst + from; p < right; p++)
            *p = margin;
        return;
    }
    int col = from / FONT_CHAR_WIDTH - m.colOffset;
    if (col < 0)
    {
        for (uint16_t *p = dst + from, *end = dst + m.colOffset * FONT_CHAR_WIDTH; p < end; p++)
            *p = margin;
        from = m.colOffset * FONT_CHAR_WIDTH;
        col = 0;
    }
    const uint8_t *const font = m.font + (line % FONT_CHAR_HEIGHT) * FONT_N_CHARS;
    const charCell *cell = m.cells + row * m.cols + col;
    const charCell *const end = m.cells + (row + 1) * m.cols;
    const bool selected = row == m.selectedRow;
    uint32_t two[4]; // two pixels, by two bits of the font
    unsigned colors = ~0u;
    auto setColors = [&](unsigned fg, unsigned bg)
    {
        two[0] = bg | bg << 16;
        two[1] = fg | bg << 16;
        two[2] = bg | fg << 16;
        two[3] = fg | fg << 16;
    };
    if (selected)
        setColors(m.selectedFg, m.selectedBg);
    auto bitsOf = [&](const charCell *c) -> unsigned
    {
        const unsigned v = c->fgcolor | c->bgcolor << 8;
        if (v != colors && !selected)
        {
            colors = v;
            setColors(m.palette[c->fgcolor], m.palette[c->bgcolor]);
        }
        const unsigned i = (uint8_t)c->charvalue - FONT_FIRST_ASCII;
        return i < FONT_N_CHARS ? font[i] : 0;
    };
    uint16_t *px = dst + from;
    if (const int skip = from % FONT_CHAR_WIDTH; skip && cell < end) // the image ends inside a character
    {
        unsigned bits = bitsOf(cell++) >> skip;
        for (int i = skip; i < FONT_CHAR_WIDTH; i++, bits >>= 1)
            *px++ = two[bits & 1 ? 3 : 0];
    }
    uint32_t *d = (uint32_t *)px;
    for (; cell < end; cell++, d += 4)
    {
        const unsigned bits = bitsOf(cell);
        d[0] = two[bits & 3];
        d[1] = two[bits >> 2 & 3];
        d[2] = two[bits >> 4 & 3];
        d[3] = two[bits >> 6];
    }
    for (px = (uint16_t *)d; px < right; px++)
        *px = margin;
}

// The attribute: no memset() or memcpy() for the loops, those are in flash memory
static void __attribute__((optimize("no-tree-loop-distribute-patterns"))) __not_in_flash_func(menuStreamLine)(int line, uint16_t *dst)
{
    const MenuPicture &m = *menuPicture;
    int from = 0;
    if (m.image)
    {
        const bool inImage = line >= m.imageY && line < m.imageY + m.imageH;
        const int w = m.imageX + m.imageW > SCREENWIDTH ? SCREENWIDTH - m.imageX : m.imageW;
        if (m.moving)
            for (int i = 0; i < SCREENWIDTH / 2; i++)
                ((uint32_t *)dst)[i] = 0;
        else
        {
            from = inImage || line < 120 ? m.imageX + w : 0;
            const uint16_t margin = m.palette[(int)m.marginColor];
            for (int i = 0, end = inImage ? m.imageX : from; i < end; i++)
                dst[i] = margin;
        }
        if (inImage)
        {
            const uint16_t *s = m.image + (line - m.imageY) * m.imageW;
            uint16_t *d = dst + m.imageX, *const end = d + w;
            if (!(((uintptr_t)s ^ (uintptr_t)d) & 2))
            {
                if ((uintptr_t)d & 2)
                    *d++ = *s++;
                for (; d + 8 <= end; d += 8, s += 8)
                {
                    const uint32_t *f = (const uint32_t *)s;
                    const uint32_t a = f[0], b = f[1], c = f[2], e = f[3];
                    ((uint32_t *)d)[0] = a;
                    ((uint32_t *)d)[1] = b;
                    ((uint32_t *)d)[2] = c;
                    ((uint32_t *)d)[3] = e;
                }
            }
            while (d < end)
                *d++ = *s++;
        }
    }
    if (!m.moving && from < SCREENWIDTH)
        menuTextLine(m, line, dst, from);
    if (line == SCREENHEIGHT - 1)
        menuPicture->frames = m.frames + 1;
}
