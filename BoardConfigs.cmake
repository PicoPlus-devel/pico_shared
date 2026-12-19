# BoardConfigs.cmake
# 
# This file defines hardware configuration, board type, and pin assignments for supported boards.
# It is included from the main CMakeLists.txt of the project.
#
# Usage:
#   - Set HW_CONFIG to select the hardware configuration.
#   - Set the PICO_SDK_PATH environment variable to the Pico SDK location.
#   - Set the PICO_PIO_USB_PATH environment variable to the Pico-PIO-USB library location if PIO USB is needed.
#
# Notes:
#   - Builds with pico-sdk 2.2.0 and the TinyUSB it ships (0.18.0). TinyUSB master of 2026
#     rewrote the driver for the RP2350's native USB port, with which devices behind a hub
#     were often lost or panicked the firmware ("buf_ctrl ... already available",
#     "Data Seq Error").
#   - The latest branch of https://github.com/sekigon-gonnoc/Pico-PIO-USB is required for PIO USB support.
#   - PIO_USB_VBUSEN_PIN: GPIO switching the USB host's 5V on, for boards that have one
#     (FrensHelpers.cpp pio_usb_board_init, as FRENS_PIO_USB_VBUSEN_PIN); -1: none.
#   - PIO USB is only supported on boards with sufficient memory (e.g., RP2350).
#
# check if $ENV{PICO_SDK_PATH} is set and points to a valid directory
if (NOT DEFINED ENV{PICO_SDK_PATH} OR NOT IS_DIRECTORY $ENV{PICO_SDK_PATH})
    message(FATAL_ERROR "PICO_SDK_PATH environment variable is not set or points to an invalid directory. Please set it to the path of the Pico SDK.")
endif()
set(PICO_SDK_PATH $ENV{PICO_SDK_PATH})

# set PICO_PIO_USB_PATH from environment variable
if(NOT DEFINED PICO_PIO_USB_PATH)
  if(DEFINED ENV{PICO_PIO_USB_PATH})
    set(PICO_PIO_USB_PATH $ENV{PICO_PIO_USB_PATH})
  endif()
endif()
# check if PICO_PIO_USB_PATH is set and points to a valid directory
if(DEFINED PICO_PIO_USB_PATH)
    if(NOT EXISTS ${PICO_PIO_USB_PATH}/src/pio_usb.c)
        message(FATAL_ERROR "Pico PIO usb repo not found in ${PICO_PIO_USB_PATH}. Please fetch the repo")
    endif()
else()
    # disable PIO USB support if PICO_PIO_USB_PATH is not set
    set(ENABLE_PIO_USB 0 CACHE BOOL "Enable PIO USB support")
endif()

# Default tinyusb board type
set(BOARD pico_sdk)
if (NOT DEFINED FORCE_DVI)
    set(FORCE_DVI 0 CACHE BOOL "Set to 1 to force DVI output instead of HSTX when available")
endif()
list(APPEND PICO_BOARD_HEADER_DIRS ${CMAKE_SOURCE_DIR}/pico_shared/boards)
if ( HW_CONFIG EQUAL 1 )
	# This default Config is for Pimoroni Pico DV Demo Base, note uart is disabled because gpio 1 is used for NES controller
	set(DVICONFIG "dviConfig_PimoroniDemoDVSock" CACHE STRING
	  "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED")         # use 0 for onboard LED (PICO/PICO_W)
	set(SD_CS "22" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
	set(SD_SCK "5" CACHE STRING "Specify de Clock GPIO pin for the SD card")
	set(SD_MOSI "18" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
	set(SD_MISO "19" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card") 
	set(NES_CLK "14" CACHE STRING "Select the Clock GPIO pin for NES controller")
	set(NES_DATA "15" CACHE STRING "Select the Data GPIO pin for NES controller")
	set(NES_LAT "16" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "21" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "20" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
	set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
	set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(UART_ENABLED 1 CACHE STRING "Enable UART output") # Disable UART output for Pimoroni Pico DV Demo Base
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_PCM5000A" CACHE STRING "Enable I2S audio output") # Enable I2S audio output for Pimoroni Pico DV Demo Base
    set(PICO_AUDIO_I2S_DATA_PIN 26 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 27 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
elseif ( HW_CONFIG EQUAL 2 )
	# --------------------------------------------------------------------
	# Alternate config for use with different SDcard reader and HDMI board
    # Use also for Printed Circuit Board (PCB) version.
	# --------------------------------------------------------------------
	# Adafruit DVI Breakout For HDMI Source Devices https://www.adafruit.com/product/4984
	set(DVICONFIG "dviConfig_PicoDVISock" CACHE STRING
	  "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED")       # use 0 for onboard LED (PICO/PICO_W)
	# Adafruit Micro-SD breakout board+ https://www.adafruit.com/product/254 
	set(SD_CS "5" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
	set(SD_SCK "2" CACHE STRING "Specify de Clock GPIO pin for the SD card")
	set(SD_MOSI "3" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
	set(SD_MISO "4" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card") 
	set(NES_CLK "6" CACHE STRING "Select the Clock GPIO pin for NES controller")
	set(NES_DATA "7" CACHE STRING "Select the Data GPIO pin for NES controller")
	set(NES_LAT "8" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "9" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "10" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "11" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
	set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
	set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output") 
    # Disable I2S audio output for this board configuration for now.
    # Enable by uncommenting the line below and commenting the next line.
    #set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_PCM5000A" CACHE STRING "Enable I2S audio output")
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output") # Enable I2S audio output for Pimoroni Pico DV Demo Base
    set(PICO_AUDIO_I2S_DATA_PIN 26 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 27 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    # PIO USB settings
    # set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    # connect the DP+ pin to GPIO 20, DP- will be GPIO 21
    set(PIO_DP_PLUS_PIN 20 CACHE STRING "PIO USB DP pin.")
    # HSTX for this board configuration is possible. 
    if ( USE_HSTX EQUAL 1 AND NOT DEFINED GPIOHSTXD0 AND FORCE_DVI EQUAL 0)
      set(GPIOHSTXD0 12 CACHE STRING "HSTX D0+ pin")
      set(GPIOHSTXD1 18 CACHE STRING "HSTX D1+ pin")  
      set(GPIOHSTXD2 16 CACHE STRING "HSTX D2+ pin")
      set(GPIOHSTXCK 14 CACHE STRING "HSTX CK+ pin")
      set(GPIOHSTXINVERTED 0 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
    endif()
elseif ( HW_CONFIG EQUAL 3 )
	# --------------------------------------------------------------------
	# Alternate config for use with Adafruit Feather RP2040 DVI + SD Wing
	# --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_AdafruitFeatherDVI" CACHE STRING
	  "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "13" CACHE STRING "Select the GPIO pin for LED")   # Adafruit Feather RP2040 onboard LED
	set(SD_CS "10" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
	set(SD_SCK "14" CACHE STRING "Specify de Clock GPIO pin for the SD card")
	set(SD_MOSI "15" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
	set(SD_MISO "8" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi1" CACHE STRING "Select the SPI bus for SD card")
	set(NES_CLK "5" CACHE STRING "Select the Clock GPIO pin for NES controller")
	set(NES_DATA "6" CACHE STRING "Select the Data GPIO pin for NES controller")
	set(NES_LAT "9" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "26" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "28" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "27" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
	set(WII_SDA "2" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
	set(WII_SCL "3" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output")
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
elseif ( HW_CONFIG EQUAL 4 )
    # --------------------------------------------------------------------
	# Alternate config for use with Waveshare RP2040-PiZero
	# --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_WaveShareRp2040" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "-1" CACHE STRING "Select the GPIO pin for LED")   # No onboard LED for Waveshare RP2040-PiZero
    set(SD_CS "21" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "18" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "19" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "20" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "5" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "6" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "9" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "10" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "12" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "11" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "2" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "3" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output")
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    # NOTE! PIO USB does not work with Waveshare RP2040-PiZero when also using the hdmi. see https://www.waveshare.com/rp2040-pizero.htm
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN 6 CACHE STRING "PIO USB DP pin.")
elseif ( HW_CONFIG EQUAL 5 )
    # --------------------------------------------------------------------
	# Adafruit Metro RP2350
	# --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_AdafruitMetroRP2350" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED")   # Adafruit fruitjam onboard LED
    set(SD_CS "39" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "34" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "35" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "36" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "2" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "3" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "4" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "5" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "6" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "7" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "20" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "21" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c0" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output")
    #set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_TLV320" CACHE STRING "Enable external audio output") 
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable external audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN 11 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 9 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN 7 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PICO_BOARD "adafruit_metro_rp2350")    # pico_shared/boards/adafruit_metro_rp2350.h (PIO USB D+ 32)
    set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    set(PIO_USB_VBUSEN_PIN 29 CACHE STRING "PIO USB host 5V enable pin")
    # HSTX pins for Adafruit Metro RP2350
    if ( USE_HSTX EQUAL 1 AND NOT DEFINED GPIOHSTXD0 AND FORCE_DVI EQUAL 0)
        set(GPIOHSTXD0 18 CACHE STRING "HSTX D0+ pin")
        set(GPIOHSTXD1 16 CACHE STRING "HSTX D1+ pin")  
        set(GPIOHSTXD2 12 CACHE STRING "HSTX D2+ pin")
        set(GPIOHSTXCK 14 CACHE STRING "HSTX CK+ pin")
        set(GPIOHSTXINVERTED 0 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
   endif()
    
   
elseif ( HW_CONFIG EQUAL 6 )
    # --------------------------------------------------------------------
	# RP2040/RP2350 Zero With PCB
	# --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_RP2XX0_TinyPCB" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "-1" CACHE STRING "Select the GPIO pin for LED")  
    set(SD_CS "5" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "2" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "3" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "4" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "14" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "26" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "15" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "27" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "29" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "28" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c0" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output") 
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
elseif ( HW_CONFIG EQUAL 7 )
    # --------------------------------------------------------------------
	# WaveShare RP2350-PiZero
	# --------------------------------------------------------------------
    set(PICO_BOARD "waveshare_rp2350_pizero" )
	set(DVICONFIG "dviConfig_WaveShareRp2350" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "-1" CACHE STRING "Select the GPIO pin for LED")  
    set(SD_CS "43" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "30" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "31" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "40" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi1" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "5" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "6" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "9" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "10" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "12" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "11" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "2" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "3" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output") 
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN 28 CACHE STRING "PIO USB DP pin.")
elseif ( HW_CONFIG EQUAL 8 )
    # --------------------------------------------------------------------
	# Adafruit FruitJam
	# --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_AdafruitFruitJam" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED")   # Adafruit fruitjam onboard LED
    set(SD_CS "39" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "34" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "35" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "36" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "3" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "4" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "6" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "7" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "20" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "21" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c0" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(WIIPAD_DELAYED_START 1 CACHE BOOL "Set to 1 to enable delayed start for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output")
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_TLV320" CACHE STRING "Enable external audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN 24 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 26 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN 22 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PICO_AUDIO_I2S_INTERRUPT_PIN 23 CACHE STRING "Select the GPIO pin for I2S interrupt")
    set(PICO_AUDIO_I2S_INTERRUPT_IS_BUTTON 0 CACHE STRING "Set to 1 if the I2S interrupt pin is a button")
    set(PICO_BOARD "adafruit_fruit_jam")    # $PICO_SDK_PATH/src/boards/include/boards/adafruit_fruit_jam.h (PIO USB D+ 1)
    set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    set(PIO_USB_VBUSEN_PIN 11 CACHE STRING "PIO USB host 5V enable pin")
    # HSTX pins for Adafruit Fruit Jam
    if ( USE_HSTX EQUAL 1 AND NOT DEFINED GPIOHSTXD0 AND FORCE_DVI EQUAL 0)
        set(GPIOHSTXD0 15 CACHE STRING "HSTX D0+ pin")
        set(GPIOHSTXD1 17 CACHE STRING "HSTX D1+ pin")  
        set(GPIOHSTXD2 19 CACHE STRING "HSTX D2+ pin")
        set(GPIOHSTXCK 13 CACHE STRING "HSTX CK+ pin")
        set(GPIOHSTXINVERTED 1 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
   endif()
   set(ENABLE_VU_METER 1 CACHE BOOL "Enable VU meter (fruitjam NeoPixel leds)")
   # Optional DS3231 real-time clock (Adafruit DS3231 Precision RTC FeatherWing), wired to the
   # STEMMA QT / I2C pins. It shares i2c0 with the TLV320 DAC (0x18) and the Wii pad (0x52); the
   # DS3231 answers at 0x68. Detected at boot: a board without it behaves as before.
   # Turn it off with -DENABLE_RTC=0.
   set(ENABLE_RTC 1 CACHE BOOL "DS3231 real-time clock (Adafruit DS3231 Precision RTC FeatherWing)")
   set(RTC_I2C "i2c0" CACHE STRING "Select the I2C bus for the real-time clock")
   set(RTC_SDA "20" CACHE STRING "Select the SDA GPIO pin for the real-time clock")
   set(RTC_SCL "21" CACHE STRING "Select the SCL GPIO pin for the real-time clock")
   # Override default UART settings used for printf debugging on the Adafruit Fruit Jam board.
   # By default, the following UART configuration is set in:
   #   $PICO_SDK_PATH/src/boards/include/boards/adafruit_fruit_jam.h
   #     PICO_DEFAULT_UART        1
   #     PICO_DEFAULT_UART_TX_PIN 8
   #     PICO_DEFAULT_UART_RX_PIN 9
   # However, the ESP32 WiFi module on the board uses these pins for its own output,
   # which prevents printf messages from appearing. To fix this, we need to remap the UART
   # to different, unused GPIOs.
   set (PICO_DEFAULT_UART 0 CACHE STRING "Select the default UART for this board") # Adafruit Fruit Jam uses UART0
   set (PICO_DEFAULT_UART_TX_PIN 44 CACHE STRING "Select the GPIO pin for UART TX") # Adafruit Fruit Jam uses GPIO 44 for UART TX
   set (PICO_DEFAULT_UART_RX_PIN 45 CACHE STRING "Select the GPIO pin for UART RX") # Adafruit Fruit Jam uses GPIO 45 for UART RX
elseif ( HW_CONFIG EQUAL 9 )
    # --------------------------------------------------------------------
	# WaveShare RP2350-USB-A
	# --------------------------------------------------------------------
		set(DVICONFIG "dviConfig_WaveShare2350USBA" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "-1" CACHE STRING "Select the GPIO pin for LED")  
    set(SD_CS "5" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "6" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "3" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "4" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "-1" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "-1" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output") 
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN 12 CACHE STRING "PIO USB DP pin.")
elseif ( HW_CONFIG EQUAL 10 )
	# --------------------------------------------------------------------
	# Spotpear HDMI
	# --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_Spotpear" CACHE STRING
	  "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED")       # use 0 for onboard LED (PICO/PICO_W)
	# Adafruit Micro-SD breakout board+ https://www.adafruit.com/product/254 
	set(SD_CS "5" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
	set(SD_SCK "2" CACHE STRING "Specify de Clock GPIO pin for the SD card")
	set(SD_MOSI "3" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
	set(SD_MISO "4" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card") 
	set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
	set(NES_DATA "7" CACHE STRING "Select the Data GPIO pin for NES controller")
	set(NES_LAT "8" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "10" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "11" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
	set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
	set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output") 
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output") # Enable I2S audio output for Pimoroni Pico DV Demo Base
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    # connect the DP+ pin to GPIO 20, DP- will be GPIO 21
    set(PIO_DP_PLUS_PIN 20 CACHE STRING "PIO USB DP pin.")
elseif ( HW_CONFIG EQUAL 11 )
   # --------------------------------------------------------------------
	# WaveShare RP2350-USB-A - OLD config with different SD pins, now deprecated.
	# --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_WaveShare2350USBA_OLDConfig" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "-1" CACHE STRING "Select the GPIO pin for LED")  
    set(SD_CS "26" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "2" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "0" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "1" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "-1" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "-1" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 0 CACHE STRING "Enable UART output") 
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN 12 CACHE STRING "PIO USB DP pin.")
elseif ( HW_CONFIG EQUAL 12 )
    # --------------------------------------------------------------------    
    # Murmulator M1
    # --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_PimoroniDemoDVSock" CACHE STRING "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED")  # use 0 for onboard LED (Pico/Pico2)
	set(SD_CS "5" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
	set(SD_SCK "2" CACHE STRING "Specify de Clock GPIO pin for the SD card")
	set(SD_MOSI "3" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
	set(SD_MISO "4" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card") 
	set(NES_CLK "14" CACHE STRING "Select the Clock GPIO pin for NES controller")
	set(NES_DATA "16" CACHE STRING "Select the Data GPIO pin for NES controller")
	set(NES_LAT "15" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "14" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "17" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "15" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
	set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
	set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(UART_ENABLED 0 CACHE STRING "Enable UART output") # Disable UART
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_PCM5000A" CACHE STRING "Enable I2S audio output")
    set(PICO_AUDIO_I2S_DATA_PIN 26 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 27 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    set(PSRAM_CS_PIN 19 CACHE STRING "Select the GPIO pin for PSRAM chip select")
elseif ( HW_CONFIG EQUAL 13 )
    # --------------------------------------------------------------------
    # Murmulator M2
    # --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_Murmulator_M2" CACHE STRING "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED") # use 0 for onboard LED (Pico/Pico2)
    set(SD_CS     "5" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK    "6" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI   "7" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO   "4" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK  "20" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "26" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT  "21" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO  "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1  "20" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "27" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1  "21" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "0" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c0" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(WIIPAD_DELAYED_START 1 CACHE BOOL "Set to 1 to enable delayed start for Wii Classic controller")
    set(UART_ENABLED 0 CACHE STRING "Enable UART output")
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_PCM5000A" CACHE STRING "Enable I2S audio output")
    set(PICO_AUDIO_I2S_DATA_PIN 9 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 10 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    if ( USE_HSTX EQUAL 1 AND NOT DEFINED GPIOHSTXD0 AND FORCE_DVI EQUAL 0)  # HSTX pins for Murmulator M2
        set(GPIOHSTXCK 13 CACHE STRING "HSTX CK+ pin")
        set(GPIOHSTXD0 15 CACHE STRING "HSTX D0+ pin")
        set(GPIOHSTXD1 17 CACHE STRING "HSTX D1+ pin")  
        set(GPIOHSTXD2 19 CACHE STRING "HSTX D2+ pin")
        set(GPIOHSTXINVERTED 1 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
   endif()
   set(PSRAM_CS_PIN 8 CACHE STRING "Select the GPIO pin for PSRAM chip select")
elseif ( HW_CONFIG EQUAL 14 )
   # --------------------------------------------------------------------
	# Adafruit Feather RP2350
	# --------------------------------------------------------------------
	set(DVICONFIG "dviConfig_AdafruitMetroRP2350" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "7" CACHE STRING "Select the GPIO pin for LED")   # Adafruit fruitjam onboard LED
    set(SD_CS "5" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "6" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "23" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "4" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "-1" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "-1" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "2" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "3" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(WIIPAD_DELAYED_START 1 CACHE BOOL "Set to 1 to enable delayed start for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output")
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_TLV320" CACHE STRING "Enable external audio output") 
    #set(USE_I2S_AUDIO 0 CACHE STRING "Enable external audio output") 
    set(PICO_AUDIO_I2S_DATA_PIN 11 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 9 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN 26 CACHE STRING "Select the GPIO pin for I2S reset")
    set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN 24 CACHE STRING "PIO USB DP pin.")
    # HSTX pins for Adafruit Metro RP2350 
    if ( USE_HSTX EQUAL 1 AND NOT DEFINED GPIOHSTXD0 AND FORCE_DVI EQUAL 0)
        set(GPIOHSTXD0 18 CACHE STRING "HSTX D0+ pin")
        set(GPIOHSTXD1 16 CACHE STRING "HSTX D1+ pin")  
        set(GPIOHSTXD2 12 CACHE STRING "HSTX D2+ pin")
        set(GPIOHSTXCK 14 CACHE STRING "HSTX CK+ pin")
        set(GPIOHSTXINVERTED 0 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
   endif()
   set(PSRAM_CS_PIN 8 CACHE STRING "Select the GPIO pin for PSRAM chip select")
elseif ( HW_CONFIG EQUAL 15 )
    # --------------------------------------------------------------------
    # Olimex RP2040-PICO-PC with a Raspberry Pi Pico 2 (RP2350A)
    # HDMI on GPIO12..19: clock 12/13, D0 14/15, D2 16/17, D1 18/19, P/N
    # swapped. USB-A host on the Pico's native USB. SD card on SPI0.
    # NES/Dendy pad on UEXT (CLK 5, LAT 9, DATA 20). GPIO0/1 are the PS/2
    # port, GPIO26 is DVI_CEC. Sound goes to HDMI and, at the same time, to
    # the PWM audio jack (left GPIO28, right GPIO27; GPIO23 high keeps the
    # Pico's SMPS out of its noisy power-save mode). Optional PSRAM chip
    # select on GPIO8.
    # The last 260 KB of the 4 MB flash hold pico-launcher; ROMs are never
    # written there (FLASH_RESERVED_TOP).
    # --------------------------------------------------------------------
    set(DVICONFIG "dviConfig_OlimexPicoPC" CACHE STRING "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED") # use 0 for onboard LED (Pico/Pico2)
    set(SD_CS     "22" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK    "6" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI   "7" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO   "4" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK  "5" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "20" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT  "9" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO  "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1  "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
    set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
    set(NES_LAT_1  "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(UART_ENABLED 0 CACHE STRING "Enable UART output") # GPIO0/1 are the PS/2 port
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output")
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    set(FLASH_RESERVED_TOP 266240 CACHE STRING "Bytes at the end of flash that ROMs must not overwrite") # 260 KB, pico-launcher
    set(PWM_AUDIO_PIN_L 28 CACHE STRING "GPIO of the left PWM audio channel, -1 = no PWM audio")
    set(PWM_AUDIO_PIN_R 27 CACHE STRING "GPIO of the right PWM audio channel")
    set(PWM_AUDIO_SMPS_PIN 23 CACHE STRING "GPIO driven high to put the SMPS in PWM mode, -1 = none")
    if ( USE_HSTX EQUAL 1 AND NOT DEFINED GPIOHSTXD0 AND FORCE_DVI EQUAL 0)
        set(GPIOHSTXCK 13 CACHE STRING "HSTX CK+ pin")
        set(GPIOHSTXD0 15 CACHE STRING "HSTX D0+ pin")
        set(GPIOHSTXD1 19 CACHE STRING "HSTX D1+ pin")
        set(GPIOHSTXD2 17 CACHE STRING "HSTX D2+ pin")
        set(GPIOHSTXINVERTED 1 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
    endif()
    set(PSRAM_CS_PIN 8 CACHE STRING "Select the GPIO pin for PSRAM chip select")
elseif ( HW_CONFIG EQUAL 16 )
    # --------------------------------------------------------------------
    # Waveshare RP2350-PiZero (z0p2): RP2350B, 16 MB flash, no HSTX.
    # HDMI through PicoDVI on PIO0 with GPIO base 16 (the library does this
    # for pins > 32): TMDS 0 (blue) GPIO36/37, TMDS 1 (green) GPIO34/35,
    # TMDS 2 (red) GPIO32/33, clock GPIO38/39, pairs not inverted.
    # I2S audio (PCM5102A module) on PIO1: DIN GPIO10, BCK GPIO11, LRCK GPIO12.
    # USB keyboard on the main USB-C connector (native USB host, OTG adapter).
    # The PIO-USB connector is the power input and is not used for keyboards.
    # NES pad: CLK GPIO4, LATCH GPIO5, DATA GPIO7 (single pad, PIO1).
    # SD card on SPI1: SCK 30, MOSI 31, MISO 40, CS 43.
    # PSRAM is optional: probed on the default chip select (GPIO47), ROMs go
    # to flash when none is found.
    # Runs at 252 MHz; the PiZero does not hold a higher clock with HDMI.
    # --------------------------------------------------------------------
    set(PICO_BOARD "waveshare_rp2350_pizero" )
    set(DVICONFIG "dviConfig_WaveShareRp2350" CACHE STRING "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "-1" CACHE STRING "Select the GPIO pin for LED") # the PiZero has no user LED
    set(SD_CS "43" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "30" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "31" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "40" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi1" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "4" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "7" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "5" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
    set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
    set(NES_LAT_1 "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(UART_ENABLED 1 CACHE STRING "Enable UART output")
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_PCM5000A" CACHE STRING "Enable I2S audio output")
    set(PICO_AUDIO_I2S_DATA_PIN 10 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 11 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    set(FLASH_RESERVED_TOP 266240 CACHE STRING "Bytes at the end of flash that ROMs must not overwrite") # 260 KB, pico-launcher
elseif ( HW_CONFIG EQUAL 17 )
    # --------------------------------------------------------------------
    # PICO COMPUTER 3 (PC3) PicoMite MMBasic Computer
    # RP2350B 252/378MHz, 16 MB Flash, 8 MB PSRAM (CS on GP47)
    # Video: HDMI HSTX CL(-12/+13), D0(-14/+15), D1(-16/+17), D2(-18/+19)
    # Audio: I2S PCM5102 BCK(GP10), LRCK(GP11), DIN(GP22)
    # SDCard: SPI1 CS(GP33), CLK(GP30), MOSI(GP31), MISO(GP28) 
    # WIRELESS WiFi&BT: CYW43 ON(GP23), gSPI DATA(GP24), CS(GP25), SCLK(GP29)
    # SERIAL CONSOLE: UART1 TX(GP8), RX(GP9)
    # SYSTEM I2C: I2C0 SDA(GP20), SCL(GP21)
    # SYSTEM RTC: 32KHz(GP27), ALARM(GP32)
    # USER GPIO: GP0...GP7, GP20, GP21, GP26, GP34...GP46 (EXTERNAL I/O header H4)
    # LED: HEARTBEAT on GP25 with jumper H5 on 1-2 (2-3 routes it to the RM2 module)
    # USB Host: USB HUB 4xUSB-A for USB Keyboard, Mouse, Gamepad, Flash drive
    # --------------------------------------------------------------------
    set(PICO_BOARD "weact_studio_rp2350b_core" )
    set(DVICONFIG "dviConfig_Murmulator_M2" CACHE STRING "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED") # 0 = PICO_DEFAULT_LED_PIN (GP25, HEARTBEAT)
    set(SD_CS "33" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "30" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "31" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "28" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi1" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "4" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_LAT "5" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_DATA "6" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "4" CACHE STRING "Select the Clock GPIO pin for second NES controller")
    set(NES_LAT_1 "5" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_DATA_1 "7" CACHE STRING "Select the Data GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(ZAPPER_D3 "34" CACHE STRING "Select the GPIO pin for Zapper D3 (light)")
    set(ZAPPER_D4 "35" CACHE STRING "Select the GPIO pin for Zapper D4 (trigger)")
    set(WII_SDA "20" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "21" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c0" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(WIIPAD_DELAYED_START 1 CACHE BOOL "Set to 1 to enable delayed start for Wii Classic controller")
    set(UART_ENABLED 1 CACHE STRING "Enable UART output")
    if (UART_ENABLED EQUAL 1)
        set(PICO_DEFAULT_UART 1 )
        set(PICO_DEFAULT_UART_TX_PIN 8 )
        set(PICO_DEFAULT_UART_RX_PIN 9 )
    endif()
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_PCM5000A" CACHE STRING "Enable I2S audio output")
    set(PICO_AUDIO_I2S_DATA_PIN 22 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 10 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    if ( USE_HSTX EQUAL 1 AND NOT DEFINED GPIOHSTXD0 AND FORCE_DVI EQUAL 0)
        set(GPIOHSTXCK 13 CACHE STRING "HSTX CK+ pin")
        set(GPIOHSTXD0 15 CACHE STRING "HSTX D0+ pin")
        set(GPIOHSTXD1 17 CACHE STRING "HSTX D1+ pin")
        set(GPIOHSTXD2 19 CACHE STRING "HSTX D2+ pin")
        set(GPIOHSTXINVERTED 1 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
    endif()
    set(PSRAM_CS_PIN 47 CACHE STRING "Select the GPIO pin for PSRAM chip select")
elseif ( HW_CONFIG EQUAL 18 )
    # --------------------------------------------------------------------
	# PCB by Liu Szuping @szuping
    # Liu Szuping's custom PCB for the WaveShare RP2350 PiZero board with HSTX and Blue Retro support.
    # This PCB is designed for the WaveShare RP2350 PiZero board with custom pin configurations.
    # Features:
    #   - 2 NES controllers support
    #   - 2 SNES controllers support
    #   - PCM5102 Audio via audio jack
    #   - HDMI port HSTX support
    #   - Socket for ESP32 module
    #   - NES zapper support. (pico-infonesPlus only)
    # The ESP32 module is used for connecting bluetooth controllers with Blue Retro. - https://github.com/darthcloud/blueretro
    # Configuration tool: https://darthcloud.github.io/BlueRetroWebCfg_Beta/
    # Note:
    #   - the built-in hdmi port of the PiZero is not used in this configuration.
    #   - To use the physical NES/SNES ports, remove the ESP32 module.
	# --------------------------------------------------------------------
    set(PICO_BOARD "waveshare_rp2350_pizero" )
	set(DVICONFIG "dviConfig_WaveShareRp2350" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "25" CACHE STRING "Select the GPIO pin for LED")  
    set(SD_CS "43" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "30" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "31" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "40" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi1" CACHE STRING "Select the SPI bus for SD card")
    set(NES_CLK "2" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "4" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "3" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "5" CACHE STRING "Select the Clock GPIO pin for second NES controller")
	set(NES_DATA_1 "7" CACHE STRING "Select the Data GPIO pin for second NES controller")
	set(NES_LAT_1 "6" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
	set(UART_ENABLED 1 CACHE STRING "Enable UART output")
   #set (PICO_DEFAULT_UART 1 CACHE STRING "Select the default UART for this board")
   #set (PICO_DEFAULT_UART_TX_PIN 0 CACHE STRING "Select the GPIO pin for UART TX")
   #set (PICO_DEFAULT_UART_RX_PIN 1 CACHE STRING "Select the GPIO pin for UART RX")
 
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_PCM5000A" CACHE STRING "Enable I2S audio output")
    set(PICO_AUDIO_I2S_DATA_PIN 9 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 10 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")

    set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN 28 CACHE STRING "PIO USB DP pin.")
  if ( USE_HSTX EQUAL 1 AND NOT DEFINED GPIOHSTXD0 AND FORCE_DVI EQUAL 0)  # HSTX pins for the HDMI port on the PCB
        set(GPIOHSTXCK 13 CACHE STRING "HSTX CK+ pin")
        set(GPIOHSTXD0 15 CACHE STRING "HSTX D0+ pin")
        set(GPIOHSTXD1 17 CACHE STRING "HSTX D1+ pin")  
        set(GPIOHSTXD2 19 CACHE STRING "HSTX D2+ pin")
        set(GPIOHSTXINVERTED 1 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
   endif()
# NES Zapper, pico-infonesPlus only. Inert in the other emulators.
    set(ZAPPER_D3 26 CACHE STRING "NES Zapper light-sensor GPIO (-1 = absent)")
    set(ZAPPER_D4 27 CACHE STRING "NES Zapper trigger GPIO (-1 = absent)")
elseif ( HW_CONFIG EQUAL 19 )
    # --------------------------------------------------------------------
    # Adafruit Fruit Jam with the Adafruit Fruit Jam Touch Deck 2.8" (product 6562, Rev A or B).
    # The Deck replaces HDMI: an ILI9341 320x240 SPI LCD with a TSC2007 resistive touch
    # controller and two buttons. Everything else is the Fruit Jam of HW_CONFIG 8.
    #   LCD     : SPI1 SCK 30, MOSI 31, MISO 28 (shared with the ESP32-C6, whose CS is GPIO 46
    #             and is held high), CS 6, DC 7, RESET 41, backlight 10. No TE pin: frames are
    #             timed against the panel's scan line read back over MISO (drivers/ili9341).
    #   Touch   : TSC2007 at 0x48 on i2c0 20/21 (shared with the DAC, Wii pad and RTC), PENIRQ 42;
    #             not used.
    #   Buttons : GPIO 43/44 (Rev B) or GPIO 9/8 (Rev A, shared with the ESP32-C6's UART); not used.
    # Rev B wires a button to GPIO 44, HW_CONFIG 8's UART TX, so the console runs over USB CDC on
    # the USB-C port.
    # The two USB-A ports stay USB hosts on PIO USB.
    # --------------------------------------------------------------------
    set(DVICONFIG "dviConfig_AdafruitFruitJam" CACHE STRING
    "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED")   # Adafruit fruitjam onboard LED
    set(SD_CS "39" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_SCK "34" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "35" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "36" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    # No NES/SNES pad ports: GPIO 6/7 are the LCD's CS and DC.
    set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "-1" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "-1" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
    set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
    set(NES_LAT_1 "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "20" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "21" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c0" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(WIIPAD_DELAYED_START 1 CACHE BOOL "Set to 1 to enable delayed start for Wii Classic controller")
    set(UART_ENABLED 0 CACHE STRING "Enable UART output") # console over USB CDC instead
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_TLV320" CACHE STRING "Enable external audio output")
    set(PICO_AUDIO_I2S_DATA_PIN 24 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 26 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN 22 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PICO_AUDIO_I2S_INTERRUPT_PIN 23 CACHE STRING "Select the GPIO pin for I2S interrupt")
    set(PICO_AUDIO_I2S_INTERRUPT_IS_BUTTON 0 CACHE STRING "Set to 1 if the I2S interrupt pin is a button")
    set(PICO_BOARD "adafruit_fruit_jam")    # $PICO_SDK_PATH/src/boards/include/boards/adafruit_fruit_jam.h (PIO USB D+ 1)
    set(ENABLE_PIO_USB 1 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    set(PIO_USB_VBUSEN_PIN 11 CACHE STRING "PIO USB host 5V enable pin")
    set(ENABLE_VU_METER 1 CACHE BOOL "Enable VU meter (fruitjam NeoPixel leds)")
    set(ENABLE_RTC 1 CACHE BOOL "DS3231 real-time clock (Adafruit DS3231 Precision RTC FeatherWing)")
    set(RTC_I2C "i2c0" CACHE STRING "Select the I2C bus for the real-time clock")
    set(RTC_SDA "20" CACHE STRING "Select the SDA GPIO pin for the real-time clock")
    set(RTC_SCL "21" CACHE STRING "Select the SCL GPIO pin for the real-time clock")
    # LCD (drivers/ili9341 through the drivers/pico_lcd display backend)
    set(FRENS_LCD 1 CACHE BOOL "SPI LCD instead of HDMI (drivers/pico_lcd)")
    set(LCD_SPI "spi1" CACHE STRING "SPI bus of the LCD")
    set(LCD_PIN_SCK 30 CACHE STRING "LCD SPI clock")
    set(LCD_PIN_MOSI 31 CACHE STRING "LCD SPI MOSI")
    set(LCD_PIN_MISO 28 CACHE STRING "LCD SPI MISO (scan line read-back)")
    set(LCD_PIN_CS 6 CACHE STRING "LCD chip select")
    set(LCD_PIN_DC 7 CACHE STRING "LCD data/command")
    set(LCD_PIN_RST 41 CACHE STRING "LCD reset (-1 = none)")
    set(LCD_PIN_BL 10 CACHE STRING "LCD backlight (-1 = none)")
    set(LCD_PIN_HOLD_HIGH 46 CACHE STRING "Chip select of another device on the LCD's SPI bus, held high (-1 = none)")
    set(LCD_SPI_MAX_HZ 64000000 CACHE STRING "Highest LCD SPI write clock")
    # Console on the native USB port (USB CDC); USB drive mode becomes a CDC + mass storage device.
    set(FRENS_USB_CDC_STDIO 1 CACHE BOOL "stdio over USB CDC on the native USB port")
elseif ( HW_CONFIG EQUAL 20 )
    # --------------------------------------------------------------------
    # PicoPocket and PicoPocket Royale handhelds (Megazoid's Hut; PicoPocket v5 schematic of
    # 2025-07-21). A Pico 2 module (RP2350, no PSRAM, 4 MB flash) with a 320x240 ST7789 SPI LCD,
    # eight buttons, a speaker and a microSD card. The two differ in the panel: the PicoPocket's
    # 2-inch Waveshare panel needs its colors inverted, the Royale's 2.8-inch panel does not.
    # That is a setting (Invert Colors, kept in /lcd.txt on the SD card); LCD_INVERT_COLORS is
    # only its default.
    #   LCD     : SPI0 SCK 18, MOSI 19, CS 21, DC 17, RESET 20, backlight 16. No MISO: frames
    #             are sent without the scan line lock of HW_CONFIG 19.
    #   Buttons : to ground, internal pull-ups. Right 2, left 3, up 4, down 5, B 6, A 7,
    #             X 9 (top left, Select), Y 8 (top right, Start).
    #   Audio   : PWM on GPIO 15 to the speaker, mono (the Royale adds an amplifier with a
    #             volume wheel and a headphone jack).
    #   SD card : SPI1 SCK 10, MOSI 11, MISO 12, CS 13.
    #   LED     : GPIO 22, active low, kept off.
    #   UART    : TX 0, RX 1, on the expansion connector.
    # With a Pico 2 (bld.sh -2; -r is refused) the RP2350 LCD back-end, with a Raspberry Pi Pico
    # (bld.sh without -2) the RP2040 line engine (drivers/pico_lcd/lcd_lines.c). The PicoPlus Pocket
    # (other pins, PSRAM) needs a profile of its own.
    # --------------------------------------------------------------------
    if (NOT PICO_BOARD)
        set(PICO_BOARD pico2 CACHE STRING "PicoPocket module")
    endif()
    if (PICO_BOARD STREQUAL "pimoroni_pico_plus2_rp2350")
        set(PSRAM_CS_PIN 47 CACHE STRING "Select the GPIO pin for PSRAM chip select") # PIMORONI_PICO_PLUS2_PSRAM_CS_PIN in the Pico SDK
        set(PICO_PLATFORM rp2350-arm-s) # not a cache variable: RP2350 Arm only
    elseif (PICO_BOARD STREQUAL "pico2")
        set(PSRAM_CS_PIN 0 CACHE STRING "Select the GPIO pin for PSRAM chip select") # standard Pico 2 has no external PSRAM
        set(PICO_PLATFORM rp2350-arm-s) # not a cache variable: RP2350 Arm only
    elseif (PICO_BOARD STREQUAL "pico")
        # RP2040: the line engine addresses the panel in landscape rows. LCD_MADCTL is the
        # row-order value that shows the picture of the RP2350 back-end's MADCTL 40 (column
        # order with LCD_FLIP_Y): 0x60, as photos of the first test builds on the PicoPocket
        # showed (0xA0 is upside down).
        set(LCD_ROW_MAJOR 1 CACHE BOOL "Address the panel in landscape rows (RP2040 line engine)")
        set(LCD_MADCTL 0x60 CACHE STRING "MADCTL in row-major mode: orientation and colour order")
        set(LCD_PIXEL_BITS 12 CACHE STRING "Bits per pixel on the LCD bus: 16 or 12")
    else()
        message(FATAL_ERROR "PicoPocket LCD target supports pico, pico2 or pimoroni_pico_plus2_rp2350")
    endif()
    set(DVICONFIG "dviConfig_PicoDVISock" CACHE STRING "Select a default pin configuration from common_dvi_pin_configs.h")
    set(LED_GPIO_PIN "-1" CACHE STRING "Select the GPIO pin for LED") # no heartbeat on this handheld
    set(FRENS_INACTIVE_LED_PIN 22 CACHE STRING "Active-low user LED, kept off (-1 = none)")
    set(SD_SPI "spi1" CACHE STRING "Select the SPI bus for SD card")
    set(SD_SCK "10" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "11" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "12" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_CS "13" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "-1" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "-1" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
    set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
    set(NES_LAT_1 "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c0" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(UART_ENABLED 1 CACHE STRING "Enable UART output") # GPIO0 TX, GPIO1 RX, exposed on expansion connector
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output")
    # Shared legacy driver still compiles, but is never set up on this board.
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(ENABLE_PIO_USB 0 CACHE BOOL "Enable PIO USB support")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    # ST7789 LCD (drivers/ili9341 with LCD_ST7789, through the drivers/pico_lcd display backend)
    set(FRENS_LCD 1 CACHE BOOL "SPI LCD instead of HDMI (drivers/pico_lcd)")
    set(LCD_ST7789 1 CACHE BOOL "The LCD is an ST7789")
    set(FRENS_LCD_ALLOW_NO_I2S 1 CACHE BOOL "LCD build without an I2S DAC: PWM speaker, or silence") # onboard PWM speaker, or silence when disabled
    set(LCD_SPI "spi0" CACHE STRING "SPI bus of the LCD")
    set(LCD_PIN_SCK 18 CACHE STRING "LCD SPI clock")
    set(LCD_PIN_MOSI 19 CACHE STRING "LCD SPI MOSI")
    set(LCD_PIN_MISO -1 CACHE STRING "LCD SPI MISO (-1 = none)")
    set(LCD_PIN_CS 21 CACHE STRING "LCD chip select")
    set(LCD_PIN_DC 17 CACHE STRING "LCD data/command")
    set(LCD_PIN_RST 20 CACHE STRING "LCD reset (-1 = none)")
    set(LCD_PIN_BL 16 CACHE STRING "LCD backlight (-1 = none)")
    set(LCD_PIN_HOLD_HIGH -1 CACHE STRING "Chip select of another device on the LCD's SPI bus, held high (-1 = none)")
    set(LCD_SPI_MAX_HZ 64000000 CACHE STRING "Highest ST7789 SPI write clock")
    set(LCD_FLIP_X 0 CACHE BOOL "Reverse logical screen columns")
    set(LCD_FLIP_Y 1 CACHE BOOL "Reverse logical screen rows")
    set(LCD_INVERT_COLORS OFF CACHE BOOL "Default of the Invert Colors setting (ON: PicoPocket 2-inch panel)")
    # Buttons to ground with internal pull-ups (drivers: FRENS_GPIO_GAMEPAD)
    set(FRENS_GPIO_GAMEPAD 1 CACHE BOOL "Buttons wired to GPIO pins")
    set(FRENS_PAD_RIGHT 2 CACHE STRING "GPIO of the Right button")
    set(FRENS_PAD_LEFT 3 CACHE STRING "GPIO of the Left button")
    set(FRENS_PAD_UP 4 CACHE STRING "GPIO of the Up button")
    set(FRENS_PAD_DOWN 5 CACHE STRING "GPIO of the Down button")
    set(FRENS_PAD_B 6 CACHE STRING "GPIO of the B button")
    set(FRENS_PAD_A 7 CACHE STRING "GPIO of the A button")
    set(FRENS_PAD_SELECT 9 CACHE STRING "GPIO of the Select button") # X, top left
    set(FRENS_PAD_START 8 CACHE STRING "GPIO of the Start button")   # Y, top right
    set(PICOPOCKET_PWM_AUDIO ON CACHE BOOL "Enable GP15 speaker output")
    if (PICOPOCKET_PWM_AUDIO)
        set(PWM_AUDIO_PIN_L 15 CACHE STRING "GPIO of the left PWM audio channel, -1 = no PWM audio")
        set(PWM_AUDIO_PIN_R -1 CACHE STRING "GPIO of the right PWM audio channel")
    endif()
elseif ( HW_CONFIG EQUAL 21 )
    # --------------------------------------------------------------------
    # Waveshare Pico-ResTouch-LCD-2.8 with a Raspberry Pi Pico (RP2040). A 320x240 ST7789 SPI LCD
    # with MISO (the panel can be read), an XPT2046 touch controller (not used) and a microSD card
    # slot; no audio. The RP2040 LCD back-end (drivers/pico_lcd/lcd_lines.c) sends the app's lines
    # to the panel as they come.
    #   LCD     : SPI1 SCK 10, MOSI 11, MISO 12, CS 9, DC 8, RESET 15, backlight 13.
    #   Touch   : CS 16, held high; IRQ 17.
    #   SD card : CS 22. With the board's jumpers on A (SPI) the card is on the LCD's bus, which
    #             is then handed over for every disk access; on B (SDIO) on SCK 5, MOSI 18,
    #             MISO 19 through PIO SPI. A is tried first, then B.
    #   UART    : TX 0, RX 1.
    # RP2040 only: bld.sh refuses -2 and -r.
    # --------------------------------------------------------------------
    set(DVICONFIG "dviConfig_PicoDVISock" CACHE STRING "Select a default pin configuration from common_dvi_pin_configs.h") # not used
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED") # use 0 for onboard LED (PICO/PICO_W)
    set(SD_SPI "spi1" CACHE STRING "Select the SPI bus for SD card")
    set(SD_SCK "10" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "11" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "12" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_CS "22" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(SD_ALT_SCK "5" CACHE STRING "SD card clock when the card is not found on SD_SCK (-1 = none)")
    set(SD_ALT_MOSI "18" CACHE STRING "SD card MOSI when the card is not found on SD_SCK")
    set(SD_ALT_MISO "19" CACHE STRING "SD card MISO when the card is not found on SD_SCK")
    set(SD_ALT_CS "22" CACHE STRING "SD card chip select when the card is not found on SD_SCK")
    set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "-1" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "-1" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
    set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
    set(NES_LAT_1 "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c0" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(UART_ENABLED 1 CACHE STRING "Enable UART output") # GPIO0 TX, GPIO1 RX
    set(USE_I2S_AUDIO 0 CACHE STRING "Enable I2S audio output")
    set(PICO_AUDIO_I2S_DATA_PIN -1 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE -1 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    # ST7789 LCD (drivers/ili9341 with LCD_ST7789, through the RP2040 line engine of drivers/pico_lcd)
    set(FRENS_LCD 1 CACHE BOOL "SPI LCD instead of HDMI (drivers/pico_lcd)")
    set(LCD_ST7789 1 CACHE BOOL "The LCD is an ST7789")
    set(LCD_ST7789_WAVESHARE 1 CACHE BOOL "Waveshare's init values for the ST7789")
    set(FRENS_LCD_ALLOW_NO_I2S 1 CACHE BOOL "LCD build without an I2S DAC: PWM speaker, or silence") # no audio on this board
    set(LCD_SPI "spi1" CACHE STRING "SPI bus of the LCD")
    set(LCD_PIN_SCK 10 CACHE STRING "LCD SPI clock")
    set(LCD_PIN_MOSI 11 CACHE STRING "LCD SPI MOSI")
    set(LCD_PIN_MISO 12 CACHE STRING "LCD SPI MISO (-1 = none)")
    set(LCD_PIN_CS 9 CACHE STRING "LCD chip select")
    set(LCD_PIN_DC 8 CACHE STRING "LCD data/command")
    set(LCD_PIN_RST 15 CACHE STRING "LCD reset (-1 = none)")
    set(LCD_PIN_BL 13 CACHE STRING "LCD backlight (-1 = none)")
    set(LCD_PIN_HOLD_HIGH 16 CACHE STRING "Chip select of another device on the LCD's SPI bus, held high (-1 = none)") # touch controller
    set(LCD_SPI_MAX_HZ 64000000 CACHE STRING "Highest ST7789 SPI write clock")
    set(LCD_FLIP_X 0 CACHE BOOL "Reverse logical screen columns") # not used in row-major mode
    set(LCD_FLIP_Y 0 CACHE BOOL "Reverse logical screen rows")    # not used in row-major mode
    set(LCD_INVERT_COLORS OFF CACHE BOOL "Default of the Invert Colors setting")
    set(LCD_ROW_MAJOR 1 CACHE BOOL "Address the panel in landscape rows (RP2040 line engine)")
    set(LCD_MADCTL 0xA0 CACHE STRING "MADCTL in row-major mode: orientation and colour order")
    set(LCD_PIXEL_BITS 12 CACHE STRING "Bits per pixel on the LCD bus: 16 or 12")
    # The panel's scan line when a frame starts (phase lock): where the tear seam lies. 25 puts it
    # outside the picture on this panel (judged on the board; 20 and 30 leave it in a lower corner).
    set(LCD_LINES_SCAN_TARGET 25 CACHE STRING "ST7789 scan line at the start of a frame")
elseif ( HW_CONFIG EQUAL 22 )
    # --------------------------------------------------------------------
    # Waveshare Pico-Eval-Board with a Raspberry Pi Pico (RP2040). A 3.5" 480x320 ILI9488 LCD on a
    # 16-bit parallel bus behind a shift-register bridge (two 74HC4094, a 74HC4040 that writes every
    # 16 clocks): write-only, 16 clocks a pixel. The RP2040 LCD back-end (drivers/pico_lcd/
    # lcd_lines.c on drivers/ili9488) shows the 320x240 picture in the middle; the bridge needs
    # 23.6 ms for a 256x240 frame, so the panel shows 30 frames a second while the game runs at 60.
    #   LCD     : SCK 10, MOSI 11 (clocked by a PIO state machine at 42 MHz, 12 mA), CS 9, DC 8,
    #             RESET 15, backlight 13.
    #   Touch   : XPT2046, CS 16 held high; IRQ 17 (not used). MISO 12 is the touch controller's.
    #   SD card : SDIO slot used in SPI mode: SCK 5, MOSI 18, MISO 19, CS 22 (PIO SPI, as HW_CONFIG 1).
    #   Audio   : PCM5101A I2S DAC: DIN 3, BCK 27, LRCK 28; the headphone jack.
    #   UART    : TX 0, RX 1, through the board's CP2102N USB-UART. The Pico's own USB is free for a
    #             controller.
    #   Other   : KEY1 2, WS2812B 4, ICM-20948 on I2C 6/7, buzzer 14, light sensor 26 (not used).
    #             No free GPIOs: no NES/SNES/Wii controller port.
    # RP2040 only: bld.sh refuses -2 and -r.
    # --------------------------------------------------------------------
    set(DVICONFIG "dviConfig_PicoDVISock" CACHE STRING "Select a default pin configuration from common_dvi_pin_configs.h") # not used
    set(LED_GPIO_PIN "0" CACHE STRING "Select the GPIO pin for LED") # use 0 for onboard LED (PICO/PICO_W)
    set(SD_SPI "spi0" CACHE STRING "Select the SPI bus for SD card")
    set(SD_SCK "5" CACHE STRING "Specify de Clock GPIO pin for the SD card")
    set(SD_MOSI "18" CACHE STRING "Select the Master Out Slave In GPIO pin for the SD card")
    set(SD_MISO "19" CACHE STRING "Select the Master In Slave Out GPIO pin for the SD card")
    set(SD_CS "22" CACHE STRING "Specify the Chip Select GPIO pin for the SD card")
    set(NES_CLK "-1" CACHE STRING "Select the Clock GPIO pin for NES controller")
    set(NES_DATA "-1" CACHE STRING "Select the Data GPIO pin for NES controller")
    set(NES_LAT "-1" CACHE STRING "Select the Latch GPIO pin for NES controller")
    set(NES_PIO "pio1" CACHE STRING "Select the PIO for NES controller")
    set(NES_CLK_1 "-1" CACHE STRING "Select the Clock GPIO pin for second NES controller")
    set(NES_DATA_1 "-1" CACHE STRING "Select the Data GPIO pin for second NES controller")
    set(NES_LAT_1 "-1" CACHE STRING "Select the Latch GPIO pin for second NES controller")
    set(NES_PIO_1 "pio1" CACHE STRING "Select the PIO for second NES controller")
    set(WII_SDA "-1" CACHE STRING "Select the SDA GPIO pin for Wii Classic controller")
    set(WII_SCL "-1" CACHE STRING "Select the SCL GPIO pin for Wii Classic controller")
    set(WIIPAD_I2C "i2c1" CACHE STRING "Select the I2C bus for Wii Classic controller")
    set(UART_ENABLED 1 CACHE STRING "Enable UART output") # GPIO0 TX, GPIO1 RX
    set(USE_I2S_AUDIO "PICO_AUDIO_I2S_DRIVER_PCM5000A" CACHE STRING "Enable I2S audio output")
    set(PICO_AUDIO_I2S_DATA_PIN 3 CACHE STRING "Select the GPIO pin for I2S data")
    set(PICO_AUDIO_I2S_CLOCK_PIN_BASE 27 CACHE STRING "Select the GPIO pin for I2S clock")
    set(PICO_AUDIO_I2S_PIO 1 CACHE STRING "Select the PIO for I2S audio output")
    set(PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED 0 CACHE STRING "Set to 1 if the I2S clock pins are swapped")
    set(PICO_AUDIO_I2S_RESET_PIN -1 CACHE STRING "Select the GPIO pin for I2S reset")
    set(PIO_USB_USE_PIO 2 CACHE BOOL "Select the PIO used for PIO-USB")
    set(PIO_DP_PLUS_PIN -1 CACHE STRING "PIO USB DP pin.")
    # ILI9488 behind the bridge (drivers/ili9488, through the RP2040 line engine of drivers/pico_lcd)
    set(FRENS_LCD 1 CACHE BOOL "SPI LCD instead of HDMI (drivers/pico_lcd)")
    set(LCD_ST7789 0 CACHE BOOL "The LCD is an ST7789")
    set(LCD_ILI9488_SR 1 CACHE BOOL "The LCD is the Pico-Eval-Board's ILI9488 behind a shift-register bridge")
    set(LCD_ST7789_WAVESHARE 0 CACHE BOOL "Waveshare's init values for the ST7789")
    set(FRENS_LCD_ALLOW_NO_I2S 0 CACHE BOOL "LCD build without an I2S DAC: PWM speaker, or silence")
    set(LCD_SPI "spi1" CACHE STRING "SPI bus of the LCD") # not used: the PIO drives the bridge
    set(LCD_PIN_SCK 10 CACHE STRING "LCD SPI clock")
    set(LCD_PIN_MOSI 11 CACHE STRING "LCD SPI MOSI")
    set(LCD_PIN_MISO -1 CACHE STRING "LCD SPI MISO (-1 = none)")
    set(LCD_PIN_CS 9 CACHE STRING "LCD chip select")
    set(LCD_PIN_DC 8 CACHE STRING "LCD data/command")
    set(LCD_PIN_RST 15 CACHE STRING "LCD reset (-1 = none)")
    set(LCD_PIN_BL 13 CACHE STRING "LCD backlight (-1 = none)")
    set(LCD_PIN_HOLD_HIGH 16 CACHE STRING "Chip select of another device on the LCD's SPI bus, held high (-1 = none)") # touch controller
    # The bridge's bit clock: at 252 MHz 3 + 3 cycles (each half at least 11.5 ns; 8 ns fails)
    set(LCD_SPI_MAX_HZ 42000000 CACHE STRING "Highest LCD bit clock")
    set(LCD_ROW_MAJOR 1 CACHE BOOL "Address the panel in landscape rows (RP2040 line engine)")
    set(LCD_MADCTL 0x28 CACHE STRING "MADCTL in row-major mode: orientation and colour order") # Waveshare's landscape
    set(LCD_PIXEL_BITS 16 CACHE STRING "Bits per pixel on the LCD bus: 16 or 12")
endif ( )
if ( NOT DEFINED FLASH_RESERVED_TOP )
    set(FLASH_RESERVED_TOP 0 CACHE STRING "Bytes at the end of flash that ROMs must not overwrite")
endif()
if ( NOT DEFINED PWM_AUDIO_PIN_L )
    set(PWM_AUDIO_PIN_L -1 CACHE STRING "GPIO of the left PWM audio channel, -1 = no PWM audio")
    set(PWM_AUDIO_PIN_R -1 CACHE STRING "GPIO of the right PWM audio channel")
endif()
if ( NOT DEFINED PWM_AUDIO_SMPS_PIN )
    set(PWM_AUDIO_SMPS_PIN -1 CACHE STRING "GPIO driven high to put the SMPS in PWM mode, -1 = none")
endif()
# --------------------------------------------------------------------
if (NOT DEFINED ENABLE_VU_METER)
    set(ENABLE_VU_METER 0 CACHE BOOL "Enable VU meter (fruitjam NeoPixel leds)")
endif()
# DS3231 real-time clock on I2C (rtc.h, drivers/ds3231). Off unless a board block turns it on.
# Note for a new board: the clock must have its bus to itself during a transfer. Boards with
# PICO_AUDIO_I2S_INTERRUPT_IS_BUTTON=1 do I2C in the DAC button interrupt, which can cut in.
if (NOT DEFINED ENABLE_RTC)
    set(ENABLE_RTC 0 CACHE BOOL "DS3231 real-time clock (Adafruit DS3231 Precision RTC FeatherWing)")
endif()
if (NOT DEFINED RTC_I2C)
    set(RTC_I2C "i2c0" CACHE STRING "Select the I2C bus for the real-time clock")
    set(RTC_SDA "-1" CACHE STRING "Select the SDA GPIO pin for the real-time clock")
    set(RTC_SCL "-1" CACHE STRING "Select the SCL GPIO pin for the real-time clock")
endif()
if ( NOT DEFINED PICO_AUDIO_I2S_INTERRUPT_PIN )
    set(PICO_AUDIO_I2S_INTERRUPT_PIN -1 CACHE STRING "Select the GPIO pin for I2S interrupt")
endif()
if ( NOT DEFINED PICO_AUDIO_I2S_INTERRUPT_IS_BUTTON )
    set(PICO_AUDIO_I2S_INTERRUPT_IS_BUTTON 0 CACHE STRING "Set to 1 if the I2S interrupt pin is a button")
endif()
if (NOT DEFINED GPIOHSTXD0)
    set(GPIOHSTXD0 0 CACHE STRING "HSTX D0 pin")
    set(GPIOHSTXD1 0 CACHE STRING "HSTX D1 pin")
    set(GPIOHSTXD2 0 CACHE STRING "HSTX D2 pin")
    set(GPIOHSTXCK 0 CACHE STRING "HSTX CK pin")
    set(GPIOHSTXINVERTED 0 CACHE STRING "Set to 1 if HSTX pins are inverted: D- = D+ - 1, not inverted (default): D- = D+ + 1")
endif()

if (NOT DEFINED ENABLE_PIO_USB )
    set(ENABLE_PIO_USB 0 CACHE BOOL "Enable PIO USB support")
endif()
# The USB host's 5V switch, for FrensHelpers.cpp. Not TinyUSB's PICO_DEFAULT_PIO_USB_VBUSEN_PIN:
# TinyUSB 0.18.0's generic bsp board.h defaults that to GPIO 22 on every board.
if (NOT DEFINED PIO_USB_VBUSEN_PIN)
    set(PIO_USB_VBUSEN_PIN -1 CACHE STRING "PIO USB host 5V enable pin")
endif()
if (ENABLE_PIO_USB EQUAL 1)
    add_compile_definitions(FRENS_PIO_USB_VBUSEN_PIN=${PIO_USB_VBUSEN_PIN})
endif()
# Default PSRAM chip select pin. (RP2350 only)
# The emulator will try to detect if PSRAM is present. If so it will use it for loading roms.
# otherwise it will use flash memory to load roms.
if ( NOT DEFINED PSRAM_CS_PIN )
    # Pimoroni Pico Plus 2
    # Adafruit Metro RP2350
    set(PSRAM_CS_PIN 47 CACHE STRING "Select the GPIO pin for PSRAM chip select")
endif()
if ( NOT DEFINED WIIPAD_DELAYED_START )
    set(WIIPAD_DELAYED_START 0 CACHE BOOL "Set to 1 to enable delayed start for Wii Classic controller")
endif()
# SPI LCD instead of HDMI (HW_CONFIG 19). Off on every other board.
if ( NOT DEFINED FRENS_LCD )
    set(FRENS_LCD 0 CACHE BOOL "SPI LCD instead of HDMI (drivers/pico_lcd)")
endif()
if ( NOT DEFINED FRENS_USB_CDC_STDIO )
    set(FRENS_USB_CDC_STDIO 0 CACHE BOOL "stdio over USB CDC on the native USB port")
endif()
# --------------------------------------------------------------------
message("Hardware configuration: ${HW_CONFIG}")
message("Pico SDK board type   : ${PICO_BOARD}")
message("Tinyusb board type    : ${BOARD}")
#message("Using board header dir: ${PICO_BOARD_HEADER_DIRS}")  

if ( ENABLE_PIO_USB EQUAL 1 )
    message("PIO USB enabled, using PIO USB driver.")
    if ( PIO_DP_PLUS_PIN EQUAL -1 )
        message("PIO USB DP+           : From board config -> ${BOARD}")
    else()
        message("PIO USB DP+           : ${PIO_DP_PLUS_PIN}")
    endif()
    message("PIO USB PIO           : pio${PIO_USB_USE_PIO}")
    message("PIO USB path          : ${PICO_PIO_USB_PATH}")
else()
    message("PIO USB is disabled, using default USB driver.")
endif()
message("HDMI board type       : ${DVICONFIG}")
message("SD card CS            : ${SD_CS}")
message("SD card SCK           : ${SD_SCK}")
message("SD card MOSI          : ${SD_MOSI}")
message("SD card MISO          : ${SD_MISO}")
message("SD card SPI           : ${SD_SPI}")
message("NES controller 0 CLK  : ${NES_CLK}")
message("NES controller 0 DATA : ${NES_DATA}")
message("NES controller 0 LAT  : ${NES_LAT}")
message("NES controller 0 PIO  : ${NES_PIO}")
message("NES controller 1 CLK  : ${NES_CLK_1}")
message("NES controller 1 DATA : ${NES_DATA_1}")
message("NES controller 1 LAT  : ${NES_LAT_1}")
message("NES controller 1 PIO  : ${NES_PIO_1}")
message("Wii controller SDA    : ${WII_SDA}")
message("Wii controller SCL    : ${WII_SCL}")
message("Wii controller I2C    : ${WIIPAD_I2C}")
message("LED pin               : ${LED_GPIO_PIN}")
message("UART output enabled   : ${UART_ENABLED}")
message("I2S Audio enabled     : ${USE_I2S_AUDIO}")
message("I2S audio data pin    : ${PICO_AUDIO_I2S_DATA_PIN}")
message("I2S audio clock pin   : ${PICO_AUDIO_I2S_CLOCK_PIN_BASE}")
message("I2S audio PIO         : ${PICO_AUDIO_I2S_PIO}")
message("I2S audio clock swap  : ${PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED}")
message("I2S audio reset pin   : ${PICO_AUDIO_I2S_RESET_PIN}")
message("PSRAM chip select pin : ${PSRAM_CS_PIN}")
if ( NOT GPIOHSTXD0 EQUAL 0 )
    message("Using HSTX for display output on RP2350, note RP2040 still uses PicoDVI")
    message("HSTX D0+ pin           : ${GPIOHSTXD0}")
    message("HSTX D1+ pin           : ${GPIOHSTXD1}")
    message("HSTX D2+ pin           : ${GPIOHSTXD2}")
    message("HSTX CK+ pin           : ${GPIOHSTXCK}")
    message("HSTX Inverted         : ${GPIOHSTXINVERTED}")
elseif ( FRENS_LCD )
    message("Using an SPI LCD for display output (drivers/pico_lcd)")
    message("LCD SPI               : ${LCD_SPI} SCK ${LCD_PIN_SCK} MOSI ${LCD_PIN_MOSI} MISO ${LCD_PIN_MISO}")
    message("LCD CS / DC / RST / BL: ${LCD_PIN_CS} / ${LCD_PIN_DC} / ${LCD_PIN_RST} / ${LCD_PIN_BL}")
    message("LCD SPI max clock     : ${LCD_SPI_MAX_HZ}")
else()
    if ( FORCE_DVI EQUAL 0)
        message("HSTX is not enabled, using default display output.")
    else()
        message("DVI output is forced, HSTX ignored.")
    endif()
endif()
if ( FRENS_USB_CDC_STDIO )
    message("Console               : USB CDC on the native USB port")
endif()
if ( DEFINED PICO_DEFAULT_UART_TX_PIN )
    message("Default UART TX pin   : ${PICO_DEFAULT_UART_TX_PIN}")
endif()
if ( DEFINED PICO_DEFAULT_UART_RX_PIN )
    message("Default UART RX pin   : ${PICO_DEFAULT_UART_RX_PIN}")
endif()
