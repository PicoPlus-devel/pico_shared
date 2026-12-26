
cmake_minimum_required(VERSION 3.13)
set(LWMEM_OPTS_FILE ${CMAKE_CURRENT_LIST_DIR}/lwmem_opts_ppp.h)
add_library( pico_shared INTERFACE)
target_sources(pico_shared INTERFACE
menu.cpp
recentgames.cpp
RomLister.cpp
settings.cpp
FrensHelpers.cpp
gamepad.cpp
hid_app.cpp
nespad.cpp
wiipad.cpp
FrensFonts.cpp
progress_bar.cpp
#ffwrappers.cpp
crc32.cpp
vumeter.cpp
soundrecorder.cpp
samplesound.c
wavplayer.cpp
volumetune.cpp
pwm_audio.c
# Real-time clock. Compiles to nothing unless BoardConfigs.cmake sets ENABLE_RTC.
rtc.c
pio_usb_frame.c
FlashParams.cpp
# USB drive mode. Both compile to nothing unless the top-level CMakeLists
# defines FRENS_USB_MSC=1, which it only does for RP2350 builds.
usb_msc.cpp
usb_descriptors.c
#PicoPlusPsram.cpp
)
add_subdirectory(drivers/pico_fatfs)
add_subdirectory(drivers/i2c_bus_recovery)
add_subdirectory(drivers/tlv320dac3100)
add_subdirectory(drivers/ds3231)

option(USE_PICO_EXTRAS_I2S "Use the pico-extras based I2S audio driver instead of the custom one" OFF)
if (USE_PICO_EXTRAS_I2S)
    message(STATUS "Using pico-extras I2S audio driver")
    add_subdirectory(drivers/pico_audio_i2s_pe)
else()
    message(STATUS "Using legacy I2S audio driver")
    add_subdirectory(drivers/pico_audio_i2s)
endif()
add_subdirectory(drivers/lwmem)
# add_subdirectory(drivers/pico_hstx)
# add_subdirectory(drivers/pico_audio_mcp4822) # SPI Audio using MCP4822 DAC. Works but not used
add_subdirectory(drivers/pico_psram)
add_subdirectory(drivers/pico_hdmi)

# The graphical menu (menu_gfx.h, menu_browser.h): an application asks for it with
# set(FRENS_GFX_MENU 1) before it adds this directory. RP2350 only, and only while the application
# has initAll() use a framebuffer; everything else keeps the text menu.
# Two switches come with it, which take more SRAM off a running game than the menu adds: the WAV
# player's state is allocated only while a WAV plays, and the VU meter keeps a sum, not a frame's samples.
if (FRENS_GFX_MENU AND PICO_PLATFORM MATCHES "rp2350")
    target_sources(pico_shared INTERFACE menu_gfx.cpp menu_browser.cpp)
    target_compile_definitions(pico_shared INTERFACE FRENS_GFX_MENU=1 FRENS_WAV_IN_PSRAM=1 VU_METER_STREAMING=1)
endif()

target_include_directories(pico_shared INTERFACE
        .
)
if (BUILD_FOR_BOOTLOADER)
     set(BOOTLOADER_BUILD 1)
else()
     set(BOOTLOADER_BUILD 0)
endif()

target_compile_definitions(pico_shared INTERFACE
 NOHSTXCLOCK=1 # Do not set the hstx clock in the pico_hdmi driver, as it is already set FrensHelpers.cpp
 USE_PICO_EXTRAS_I2S=$<BOOL:${USE_PICO_EXTRAS_I2S}>
 BOOTLOADER_BUILD=${BOOTLOADER_BUILD}
 FLASH_RESERVED_TOP=${FLASH_RESERVED_TOP} # end of flash kept free of ROMs (BoardConfigs.cmake)
 PWM_AUDIO_PIN_L=${PWM_AUDIO_PIN_L} # PWM audio jack, -1 = none (pwm_audio.h)
 PWM_AUDIO_PIN_R=${PWM_AUDIO_PIN_R}
 PWM_AUDIO_SMPS_PIN=${PWM_AUDIO_SMPS_PIN}
 FRENS_RTC=$<BOOL:${ENABLE_RTC}> # DS3231 real-time clock (rtc.h, BoardConfigs.cmake)
)
if (ENABLE_RTC)
    target_compile_definitions(pico_shared INTERFACE
     RTC_I2C=${RTC_I2C}
     RTC_PIN_SDA=${RTC_SDA}
     RTC_PIN_SCL=${RTC_SCL}
     FF_FS_NORTC=0 # FatFs stamps files with the clock (get_fattime in rtc.c, ffconf.h)
    )
endif()
# SPI LCD instead of HDMI (HW_CONFIG 19, BoardConfigs.cmake). drivers/pico_hdmi then builds the
# LCD back-end (drivers/pico_lcd) behind the same hstx.h API; frens_display.h derives HSTX and
# FRENS_HDMI from it.
target_compile_definitions(pico_shared INTERFACE
 FRENS_LCD=$<BOOL:${FRENS_LCD}>
)
if (FRENS_LCD)
    target_compile_definitions(pico_shared INTERFACE
     LCD_ST7789=$<BOOL:${LCD_ST7789}>
     FRENS_LCD_ALLOW_NO_I2S=$<BOOL:${FRENS_LCD_ALLOW_NO_I2S}>
     LCD_SPI=${LCD_SPI}
     LCD_PIN_SCK=${LCD_PIN_SCK}
     LCD_PIN_MOSI=${LCD_PIN_MOSI}
     LCD_PIN_MISO=${LCD_PIN_MISO}
     LCD_PIN_CS=${LCD_PIN_CS}
     LCD_PIN_DC=${LCD_PIN_DC}
     LCD_PIN_RST=${LCD_PIN_RST}
     LCD_PIN_BL=${LCD_PIN_BL}
     LCD_PIN_HOLD_HIGH=${LCD_PIN_HOLD_HIGH}
     LCD_SPI_MAX_HZ=${LCD_SPI_MAX_HZ}
    )
endif()
if (FRENS_LCD AND NOT PICO_PLATFORM MATCHES "rp2350")
    # RP2040: the line engine (FRENS_LCD_LINES, drivers/pico_lcd/lcd_lines.c). The SD card may be
    # on the LCD's SPI bus, so the SD driver asks for the bus at every disk access.
    target_compile_definitions(pico_shared INTERFACE
     PICO_FATFS_BUS_HOOKS=1
     LCD_ROW_MAJOR=$<BOOL:${LCD_ROW_MAJOR}>
     LCD_MADCTL=${LCD_MADCTL}
     LCD_PIXEL_BITS=${LCD_PIXEL_BITS}
     LCD_ST7789_WAVESHARE=$<BOOL:${LCD_ST7789_WAVESHARE}>
    )
    if (LCD_ILI9488_SR)
        # The Pico-Eval-Board's ILI9488 behind a shift-register bridge (drivers/ili9488)
        target_compile_definitions(pico_shared INTERFACE LCD_ILI9488_SR=1 LCD_FLIP_X=0 LCD_FLIP_Y=0)
    endif()
    if (DEFINED LCD_LINES_SCAN_TARGET)
        target_compile_definitions(pico_shared INTERFACE LCD_LINES_SCAN_TARGET=${LCD_LINES_SCAN_TARGET})
    endif()
endif()
if (DEFINED SD_ALT_SCK AND NOT SD_ALT_SCK EQUAL -1)
    # A second set of SD card pins, tried when the card is not found on the first (HW_CONFIG 21)
    target_compile_definitions(pico_shared INTERFACE
     SDCARD_ALT_PIN_SCK=${SD_ALT_SCK}
     SDCARD_ALT_PIN_MOSI=${SD_ALT_MOSI}
     SDCARD_ALT_PIN_MISO=${SD_ALT_MISO}
     SDCARD_ALT_PIN_CS=${SD_ALT_CS}
    )
endif()
if (LCD_ST7789)
    option(LCD_INVERT_COLORS "Default of the Invert Colors setting (/lcd.txt)" OFF)
    target_compile_definitions(pico_shared INTERFACE
     LCD_INVERT_COLORS=$<BOOL:${LCD_INVERT_COLORS}>
     LCD_FLIP_X=$<BOOL:${LCD_FLIP_X}>
     LCD_FLIP_Y=$<BOOL:${LCD_FLIP_Y}>
    )
endif()
if (DEFINED FRENS_INACTIVE_LED_PIN)
    target_compile_definitions(pico_shared INTERFACE FRENS_INACTIVE_LED_PIN=${FRENS_INACTIVE_LED_PIN})
endif()
if (FRENS_GPIO_GAMEPAD)
    target_compile_definitions(pico_shared INTERFACE FRENS_GPIO_GAMEPAD=1)
    foreach(button UP DOWN LEFT RIGHT A B SELECT START)
        target_compile_definitions(pico_shared INTERFACE FRENS_PAD_${button}=${FRENS_PAD_${button}})
    endforeach()
endif()
# Console on a USB CDC port of the native USB connector instead of a UART (HW_CONFIG 19). Overrides
# the app's own pico_enable_stdio_* (this file is added after them). The device stack is started
# by Frens::setClocksAndStartStdio() and pumped by stdio_usb's background interrupt; the
# descriptors are pico_shared's own (usb_descriptors.c), so USB drive mode can add the SD card.
if (FRENS_USB_CDC_STDIO)
    target_compile_definitions(pico_shared INTERFACE
     FRENS_USB_CDC_STDIO=1
     PICO_STDIO_USB_ENABLE_IRQ_BACKGROUND_TASK=1 # off by default when the app links TinyUSB itself
     PICO_STDIO_USB_ENABLE_TINYUSB_INIT=0
     PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0
     PICO_STDIO_USB_ENABLE_RESET_VIA_VENDOR_INTERFACE=0
     PICO_STDIO_USB_ENABLE_RESET_VIA_BAUD_RATE=0
     PICO_STDIO_USB_STDOUT_TIMEOUT_US=10000
    )
    # The interrupt tud_task() runs in: SPARE_IRQ_5, the one the SDK would pick itself (51 on the
    # RP2350, 31 on the RP2040). Named here so i2c_xfer_guard.h can hold it off during I2C
    # transfers (drive mode's SD reads run in it and outlast the transfers' timeouts).
    if (PICO_PLATFORM MATCHES "rp2350")
        target_compile_definitions(pico_shared INTERFACE PICO_STDIO_USB_LOW_PRIORITY_IRQ=51)
    else()
        target_compile_definitions(pico_shared INTERFACE PICO_STDIO_USB_LOW_PRIORITY_IRQ=31)
    endif()
    # Bring-up: -DFRENS_USB_CDC_WAIT_MS=3000 waits up to 3 s at boot for a terminal, so the boot
    # messages are not lost before the PC has opened the port.
    if (DEFINED FRENS_USB_CDC_WAIT_MS)
        target_compile_definitions(pico_shared INTERFACE
         PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=${FRENS_USB_CDC_WAIT_MS})
    endif()
    pico_enable_stdio_uart(${projectname} 0)
    pico_enable_stdio_usb(${projectname} 1)
    target_link_libraries(pico_shared INTERFACE tinyusb_device pico_unique_id)
endif()
pico_generate_pio_header(${projectname} ${CMAKE_CURRENT_LIST_DIR}/ws2812.pio)
target_link_libraries(pico_shared 
                      INTERFACE 
                      pico_rand
                      pico_fatfs
                      pico_audio_i2s
                      i2c_bus_recovery
                      ds3231
                      lwmem
                      #pico_hstx 
                      #pico_audio_mcp4822 
                      pico_psram
                      pico_hdmi)

