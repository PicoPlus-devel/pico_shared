/*
 * flashstore.h - a game's data built in flash on a board without PSRAM: the
 * board side (RP2350 with HSTX video). The store itself, the windows and the
 * streaming of the ROM files are in flashstore_core.h.
 *
 * The slot is the flash after the program and its settings sector, from a
 * 64 KB boundary, to the end of the chip (16 MB at most, as far as XIP
 * reaches), its top FLASH_RESERVED_TOP left alone: where pico_shared puts a
 * ROM on a board without PSRAM. pico-bootLoader flashing another application,
 * or a program grown larger, can overwrite or move it; the copy is then made
 * again.
 *
 * A copy runs while no game does, with pico_shared's progress screen. Its
 * buffers (about 50 KB, the inflate window 32 KB of it, and the window of a
 * part) come from the framebuffer: the progress screen draws only rows 96 to
 * 189, and while the copy runs the rows above and below show a background row
 * instead of their own (the module's own scanline callback; the HSTX driver
 * is not changed), so 96 + 48 rows of 640 bytes are free. A port may lend idle
 * memory of its own (its machine's state, its arena) for larger windows: fewer
 * passes over the files. After a copy the board restarts and starts the game
 * (restartToStart): while flash is erased the interrupts are off, the USB host
 * sends no frames, and on the Fruit Jam the onboard hub and the controller
 * behind it then stay suspended.
 *
 * Opt-in: a port adds flashstore.cpp and flashstore_core.c to its own
 * sources (pico_shared does not build them for every emulator), defines
 * PICO_FLASH_SIZE_BYTES=0x1000000 (so that the SDK's flash functions accept
 * every offset of a larger chip) and has miniz.h on its include path.
 *
 * Test builds (the port's CMake passes them on):
 *   FRENS_FLASH_STORE_TEST=1         the store on a board with PSRAM as well
 *   FRENS_FLASH_STORE_LIMIT_KB=N     the slot takes no more than N KB (3072:
 *                                    what a 4 MB Raspberry Pi Pico 2 leaves)
 *   FRENS_FLASH_STORE_ATTRACT_TEST=1 (bootloader builds) each start from the
 *                                    loader's menu acts as attract mode's (1
 *                                    minute), every second one with a 1 MB slot
 */
#ifndef FLASHSTORE_H
#define FLASHSTORE_H

#include "flashstore_core.h"

namespace FlashStore
{
    // Whether the game data goes to PSRAM: PSRAM there and not
    // FRENS_FLASH_STORE_TEST.
    bool usePsram();

    // Finds the slot (after initAll(): the card is read for the attract test).
    // Does nothing when the data goes to PSRAM.
    void open();
    // The bytes the slot may take, 0 without one.
    uint32_t room();
    // The slot as the CPU reads it, nullptr without one.
    const uint8_t *base();

    // Whether the slot holds the set whole: checked (the data's CRC) once a
    // boot.
    bool valid(const fs_set_t *s);
    // The parts in the slot.
    void parts(const fs_set_t *s, const uint8_t **parts, uint32_t *sizes);

    // Idle memory a port lends a copy, besides the framebuffer's.
    struct Region
    {
        void *p;
        uint32_t size;
    };
    // Copies the set into the slot with the progress screen (title): an
    // fs_result_t. The regions lent are left as garbage.
    int write(fs_set_t *s, const char *title, const Region *lend = nullptr, int nlend = 0);

    // Restarts the board to start the set; see above.
    [[noreturn]] void restartToStart(int set);
    // The set the board restarted for, or -1 (call once, after initAll()).
    int takeRestartStart();
}

#endif
