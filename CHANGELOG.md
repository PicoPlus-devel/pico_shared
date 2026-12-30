# Release notes

## 30/12/2026

- **Graphical menu** (`menu_gfx.h`, `menu_browser.h`; RP2350 only). An application opts in with `set(FRENS_GFX_MENU 1)` before `add_subdirectory(pico_shared)` and supplies `splashPage()`; the README describes it. The rom browser shows the box art and details of the selected game, the info screen scrolls, and the settings, save states, recently played list, controller test, USB drive mode, date and time, messages and the progress screen of a write into flash are drawn as panels. The controller test draws a SNES pad, or a NES pad when one is detected, on which the buttons that are held light up. In a game they are see-through: the game is darkened in the framebuffer and the menu uses the high bits of each colour only, which takes no memory. Options added with `menuSetEmulatorOptions()` appear under the heading *Options* and are read and saved as before. *Theme* (`settings.lcd.menuTheme`, two bits that were reserved) replaces the two colour settings. CRCs that were calculated are kept in `/Metadata/<system>/romcrc.dat`. Cost: about 58 KB of flash with the splash picture (24 KB), 0.1 KB of static SRAM, and from `Frens::f_malloc()` 0.6 KB while a menu is open and 13 KB more while the browser is open. It switches on `FRENS_WAV_IN_PSRAM` and `VU_METER_STREAMING`, so a running game has more SRAM than with the text menu: 0.8 KB, or 2.7 KB on boards with a VU meter. RP2040 builds and applications that do not opt in come out byte-identical.
- **Rom browser: box art on or off** (`MOPT_BOX_ART`, *Box art in list*; graphical menu only). Off: the list has the full width and no rom is read for its checksum, except for the info screen. Kept in one of the spare bits of `settings.lcd`, so the settings file keeps its version.
- **Rom browser: a game is recognised in about half the time** (graphical menu only). The first time a game is selected, its whole rom is read for the checksum. This now takes most of a frame instead of a third, in larger pieces: about 0.85 seconds per MB on the Fruit Jam. While a WAV file plays it reads less (`Look::music`). No extra memory.
- **Game carousel: a compact list** (`MOPT_BOX_ART`, *Pictures in list*; graphical menu only). Off: only the names and versions, 17 on the screen; LEFT and RIGHT move ten games. Games that fit on the screen all at once stand still. An application offers it with `[MOPT_BOX_ART] = 1` in the visibility list for its game list. It takes no memory.
- **Button captions follow the controller in the carousel and the arcade pages too** (`carousel.h`, `arcade_ui.h`; graphical menu). The bottom line names the buttons as player 1's controller does, and changes when another controller is connected. `getSelectLabel()` gives the name of SELECT, beside `getButtonLabels()` for A and B; `ArcadeUi::settingsLine()` is the bottom line of a page. Both say that SELECT alone opens the settings: an application that uses them opens the settings menu when SELECT is pressed and let go alone outside a game.
- **Arcade pages: a loading screen and pictures of any size** (`arcade_ui.h`; graphical menu). `loading()` and `loadingBar()` show a game's title, version and a bar while it is read from the card; `toMenuCanvas()` turns a game's picture of its own size, upright ones included, into the 320x240 the settings menu is drawn over. A long version name in the carousel takes two lines.
- **Fix: wrong button names with Xbox One and Xbox 360 controllers.** The menus showed A for the button that chooses and B for the one that goes back, but on these controllers they are B and A.
- **Fix: short gaps in the PWM sound (RP2350).** One frame in about 344 takes twice as long (`hstx_paceFrame`); the sound buffer ran empty then, and the speaker of the PicoPocket faded out and in for 0.1 seconds. The buffer is kept fuller, with a repeated sample now and then. An application that keeps the level itself gets no repeated samples. After a pause the last bit of sound no longer keeps the output half on.
- **Fix: a gap of 15 ms in the sound every 5.7 seconds (HSTX and LCD builds).** `PaceFrames60fps()` runs at the PC Engine's 59.83 frames per second: one frame in about 344 lasts two pictures, and an application that sends 735 samples a frame has none for the second. New third argument `everyVsync`: one frame per picture, 60 Hz. The rom browser uses it (WAV files). With it, `Frens::soundFrameSamples()` says how many samples to send for a frame, so that the HDMI queue and the I2S ring neither run dry nor overflow. No difference without the argument.
- **Fix: a picture that is too large for the memory stopped the application** (text menu, screen saver). `Frens::fitsInMemory()` tells whether `f_malloc()`, which panics, has room. The screen saver takes another picture, and the info screen, which now reads the texts first, leaves the picture out.
- **Fix: a picture was left out on the info screen after a game, although there was enough memory** (RP2040 with PicoDVI). The line that core 1 draws was taken by the first game and stayed in the middle of the free memory. `initDVandAudio()` now takes it at the start.
- **Fix: texts over each other on the info screen of a game without a picture** (text menu). The description now always starts below the other texts.
- **Fix: `flashrom()` wrote past the end of the flash** with a rom that only just fits, as it always wrote whole blocks. An application for boards with more flash than the board header says also needs `PICO_FLASH_SIZE_BYTES=16777216` in its `target_compile_definitions()`; without it the SDK stops the copy at the size in the header.
- **Fix: SD card not found after a reset** (`tf_card.c`). When the board is reset in the middle of a read, the card is still sending that data and misses the first command. `disk_initialize()` now ends the read and tries again, up to five times.
- **Fix: the screen saver never chose a picture from folder F** of the metadata pack, about one in sixteen.
- **RP2040 with PicoDVI: the text menu is drawn by core 1.** The display no longer flashes red while the menu reads or writes the SD card, for example when the settings are saved or the screen saver loads a picture. An emulator that streams its own picture (`Frens::setLineStreamFill`) can leave it running when it opens the settings.
- **Fix: unreadable characters in the game list** when the last selected game was no longer in it, for example after games were removed from the card. The first game is now selected.
- **Fix: less stack below the file list and the settings menu.** With a file of its own to write (`MenuEmulatorOption::set`), core 0 could use more than its 4 KB and overwrite the stack of core 1: the picture stood still. The tables of the settings menu, the folder names of the list and the block that the SD driver sends on PIO SPI boards (512 bytes) are no longer on the stack. A `FIL` (592 bytes) in an emulator belongs on the heap too.
- **Border setting: *Off*** (`FrensSettings::NOBORDER`), as the last choice for the Game Boy and the Neo Geo Pocket. `Frens::clearOverLay()` makes the framebuffer black; an emulator that shows the setting calls it in place of `loadOverLay()`.
- **Settings are saved when they are closed** (graphical menu only). SAVE and CANCEL are gone: B, *Quit game*, *Reboot* and the screensaver save what was changed, once and only when something was. The row at the bottom has *UNDO*, back to how the settings were opened, and *DEFAULT*. When a change restarts the board (Overclock, YM2413 FM, Disable PSRAM) or the game, the menu asks first, and B there takes back only the changes that restart. Which rows of the application restart the game is the third argument of `menuSetEmulatorOptions()`; without it, all of them with `FRENS_DIP_SWITCHES=1` and none otherwise. The text menu keeps SAVE, CANCEL and DEFAULT.
- **LCD: the framebuffer beside a magnified picture is shown** (`hstx_setZoom()` on HW_CONFIG 19 and 20), as on HDMI, where it was black. It is sent when the zoom is set and by `lcd_video_around_changed()`, which `Frens::loadOverLay()` calls, not with every frame. Set the zoom before loading a bezel.
- **A bezel for the narrow space beside a magnified picture** (`hstx_setZoom()`, on HDMI with HSTX and on the LCD of HW_CONFIG 19 and 20 with an RP2350; `drivers/pico_hdmi/side_bezel.h`). `Frens::loadOverLay()` leaves out the logos of a bezel file that would be cut off and draws a thin edge around the picture. Its new third argument is a bezel that is shown in place of the built-in one; `tools/mksidebezel.py` makes it from a PNG. `hstx_zoomArea()` tells where the magnified picture is. Load the bezel again when the zoom changes.
- **Fix: the controller test did not know buttons on GPIO pins** (`FRENS_GPIO_GAMEPAD`, HW_CONFIG 20). It showed nothing and could not be left. They are now shown as *Board*, in the text menu too.
- **PWM audio with one speaker: `pwm_audio_push_level()`** plays a short sound from silence, without current through the speaker before and after it. The button clicks use it, so that the menu does not hum in between.
- **QR code to the metadata pack** (graphical menu only). Without a pack on the card the box art window shows the link the application gives in `splashPage()` (`page.metadata`), made with `tools/mkqr.py`. After USB drive mode the rom browser checks again whether there is a pack.
- **Settings menu: System info** (graphical menu only). The version, the board, a QR code of the repository, and the size and the free space of the SD card, the flash memory, SRAM and PSRAM. For SRAM that is what `malloc()` can still give at that moment.
- **Settings menu: Reboot** (`MOPT_REBOOT`, `Frens::reboot()`). A clean restart, on every board and in the text menu too; in a game it has to be chosen twice. Shown without an entry in the application's visibility list, except beside *Return to boot loader*, which does the same; -1 hides it.
- **Settings menu: the application's own group is called *Emulator specific*** and now also holds *YM2413 FM*.
- **Moving picture on the splash screen** (`page.clip`, `MenuGfx::drawClip()`). A few seconds of pictures, repeated while the splash screen is shown, for example a game on the monitor in the picture. `tools/mkpicture8.py --clip` makes them from a folder of frames. Only the changes from one picture to the next are kept, 20 to 70 KB of flash, and they are drawn straight into the framebuffer: no SRAM and no PSRAM.
- **Splash animation** (`MenuGfx::drawSplash()`). While the tune plays, a dot draws the line under the title and explodes as a firework on the last chord. After that the title changes color. It is calculated from the time, so it needs no memory. It is shown with the tune turned off too. The rom browser then opens as a growing circle from the firework (`MenuBrowser::reveal()`), drawn over the splash screen without a second buffer; a button completes it at once.
- **Splash tune** (`introtune.h`). An original 5 second tune, generated from note lists, played once with the graphical splash screen. On HDMI and DVI it starts 4 seconds after the video, when a monitor shows the picture. Until then silence is sent as normal audio samples, because the silence packets of the HSTX driver carry no channel status and a strict TV may mute those. TinyUSB's wait while it detects a controller (`tusb_time_delay_ms_api()`) keeps feeding the tune, which otherwise dropped out on an LCD.
- **`FRENS_WAV_IN_PSRAM` takes no memory while no WAV plays.** The state of the WAV player and the path of the file (0.9 KB) were allocated at start-up and kept; now they exist from the start of a WAV until it stops. This makes the switch useful on boards without PSRAM as well.
- **1.5 KB more SRAM in applications with a rom browser and the sound recorder** (RP2350). The WAV player printed two values with decimals on the serial console, which added the double precision routines the SDK keeps in SRAM (0.9 KB); it now prints whole numbers. The sound recorder takes its file handle (0.6 KB) only while it writes the recording.
- **PC tools for the graphical menu** (`tools/menusim`, `tools/mkpicture8.py`, `tools/mkqr.py`): draw its screens as pictures, test the rom browser on a folder of games, convert a picture for the splash screen and make the QR code of a link.
- **Settings menu: only A acts on *Quit game*, *Reset game* and *Save/Load State*.** LEFT and RIGHT did the same as A, so a slip could end the game. Applies to the text menu and the RP2040 too.
- **Fix: text beside the box art did not line up with the text below it** on the game info screen, when the width of the picture is not a multiple of 8 pixels. With a picture taller than 128 pixels the line "SELECT: Full description" was cut into two halves that did not match.
- **Game info screen:** a description that is too long for the screen now ends at a whole word followed by "...", instead of in the middle of a sentence. SELECT still shows all of it. A game without a release date no longer shows leftover characters there.
- **Fix: the message for a rom that does not fit in flash showed wrong numbers**, such as "ROM too large: 0 > 4194304". It now shows the size of the rom and the maximum in KB.
- **New system: Neo Geo Pocket** (`FrensSettings::NGP`, for pico-ngpPlus). Its *Border Mode* has two values: *Game-Specific* and *Neo Geo Pocket Console*.
- **Fix: the PicoPocket's speaker popped when sound started and stopped** (`pwm_audio.c`, HW_CONFIG 20): when a game started, and when its settings menu opened or closed. With nothing to play the speaker gets no current, and sound plays around half of it, so the output jumped between the two. It now moves between them along a smooth curve of about 0.1 s. The stereo PWM jack of the Olimex RP2040-PICO-PC is unchanged.
- **Real-time clock** (`rtc.h`, `drivers/ds3231`; Adafruit DS3231 Precision RTC FeatherWing). A board turns it on with `ENABLE_RTC` in `BoardConfigs.cmake`, which also names the I2C bus and pins; so far only the Adafruit Fruit Jam (HW_CONFIG 8), on its shared I2C bus. The clock is detected at start-up, so a board without it is unchanged. When it is found and set, `time()` returns the date and time, the settings menu of the rom browser has a **Date & time** entry to set it, the rom browser shows it in the bottom left corner, and files written to the SD card get the current date and time. `-DENABLE_RTC=0` leaves it out. Used by pico-snesPlus for the cartridge clocks of Far East of Eden Zero and Dai Kaijuu Monogatari II.
- **Flash store for boards without PSRAM** (`flashstore.h`, RP2350 with HSTX). An application whose game data is built in PSRAM can copy it into the flash after the program instead. The first time a game starts, its data is built from the ROM files a piece at a time and written into flash with the progress screen, and the board restarts into the game; later starts run it from flash. The flash holds one game at a time. The copy needs no memory of its own: it borrows the framebuffer rows the progress screen does not use, and any idle memory the application lends. `flashstore_core.c` is plain C, so the host test harnesses can check a copy against the data built for PSRAM (`flashstore_host.h`). An application adds `flashstore.cpp` and `flashstore_core.c` to its own sources: pico_shared's CMakeLists.txt does not build them, so other emulators are unchanged. Used by pico-system16, pico-contra, pico-rastan, pico-bublbobl, pico-ddragon, pico-toaplan, pico-robocop, pico-tmnt and pico-robocop2.
- **Magnified picture on HSTX** (`hstx_setZoom`, `drivers/pico_hdmi/hstx_zoom.h`; an application opts in with `HSTX_ZOOM=1` in its CMake). The scan-out shows a window of the 320 x 240 framebuffer at 3x3, or every 3 pixels on 10, centred over the rest of the framebuffer, which stays visible around it: a 160 x 144 picture becomes 480 x 432 or 534 x 480. With `HSTX_ZOOM_WITH_5_2=1` as well, every 2 pixels on 5: a 256 x 192 picture on the whole screen; with `HSTX_ZOOM_WITH_15_7=1`, every 7 pixels on 15: a 256 x 224 picture in the full height, 548 x 480. The emulator keeps drawing into the framebuffer as before and no buffer is added. While the zoom is on the video output calls a callback of its own, so the usual scanline callback stays as it was. That callback runs from SRAM: about 0.55 KB in an application that opts in (0.95 KB with the 5/2 and 15/7 modes); applications without `HSTX_ZOOM` compile none of it. Scanlines stay as in the normal layout: every other line across the whole screen. Other applications and PicoDVI builds are unchanged. Used by pico-peanutGB and pico-smsplus.
- **Settings menu: SAVE\* for the emulator's own settings.** Changing a row added with `menuSetEmulatorOptions()` now marks SAVE with an asterisk, as the shared settings do.
- **Game carousel for applications with several games** (`carousel.h`, RP2350 only). A vertical list of up to 511 games on the card: a 128 x 96 picture of each (its title screen; 72 x 96 for an upright game) with the title and version to the right of it, the selected game in colour in the middle of the screen and the others in grey. UP/DOWN moves one game, LEFT/RIGHT three, A or START plays; with three games or more, a direction held for 1.5 seconds scrolls on fast (a game every 4 frames, or three) until it is let go, with no added memory, and the selected game starts by itself after a timeout, unless the application sets the timeout to 0. In pico-bootLoader's attract mode `carouselAttract()` runs the list on to the game picked, which blinks and then starts; any button stops it. It draws straight into the 320 x 240 canvas at the start of a frame, ahead of the scan-out, with no buffers and 12 bytes of state; the pictures are in flash, made by `tools/mkcarousel.py` from frames of the games. An application adds `carousel.cpp` to its own sources: pico_shared's CMakeLists.txt does not build it, so other emulators and RP2040 builds are unchanged. Used by the multi-game arcade ports.
- **Attract mode for pico-bootLoader** (bootloader builds only; RP2350). When the loader starts an application for its attract mode, the rom browser is skipped and a random game from the emulator's default folder under `/roms` starts. The first button press hands the game to the player; without one, the application returns to the loader after the game time and the loader starts the next one. An application takes part by adding `FRENS_ATTRACT_DIRS("/roms/<folder>");` to its main.cpp, or `FRENS_ATTRACT_DIRS_PSRAM(...)` when it cannot run without PSRAM (see `attract.h`). Games come in rounds: every game is started once before any comes again; the current round is listed in `/attract/attract_<EMU>.txt` (the `/attract` folder is made on the SD card when the first game is picked). Games named in `/emu/attract/<EMU>.txt` (popular games, from the loader's SD-card archive) form a pile with its own round (`/attract/attract_<EMU>_popular.txt`) and come up about four times as often; `/attract/attract_<EMU>_last.txt` keeps the game shown last, so it never comes twice in a row. Games are looked for in the default folder and three levels of folders below it, leaving out folders with BIOS, Tool(s), Test(s) or Music as a word of their name. Disc images are left out unless the application allows them with `Frens::attractAllowExtensions(".cue .chd")` (pico-pcePlus does when a CD BIOS is present). Games started this way are not added to the recently played list. RP2040 and standalone builds are unchanged.
- **Progress screen while a rom is written to flash** (HSTX boards without PSRAM). `flashrom()` now starts the video when it has something to write and shows the title, the file name and a progress bar instead of a blank screen. After a successful write the screen stays up until 4.5 s after the video started, so the monitor has time to show it. `Frens::flashProgressBegin/Update/End` do the same for other writers, such as the flash caches of picoGalagino and pico-1943. `progress_bar_draw_text()` is new, and `PROGRESS_BAR_IN_SRAM` now defaults to 0: only a caller that draws while XIP is off needs 1 (pico-bootLoader sets it). RP2040 and PicoDVI builds are unchanged.
- **New board: Fruit Jam with the Touch Deck 2.8" LCD** (HW_CONFIG 19; Adafruit Fruit Jam Touch Deck, Rev A and Rev B). The Deck's 320 x 240 ILI9341 SPI LCD takes the place of HDMI; everything else is as on HW_CONFIG 8 (DAC, PIO USB on the two USB-A ports, Wii pad, RTC). The touch screen and the Deck's buttons are not used. Applications keep drawing into the HSTX framebuffer: `drivers/ili9341` sends it to the panel from core 1 at 60 Hz, and `drivers/pico_lcd` provides the `hstx.h` calls on top of it, so most applications need no change. A picture larger than the screen is scaled down with blending, so thin lines stay visible, and `hstx_setZoom()` works as on HDMI. On the LCD the settings menu hides the options that only apply to HDMI and offers, in applications with 8:7 modes, the Screen Mode views Original, 8:7 and Full width (SELECT+UP/DOWN in a game cycles them); applications that set `MOPT_TEAR_FREE` visible also get **Tear-free Display** (`display_sync.h`; these calls do nothing on other boards). The settings file keeps its HDMI values, so the SD card stays right for an HDMI board. The serial console runs over the board's own USB port, because the Rev B Deck uses the UART's TX pin. bld.sh: `-c 19` implies `-2` and PIO USB; the UF2 is named `AdafruitFruitJamTouchDeck`.
- **Fix: a USB controller could stay silent after a failed transfer** (`hid_app.cpp`) until it was plugged in again. It now goes on with the next report. On HW_CONFIG 19 the controller also no longer stops while the computer copies files in USB drive mode.
- **Fix: the Touch Deck's screen could turn white and stay white** (HW_CONFIG 19) at power-on with a DualShock 4 plugged in: the controller briefly draws so much current that the LCD resets while the board runs on. The LCD is now checked regularly and set up again within half a second, and the serial console reports it.
- **Display layer** (`frens_display.h`, `frens_pixel.h`, `frens_video.h`). One compile-time interface over the three video back-ends, HDMI (HSTX), the Touch Deck LCD and PicoDVI: `Frens::Video` for the framebuffer, line-by-line drawing, the frame count and audio, and `frens_pixel.h` for the pixel format of the build (`FRENS_RGB()`, `FRENS_ASSET_EXT`). It is all inline: HDMI and LCD builds come out byte-identical, PicoDVI builds slightly smaller. pico_shared's own menu and carousel use it; applications that do not are unchanged. The README describes it.
- **New board: PicoPocket and PicoPocket Royale handhelds** (HW_CONFIG 20, by Gavin Knight). A Pico 2 with a 320 x 240 ST7789 SPI LCD, eight buttons on GPIO pins, a mono speaker on PWM (at 75 % volume) and a microSD card; no PSRAM. The LCD uses the Touch Deck's drivers. The settings menu has **Invert Colors**, stored once for the handheld in `/lcd.txt` and shared with pico-bootLoader: on for the PicoPocket's panel, off for the Royale's. bld.sh: `-c 20` implies `-2`; the UF2 is named `PicoPocket`. Other boards are unchanged.
- **Volume for the DAC and for PWM audio.** The settings menu's *Fruit Jam Volume Control* is now **Volume** and also sets the PWM audio output (the PicoPocket's speaker, the Olimex RP2040-PICO-PC's audio jack), on the same scale as the TLV320 DAC: -63 (silent) to +23 dB, where 16 is the PWM level of before. `Frens::setVolume()` sets both; `initAll()` applies the saved level at start-up, and leaving the menu without SAVE restores it. `FRENS_VOLUME_CONTROL` is 1 on boards where the setting has an output (TLV320, or PWM with HSTX/LCD video). Renamed: `MOPT_VOLUME_CONTROL` and `settings.volumeLevel` (the same byte in the settings file, so a saved level is kept). Applications show the row with `[MOPT_VOLUME_CONTROL] = FRENS_VOLUME_CONTROL` and call `Frens::setVolume(settings.volumeLevel)` instead of `EXT_AUDIO_SETVOLUME`.
- **Volume tune** (`volumetune.h`). While *Volume* is selected in the settings menu, a short original 8-bit tune loops on the output the setting controls, so the level can be heard. It is built into the program (generated from note lists with integer code, about 2 KB, also on the RP2040) and replaces the WAV file from the SD card that played before. A WAV played from the rom browser now also reaches the PWM output on LCD boards.
- **The SRAM heap is claimed on every board** (`claimHeap()`, called by `initAll()`), with PSRAM too. Before, only boards without PSRAM did this, and an SRAM buffer an emulator allocated itself could fail with "Out of memory" while enough SRAM was free. pico-galagino and pico-genesisPlus no longer need their own copy.
- `BoardConfigs.cmake`: the HW_CONFIG 20 settings are CACHE variables, as for the other boards, so they can be overridden on the command line.

## 17/11/2026

- **Pico SDK 2.3 support for bootloader builds** (`BootPartition.cmake`, `bld.sh -b`). SDK 2.3 builds its linker script from include files, so the app partition is now set by overriding only `pico_flash_region.ld`, and no second `--platform` is passed to picotool. Builds with SDK 2.2.0 and older are unchanged.
- **New SDK folder and RISC-V:** `bld.sh -r` and `buildAll.sh` expect the toolchain in `$PICO_SDK_PATH/toolchain/RISCV_RPI_2_0_0_2`. A freshly installed SDK does not have it; install or link it there again (`bld.sh -h` shows how).

## 12/11/2026

- **New board: PCB for the Waveshare RP2350-PiZero** (HW_CONFIG 18, by szuping). HSTX video on the PCB's HDMI port (GPIO12-19; the PiZero's own HDMI port is not used), PCM5102 I2S audio, two NES/SNES ports on GPIO2-7, a Zapper on GPIO26/27, PIO USB, and a socket for an ESP32 running BlueRetro. bld.sh accepts -c 18 and implies RP2350 and PIO USB. The PCB design is not yet available.

## 8/11/2026

- **Fix: random DVI signal losses on HSTX boards** in DVI mode. Some emulators were affected more than others.
- **Fix: flickering lines in DVI mode** on HSTX boards: now and then a single line was shown shifted to the right for one frame.

## 7/11/2026

- **NES/SNES pads on the GPIO ports**: every board now uses the Murmulator PIO program (pico-infonesPlus #167, by javavi), with the console's read timing.
- **Fix: SNES Mouse** kept reporting motion after it had stopped.
- **New board: Pico Computer 3** (HW_CONFIG 17, by javavi). RP2350B with HSTX video, I2S audio, 8 MB PSRAM, two NES ports and a Zapper on the I/O header. The serial console is UART1 on GPIO8/9.

## 2/11/2026

- **Disable PSRAM**, a settings menu entry for testing the no-PSRAM path on a board that has PSRAM. It is stored in FlashParams, and saving a change reboots the board. Hidden unless an emulator opts in (`MOPT_DISABLE_PSRAM`: 1 in the rom browser, 2 in-game as well). Used by picoSalamander.

## 11/10/2026

- **Framebuffers taller than 240 rows on HSTX** (`hstx_setFrameSize()`). The rows are scaled to the 480 lines of the display, and a line that falls between two rows shows a mix of both, so the upright picture of a vertical arcade game (256 or 288 rows) needs no rows left out. Opt-in with `HSTX_CUSTOM_FRAME_SIZE=1` in the app's CMake; apps that do not set it are unchanged. Used by picoGalagino, picoMoonCresta and picoPhoenix.

## 9/10/2026

- **One emulator type for all arcade games** (`ARCADE`). It replaces `OUTRUN`, `PHOENIX` and `MOONCRESTA`, so a new arcade game no longer needs a change here. The arcade games share one settings file, `/settings_ARC.dat`, and one `currentDir`, `/roms/arcade`; each game reads its ROM set from its own folder. Settings saved in `/settings_ORUN.dat`, `/settings_PHNX.dat` or `/settings_MCRS.dat` are no longer read.
- **`Frens::setPreVideoInitTask()`**: a task `initAll()` runs once the SD card is mounted and the settings are loaded, before the display, audio and USB start. picoGalagino copies its ROM sets to flash there on boards without PSRAM.

## 6/10/2026

- **Moon Cresta** added as an emulator type (`MOONCRESTA`, settings file `/settings_MCRS.dat`).
- **Phoenix** added as an emulator type (`PHOENIX`, settings file `/settings_PHNX.dat`).
- **Tate mode setting** (vertical arcade games only): Off, Bottom left or Bottom right. Off turns the picture upright for a normal screen; the other two show it unrotated for a monitor turned on its side, named after where the monitor's bottom edge ends up. Listed under Scanline Type, shown only when an emulator sets `MOPT_TATE_MODE` visible. New `tateMode` flag taken from the spare bits, so saved settings stay valid and read as Off.
- **Button Layout setting** (NES only): NES or SNES. With SNES, a pad with four face buttons plays NES B and A on its left and bottom button (SNES Y and B), in game only; the menu is unchanged. New `snesButtonLayout` flag taken from the spare bits, so saved settings stay valid and read as NES. New `GamePadState::snesFaceButtons`, set by the drivers of the pads with a diamond of four (DS4, DualSense, PS Classic, XInput, Manta SNES).
- **Fix: SNES controller on the GPIO port**: after a restart, and after every switch between menu and game, the first press of B acted as A until A, X, L or R had been pressed. The port is now read with 18 clocks; an official SNES pad holds the line low after its 16 buttons, so it is recognised while idle. An empty port and the SNES->NES adapter cable are unchanged.

## 1/10/2026

- **Controller Test exits on SELECT+UP** (held 2 s) instead of SELECT+START, which some 8BitDo wireless pads claim for themselves (pico-infonesPlus #255).

## 30/9/2026

- **Genesis pad setting** (Genesis only): Auto, 3 button or 6 button. New `genesisPad` flag taken from the spare bits, so saved settings stay valid and read as Auto.
- **Fix: AliExpress SNES USB controller** (081f:e401): B did nothing until Y had been pressed once. The first press of B or Y now switches the pad to SNES mode.
- **Genesis Mini 2 controller**: X, Y and Z are reported (`Button::X/Y/Z`). The bit positions still need checking on the controller.
- **USB keyboard**: E reports `Button::Z`.

## 23/9/2026

- **Overscan in menu setting**: for TVs that cut off the screen edges, the menu can leave the top and bottom rows, and optionally the first and last columns, blank. Previewed live in the settings menu.
- **Settings menu shows more options at once**: the color palette only appears while a menu color option is selected, freeing room for 19 option rows instead of 12.
- **NES: Sprite Limit (8 per line) setting**: switch the limit off for less sprite flicker. On by default.
- **Fix: out-of-memory on boards without PSRAM** when starting a large game (e.g. MMC5) that was already in flash.
- **Cyrillic font** data added.
- **TI-99/4A support**: cassette and disk selection from the menu, a text entry prompt for naming tapes, a Serial keyboard setting, and multi-file cartridges shown as a single menu entry.
- **Outrun** added as an emulator type.
- **USB drive mode**: a new settings entry that makes the SD card visible on a PC over USB, so games can be copied without removing the card. Available from the ROM browser only. On boards without a framebuffer (RP2040) the screen goes black while in this mode.
- **Recently played list**: the last 20 games, opened with X in the ROM browser or from the settings menu.
- **Faster start on boards without PSRAM**: a game that is already in flash is no longer flashed again.
- **Fix: RP2040 clone boards crashing** when overclocking, caused by their slower flash chips.
- **Fix: DVI monitors showing no picture** since v0.43. DVI mode outputs real DVI again.
- **Fix: overclock setting not being kept** on pico_snesPlus after a reboot.
- **Fix: occasional PSRAM initialization issue** on RP2350 boards.
- **Fix: settings menu result getting lost**, e.g. starting a game from the recently played list did nothing.
- **Genesis pads**: C opens the recently played list.
- Minimum core voltage for stored overclock settings raised from 1.20V to 1.30V.
- Scanline setting is reset to its default with the other settings.
- README: corrected the D3/D4 GPIO pins of the second NES controller port.

## 12/8/2026

- **Fix: Controller Test named the buttons of a GPIO pad wrong whenever the port is talking to a NES pad instead of a SNES pad.** The screen labelled the 12-bit word in SNES serial order unconditionally, but a NES pad shifts out the same first 8 bits with different meanings: bit0 is A, not B, and bit1 is B, not Y. This surfaced with a **SNES->NES adapter cable that has conversion logic built in**: it presents the pad to the port as an 8-button NES pad, reporting A and X on bit0, B and Y on bit1 (X/Y acting as turbo duplicates), and no L/R at all — so the screen showed A and X as "B", and B and Y as "Y". The pad type is now tracked per port in the new `nespad_padtype[]`: NES when the trailing ID nibble reads all-ones, SNES as soon as A/X/L/R appears on the wire. A NES pad gets NES names and its A/X/L/R cells are blanked; a SNES pad gets SNES names. An unproven port (an 8-bit device that idles the data line high is indistinguishable from an idle SNES pad) is named as a NES pad but keeps A/X/L/R on screen, so pressing one of them switches to SNES names.
- **Controller Test now shows the detected pad type and, for the GPIO ports, the raw word the pad shifted out** (`Sent by pad: 0002 hex`), taken before any NES/SNES masking. This tells a button that never reaches the Pico apart from one that is decoded wrong — which is what identified the adapter cable above as an active converter rather than a passive rewire. New `nespad_raw_ext[]` in the driver carries it.
- **Fix: menu buttons on a SNES pad wired to a GPIO port.** The menu OR-ed in only the 8-bit `nespad_states[]`, which holds a SNES pad's *first eight* serial bits — B and Y sit where a NES pad has A and B. So "choose" landed on B, "back" on Y, and A did nothing at all, while X could not open the recently played list the way it does on USB and Wii Classic pads. The four face buttons of a SNES pad are now named rather than taken positionally: **A chooses, B goes back**, X opens the recently played list, and Y is unused, exactly as on the other pad types. NES pads are untouched (their word is already in menu order), and so is an 8-bit SNES->NES adapter cable, which reports NES buttons in NES order. Emulators are free to name the same four buttons in their own game path; pico-infonesPlus does so as of the same release, so choosing a ROM and playing it use the same two buttons.
- **The 16-clock read is now confirmed against genuine SNES hardware**: a SNES controller port wired straight to the NES port GPIOs delivers all 12 buttons, L and R included. Adapter *cables* are the thing to watch out for — several contain a converter, sometimes moulded into the plug, and then only 8 buttons can ever arrive.

## 12/7/2026

- **Fix: TLV320 DAC init failure with an SNES-classic-mini pad attached at power-on** (shared I2C bus). The SNES-classic pad's firmware cannot cleanly ignore traffic addressed to other devices: uninitialized it wedges the bus outright (`res=-2` timeouts), and even initialized it sporadically drives SDA during the DAC's back-to-back register accesses, aborting individual transfers (`res=-1`). Fixes: (1) boards with the TLV320 and delayed Wii-pad start now recover the bus and pre-initialize an attached pad (while holding the DAC in reset) before DAC init — as a bonus the pad works from the first menu frame; (2) every TLV320 register access now gets a 150 µs settle gap for the pad to re-arm plus up to 5 retries on transient aborts. New generic `i2c_bus_clear()` helper (`drivers/i2c_bus_recovery`) performs the standard SCL-pulse bus-clear and is run before every `tlv320_init()` attempt. TLV320 I2C failure logs now include the attempt count, decoded error cause and live SDA/SCL line levels.

## 7/7/2026

- **NES controller PIO driver now clocks 16 bits**, adding full SNES controller support on the same port: A, X, L and R are exposed through the new `nespad_states_ext[]` (SNES serial order, bit0=B … bit11=R). NES pads are auto-detected (clocks 9-16 read low on the wire) and keep populating `nespad_states[]` exactly as before, so existing emulators are unaffected.
- **Wii Classic controller**: L and R shoulder buttons are now decoded (bits 10/11 of `wiipad_read()`); ZL/ZR act as L/R as well, covering both the Classic Controller (Pro) and the NES/SNES-Classic-mini pads.
- **MantaPad (081f:e401)**: new compile-time `MANTAPAD_DEFAULT_MODE` (default 1 = NES behavior with Y-press to switch to SNES mode, unchanged). SNES emulators can define it as 2 to get full SNES mode at connect.
- **DualShock 4 / DualSense**: L2/R2 triggers now act as L/R.
- **PlayStation Classic controller**: Square button now mapped.
- **Retro-bit Mega Drive Arcade pad**: X, Y, Z, L and R buttons now mapped.
- **USB keyboard**: added V (Y button), Q (L) and W (R).

## 14/5/2026

- **8:7 aspect ratio scaling** added as a new screen mode option, giving a more authentic CRT pixel shape alongside the existing 1:1 mode.
- **Configurable scanline type** (HSTX boards): choose between *Simple* (darken odd lines) and *LCD* (darken every other output column) in the settings menu.
- **FDS auto-insert disk setting**: new *Auto Insert Disk A* option (default On). When set to Off, the disk starts ejected so the player can press A to insert it manually, showing the BIOS animation.
- **Software version** now displayed on the splash screen.
- **Settings menu improvements**:
  - Refactored layout with dedicated SAVE / CANCEL / DEFAULT action row.
  - FDS menu labels cleaned up for consistency and clarity.
  - Fixed save label formatting.
  - Fixed settings showing unsaved changes due to struct padding bytes (now uses `memcpy` for comparison-safe copies).
  - Settings are now correctly persisted on game reset.
  - Settings version bumped to 111.
- **Memory / stability fixes**:
  - Fixed double memory allocation for the HSTX DI ring buffer in `hstx_di_queue_init`.
  - Fixed use-after-free bug in the settings menu.
  - Enhanced memory allocation logging to include function context.
- **Other**:
  - Splash screen text colors updated to use default foreground and background colors.
  - Refactored `menuPumpBlankFrames` for RP2040 to feed black scanlines for display sync without requiring screenBuffer allocation.

## 2/5/2026

- **Emulator Specific**:
  - NES: Added support for FDS disk switching in settings menu.

- **Menu navigation fixes**:
  - Fixed menu selection refresh when navigating folders and files.
  - Improved handling of `selectedRomOrFolder` state during menu navigation changes.

- **Settings initialization fix**:
  - Fixed premature settings loading in `initSettings()` before SD driver is ready. Settings are now loaded only after the SD card is initialized.

## 25/4/2025

- **New `pico_hdmi` HSTX driver** by [fliperama86](https://github.com/fliperama86/pico_hdmi) replaces the in-tree HSTX driver used previously.
  - Several RP2350 board configurations switched from the PicoDVI driver to HSTX: HW_CONFIG 2 (Breadboard / PCB Pico/Pico 2) and HW_CONFIG 5 (Adafruit Metro RP2350). Adafruit Fruit Jam and Murmulator M2 also use the new driver.
  - `pico_hdmi` is embedded as a Git submodule; include path fixed in `CMakeLists.txt`.
  - `HSTX` definition now guarded by `PICO_RP2350` to keep RP2040 builds clean.

- **HDMI audio over HSTX**.
  - HSTX output now embeds audio in the HDMI stream (previously HSTX was video-only on this codebase).
  - Pre-encoded silence packets are emitted when no game audio is playing, keeping the audio clock alive.
  - Sample-rate setup moved into `hstx.c`; `hstx_init()` gained a `dviOnly` parameter so the same driver can be configured for full HDMI or DVI-only signaling.
  - WAV player audio path refactored to handle both DVI (no embedded audio) and HSTX (embedded audio) configurations.
  - `di_ring_buffer` offloaded to PSRAM where available to free SRAM.

- **DVI / HDMI display-mode setting** added to the settings menu (`SETTINGS_VERSION` bumped to 107).
  - On boards that support both, users can pick full HDMI (with embedded audio) or DVI-only (video only). Some monitors prefer the DVI signaling.
  - `SELECT + A` shortcut switches to DVI-only at runtime for quick troubleshooting.
  - New `ENABLEDVI` build flag (in `FrensHelpers.h` / `BoardConfigs.cmake`) controls whether the toggle is exposed per hardware configuration.
  - Display-mode initialisation fixed when external audio is enabled at boot.

- **HSTX picture-loss watchdog** (`video_output.c`).
  - Two cooperating watchdogs detect a wedged DMA chain: a stuck-frame check (no new frame for ~500 ms) and an over-rate check (>75 fps measured in a 1 Hz sliding window — observed ~158 Hz drift in DVI mode).
  - Recovery calls `hstx_resync()` to rebuild the DMA chain in place — no reboot needed.
  - A soft HSTX CSR-toggle recovery was tested and removed; only a full resync reliably clears the wedge.
  - Manual resync is also triggered when the settings menu is opened.
  - Extensive diagnostics available behind `HSTX_DEBUG`: frame/IRQ rates, `clk_sys`/`clk_hstx` values, HSTX CSR, ping/pong DMA control words, PLL state, and frequency-counter readings.
  - DMA resync now correctly clears and restores the channel enable bits during abort.

- **Frame pacing / VSync rework**.
  - New `hstx_paceFrame()` implements slack-aware frame pacing for steady 60 fps output.
  - `hstx_waitForVSync()` switched from polling to a frame-counter–driven wait.
  - Menu code refactored to use VSync-based pacing for smoother scrolling; pacing state is reset on menu exit so the emulator returns to normal timing.

- **Headphone jack detection** (Adafruit Fruit Jam):
  - New `Frens::pollHeadPhoneJack()` returns a connection-status enum.
  - Polling is gated by `EXT_AUDIO_IS_ENABLED` so it only runs on boards that actually have a jack.
  - Removed the Fruit Jam internal-speaker mute setting and the Button 1 mute shortcut — superseded by automatic detection.

- **Settings / in-game menu additions**:
  - **Reset game** option in the settings menu, restarts the running game without a reboot.
  - **BOOTSEL mode** option in the settings menu, for flashing firmware without unplugging the device.
  - HDMI/DVI label rendering logic refactored to reflect the active display mode.

- **Other**:
  - Directory and file sorting in the menu switched from `std::sort` to `std::stable_sort` for predictable ordering of equal keys.
  - UART output enabled in `BoardConfigs.cmake` for the RP2040/RP2350-Zero PCB builds.
  - Added a clarifying comment for `FLASHPARAM_MAX_FREQ_KHZ` referencing the conditions under which higher flash frequencies can produce screen artifacts.
  - Fixed a typo in the Adafruit Metro RP2350 board configuration.

## 16/10/2025

- Added support for [Retro-Bit Genesis/Megadrive 8 button Arcade Pad with USB](https://www.retro-bit.com/controllers/genesis/#usb).
- Added possibility to load overlays
- Settings:
  - Version number added. When the version in settings.dat does not match, settings will be reset to defaults.
  - Border/Bezel settings are now saved.

## 20/9/2025

- Waveshare RP2350-USBA support
- Spotpear HDMI support
- Several fixes and improvements needed for smsPlus and GenesisPlus

## 12/9/2025

- Improved I2S audio quality.
- RP2040 only: Release I2S audio resources when entering the menu to free up memory. This fixes out-of memory panics.

## 3/9/2025

- Adafruit Fruit Jam:
  - NeoPixel leds act as a VU meter. Can be toggled on or of via Button2 on the Fruit Jam, or SELECT + RIGHT on the controller.

- Screensaver
  - Block screensaver, which is shown when no metadata is available, is replaced by static floating image.

## 26/8/2025


- Added support for [Adafruit Fruit Jam](https://www.adafruit.com/product/6200):  
  - Uses HSTX for video output.  
  - Audio is not supported over HSTX — connect speakers via the **audio jack** or the **4–8 Ω speaker connector**.  
  - Audio is simultaneousy played through speaker and jack. Speaker audio can be muted with **Button 1**.  
  - Controller options:  
    - **USB gamepad** on USB 1.  
    - **Wii Classic controller** via [Adafruit Wii Nunchuck Adapter](https://www.adafruit.com/product/4836) on the STEMMA QT port.  
  - Two-player mode:  
    - Player 1: USB gamepad (USB 1).  
    - Player 2: Wii Classic controller.  
    - Dual USB (USB 1 + USB 2) multiplayer is **not yet supported**.  
  - Scanlines can be toggled with **SELECT + UP**.  

- Added support for [Waveshare RP2350-PiZero](https://www.waveshare.com/rp2350-pizero.htm):  
  - Gamepad must be connected via the **PIO USB port**.  
  - The built-in USB port is now dedicated to **power and firmware flashing**, removing the need for a USB-Y cable.  
  - Optional: when you solder the optional PSRAM chip on the board, the emulator will make use of it. Roms will be loaded much faster using PSRAM.

- **RP2350 Only** Framebuffer implemented in SRAM. This eliminates the red flicker during slow operations, such as SD card I/O.

- **Cover art and metadata support**:  
  - Download pack [here](https://github.com/fhoedemakers/pico-infonesPlus/releases/latest/download/PicoNesMetadata.zip).  
  - Extract the zip contents to the **root of the SD card**.  
  - In the menu:  
    - Highlight a game and press **START** → show cover art and metadata.  
    - Press **SELECT** → show full game description.  
    - Press **B** → return to menu.  
    - Press **START** or **A** → start the game.  

>[!NOTE]
> Cover art and metadata is available for most official released games.

- **Screensaver update**: when cover art is installed, the screensaver displays **floating random cover art** from the SD card.  
- Updated to **Pico SDK 2.2.0**  
- Updated to **lwmem V2.2.3**

## fixes

- Fixed a compiler error in pico_lib using SDK 2.2.2  [#129](https://github.com/fhoedemakers/pico-infonesPlus/issues/129)
- Moved the NES controller port 1 PIO from PIO0 to PIO1. This resolves an issue where polling the NES controller would hang in case HDMI (also driven by PIO0) uses GPIO pin numbers 32 and higher, resulting in no image.
- **RP2350 Only** Red screen flicker issue fixed. This was caused by slow operations such as SDcard I/O, which prevented the screen getting updated in time. 


## 18/7/2025
- Fix crash in my_chdir that on RP2040 boards. 

## 12/7/2025

- Make PIO USB only available for RP2350, because of memory limitations on RP2040.
- Move PIO USB to Pio2, this fixes the NES controller not working on controller port 2.

## 6/7/2025

- If PSRAM is present (default pin 47), ROMs load from the SD card into PSRAM instead of flash (RP2350 boards only). This speeds up loading because the board no longer has to reboot to copy the ROM from the SD card to flash. Based on https://github.com/AndrewCapon/PicoPlusPsram
- Added -s option to bld.sh to allow an alternative GPIO pin for PSRAM chip select.
- Added support for Pimoroni Pico Plus 2. (Use hardware configuration 2, which is also used for breadboard and PCB). No extra binary needed.

## 5/7/2025

- Enabled PIO-USB for certain board configurations.
- Refactored bld.sh

## 7/6/2025

- Enable I2S audio on the Pimoroni Pico DV Demo Base. This allows audio output through external speakers connected to the line-out jack of the Pimoroni Pico DV Demo Base. 
- improved error handling in build scripts.

## 20/5/2025
- Added Custom PCB design for use with Waveshare [RP2040-Zero](https://www.waveshare.com/rp2040-zero.htm) or [RP2350-Zero](https://www.waveshare.com/rp2350-zero.htm) mini development board. The PCB is designed to fit in a 3D-printed case. PCB and Case design by [DynaMight1124](https://github.com/DynaMight1124)
- Added new configuration to BoardConfigs.cmake and bld.sh to support the new configuration for this PCB. 

## 26/4/2025

- Releases now built with SDK 2.1.1
- Support added for Adafruit Metro RP2350 board. See README for more info. No RISCV support yet.
- Switched to SD card driver pico_fatfs from https://github.com/elehobica/pico_fatfs. This is required for the Adafruit Metro RP2350. Thanks to [elehobica](https://github.com/elehobica/pico_fatfs) for helping making it work for the Pimoroni Pico DV Demo board.
- Besides FAT32, SD cards can now also be formatted as exFAT.
- Nes controller PIO code updated by [ManCloud](https://github.com/ManCloud). This fixes the NES controller issues on the Waveshare RP2040 - PiZero board. [#8](https://github.com/fhoedemakers/pico_shared/issues/8)
- Board configs are moved to pico_shared.

## Fixes
- Fixed Pico 2 W: Led blinking causes screen flicker and ioctl timeouts [#2](https://github.com/fhoedemakers/pico_shared/issues/2). Solved with in SDK 2.1.1
- WII classic controller: i2c bus instance (i2c0 / i2c1) not hardcoded anymore but configurable via CMakeLists.txt. 

## 19/01/2025

- To properly use the AliExpress SNES controller you need to press Y to enable the X-button. This is now documented in the README.md.
- Added support for additional controllers. See README for details.

## 01/01/2025

- Enabe fastscrolling in the menu, by holding up/down/left/right for 500 milliseconds, repeat delay is 40 milliseconds.
- bld.sh mow uses the amount of cores available on the system to speed up the build process.
- Temporary Rollback NesPad code for the WaveShare RP2040-PiZero only. Other configurations are not affected.
- Update time functions to return milliseconds and use uint64_t to return microseconds.

## 22/12/2024

- The menu now uses the entire screen resolution of 320x240 pixels. This makes a 40x30 char screen with 8x8 font possible instead of 32x29. This also fixes the menu not displaying correctly on Risc-v builds because of a not implemented assembly rendering routine in Risc-v.
- Updated NESPAD to have CLK idle HIGH instead of idle LOW. Thanks to [ManCloud](https://github.com/ManCloud). 
- Other minor changes.
