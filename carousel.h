/*
 * carousel.h - the game carousel of the multi-game arcade ports (RP2350 only).
 *
 * A vertical list of the games on the card, a picture of each (its title
 * screen, 128x96, or 72x96 for an upright game) with the title to its right.
 * The selected game sits in the middle of the screen in colour; the others are
 * grey. Two games stand still; with more the list scrolls round, the halves of
 * the previous and the next game above and below. Modelled on pico-galagino's
 * game menu (galagino/gal_menu.c).
 *
 * UP/DOWN moves a game, LEFT/RIGHT a page of three, PLAY starts the selected
 * game; held for 1.5 s they scroll on fast, a game or a page every 4 frames,
 * until let go. After timeoutFrames without input (unless 0) the selected
 * game starts by itself. In
 * pico-bootLoader's attract mode carouselAttract() runs the list on like a
 * reel to the game attract mode picked, which blinks and starts. A button
 * stops the reel on the game in the middle.
 *
 * It draws on the 320x240 menu canvas through the port's line(y), only what
 * changed, top to bottom: call carouselRender() at the start of a frame, right
 * after the frame's pace, and it stays ahead of the scan-out. It keeps no
 * buffers; its state is 12 bytes, the pictures and the port's table are in
 * flash. A port adds carousel.cpp to its own sources: pico_shared does not
 * build it for every emulator.
 *
 * With the graphical menu (FRENS_GFX_MENU) it has the menu's theme and font
 * and makes the button clicks; the port adds arcade_ui.cpp as well, and opens
 * the settings menu when SELECT is pressed and let go alone, as its footer says.
 * "Pictures in list" off in that menu ([MOPT_BOX_ART] = 1 in the port's table for
 * the list) shows the games as rows of text, 17 at a time; LEFT/RIGHT move ten.
 *
 * The pictures come from tools/mkcarousel.py, a {width, height, pixels} array
 * of uint16_t in the canvas' format: CAROUSEL_PIC(name) picks the one of the
 * build (RGB555 with HSTX, RGB444 with PicoDVI).
 */
#ifndef CAROUSEL_H
#define CAROUSEL_H

#include <stdint.h>

#define CAROUSEL_UP 0x01
#define CAROUSEL_DOWN 0x02
#define CAROUSEL_LEFT 0x04
#define CAROUSEL_RIGHT 0x08
#define CAROUSEL_PLAY 0x10  // A or START
#define CAROUSEL_OTHER 0x20 // any other button: someone is there

#define CAROUSEL_PIC_W 128 // the picture box; an upright picture is 72 wide
#define CAROUSEL_PIC_H 96
#define CAROUSEL_MAX_GAMES 511 // pico-neogeo: a card of Darksoft's 250 sets

#if HSTX
#define CAROUSEL_PIC(name) carousel_##name##_555
#else
#define CAROUSEL_PIC(name) carousel_##name##_444
#endif

// What the carousel needs from the port, a const table in flash. Sets are the
// indices of the port's set table, 0 .. count-1.
struct CarouselPort
{
    const char *header;                   // the program name, at the top
    int count;                            // sets in the port's table
    int timeoutFrames;                    // without input: the selected game starts (0: never)
    bool (*listed)(int set);              // complete on the card
    const uint16_t *(*picture)(int set);  // {w, h, pixels}, or nullptr: none
    const char *(*title)(int set);        // word-wrapped to three lines of 20
    const char *(*subtitle)(int set);     // the version, below it; nullptr: none
    uint16_t *(*line)(int y);             // row y of the 320x240 canvas
};

// Shows the listed sets, set `sel` selected (another one when it is not
// listed). Buttons held now do not count until released. Draws nothing: the
// first carouselRender() draws the whole screen.
void carouselBegin(const CarouselPort &port, int sel);

// Attract mode: the reel runs to `set`, which blinks and then comes back from
// carouselFrame() as the game to start.
void carouselAttract(const CarouselPort &port, int set);

// A frame of input: CAROUSEL_* bits of the buttons held. Returns the set to
// start, or -1.
int carouselFrame(const CarouselPort &port, uint32_t buttons);

// Draws what changed since the last call.
void carouselRender(const CarouselPort &port);

// The next carouselRender() draws the whole screen (after the settings menu).
// Buttons held now do not count until released.
void carouselRedraw();

#if FRENS_GFX_MENU
// After carouselBegin(), with the splash screen still shown: the carousel
// opens over it in a growing circle.
void carouselReveal();
#endif

#endif
