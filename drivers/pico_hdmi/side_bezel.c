// side_bezel.c - see side_bezel.h
#include "side_bezel.h"

#define W 320
#define H 240
#define RGB(r, g, b) ((uint16_t)((r) << 10 | (g) << 5 | (b)))
#define COVER RGB(3, 3, 4)    // above and below the picture
#define EDGE RGB(11, 11, 13)  // beside it
#define ART_ROWS 212          // a bezel has the logo and the name of the system below these rows

// A black line around the picture, where there is room for it
static void rim(uint16_t *fb, int x0, int y0, int x1, int y1)
{
    const int top = y0 > 0 ? y0 - 1 : 0, bottom = y1 < H ? y1 : H - 1;
    for (int y = top; y <= bottom; y++)
        fb[y * W + x0 - 1] = fb[y * W + x1] = 0;
    for (int x = x0 - 1; x <= x1; x++)
    {
        if (y0 > 0)
            fb[top * W + x] = 0;
        if (y1 < H)
            fb[bottom * W + x] = 0;
    }
}

void side_bezel_draw(uint16_t *fb, int x0, int y0, int x1, int y1, const side_bezel_t *b)
{
    const int right = W - x1;
    if (x0 < 1 || x0 > SIDE_BEZEL_WIDTH || right < 1 || right > SIDE_BEZEL_WIDTH)
        return;
    const uint16_t plain = b->palette[b->pixels[0][SIDE_BEZEL_WIDTH - 4]];
    for (int y = 0; y < H; y++)
    {
        uint16_t *row = fb + y * W;
        const uint8_t *p = b->pixels[y] + (SIDE_BEZEL_WIDTH - x0) / 2;
        for (int x = 0; x < x0; x++)
            row[x] = b->palette[p[x]];
        for (int x = x0; x < x1; x++)
            row[x] = plain;
        p = b->pixels[y] + SIDE_BEZEL_WIDTH + (SIDE_BEZEL_WIDTH - right) / 2;
        for (int x = 0; x < right; x++)
            row[x1 + x] = b->palette[p[x]];
    }
    rim(fb, x0, y0, x1, y1);
}

// k eighths of the brightness: 4 to 7
static uint16_t shade(uint16_t c, int k)
{
    uint16_t r = (c >> 1) & 0x3DEF;
    if (k & 2)
        r += (c >> 2) & 0x1CE7;
    if (k & 1)
        r += (c >> 3) & 0x0C63;
    return r;
}

void side_bezel_finish(uint16_t *fb, int x0, int y0, int x1, int y1)
{
    if (x0 < 8 || x0 > SIDE_BEZEL_WIDTH || W - x1 < 8 || W - x1 > SIDE_BEZEL_WIDTH)
        return;
    if (x0 < 38)
    {
        // Too narrow for the logo and the name of the system at the bottom: the artwork above them
        // gets the full height. From the bottom up, as a row is made from one above it.
        for (int y = H - 1; y >= 0; y--)
        {
            const uint16_t *from = fb + y * ART_ROWS / H * W;
            uint16_t *to = fb + y * W;
            uint16_t line[SIDE_BEZEL_WIDTH];
            for (int x = 0; x < x0; x++)
                line[x] = from[x * ART_ROWS / H + 2];
            for (int x = 0; x < x0; x++)
                to[x] = line[x];
            for (int x = 0; x < W - x1; x++)
                line[x] = from[W - 1 - (x * ART_ROWS / H + 2)];
            for (int x = 0; x < W - x1; x++)
                to[W - 1 - x] = line[x];
        }
    }
    for (int y = 0; y < H; y++)
    {
        uint16_t *l = fb + y * W + x0 - 1, *r = fb + y * W + x1;
        if (y < y0 || y >= y1) // the rest of the logo at the top
            for (int x = x0; x < x1; x++)
                fb[y * W + x] = COVER;
        l[0] = r[0] = y < y0 || y >= y1 ? COVER : 0;
        l[-1] = r[1] = EDGE;
        for (int i = 0; i < 4; i++) // and a short shadow on the artwork
        {
            l[-2 - i] = shade(l[-2 - i], 4 + i);
            r[2 + i] = shade(r[2 + i], 4 + i);
        }
    }
    rim(fb, x0, y0, x1, y1);
}
