/*
 * The MIT License (MIT)
 *
 * Copyright (c) 2019 Ha Thach (tinyusb.org)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 *
 */

#ifndef TUSB_CONFIG_H_
#define TUSB_CONFIG_H_

#ifdef __cplusplus
 extern "C" {
#endif

//--------------------------------------------------------------------+
// Board Specific Configuration
//--------------------------------------------------------------------+

// RHPort number used for device can be defined by board.mk, default to port 0
#ifndef BOARD_TUD_RHPORT
#define BOARD_TUD_RHPORT      0
#endif

// RHPort max operational speed can defined by board.mk
#ifndef BOARD_TUD_MAX_SPEED
#define BOARD_TUD_MAX_SPEED   OPT_MODE_DEFAULT_SPEED
#endif

// RHPort number used for host can be defined by board.mk, default to port 1
// RHPort number used for host can be defined by board.mk
// PIO-USB lives on RHPort 1, native USB on RHPort 0
#ifndef BOARD_TUH_RHPORT
  #if CFG_TUH_RPI_PIO_USB
    #define BOARD_TUH_RHPORT  1
  #else
    #define BOARD_TUH_RHPORT  0
  #endif
#endif

// RHPort max operational speed can defined by board.mk
#ifndef BOARD_TUH_MAX_SPEED
#define BOARD_TUH_MAX_SPEED   OPT_MODE_DEFAULT_SPEED
#endif

//--------------------------------------------------------------------
// COMMON CONFIGURATION
//--------------------------------------------------------------------

// defined by compiler flags for flexibility
#ifndef CFG_TUSB_MCU
#error CFG_TUSB_MCU must be defined
#endif

#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS           OPT_OS_NONE
#endif

#ifndef CFG_TUSB_DEBUG
#define CFG_TUSB_DEBUG        0
#endif

// Device stack. Off unless USB drive mode is built in (FRENS_USB_MSC, set by
// the top-level CMakeLists for RP2350 builds). Even when it is on, the stack is
// only brought up by Frens::usbMscBegin() while the user is on the USB drive
// screen; it is torn down again on the way out.
#ifndef FRENS_USB_MSC
#define FRENS_USB_MSC 0
#endif
// The console on a USB CDC port of the native USB connector (BoardConfigs.cmake, HW_CONFIG 19:
// GPIO 44 is a button there, so no UART). The device stack then runs from boot, pumped by the
// SDK's stdio_usb in a low-priority interrupt, and USB drive mode adds a mass storage interface
// by re-enumerating (usb_descriptors.c). Needs PIO USB for the host side.
#ifndef FRENS_USB_CDC_STDIO
#define FRENS_USB_CDC_STDIO 0
#endif

#define CFG_TUD_ENABLED       (FRENS_USB_MSC || FRENS_USB_CDC_STDIO)
#define CFG_TUD_MAX_SPEED     BOARD_TUD_MAX_SPEED

// Enable Host stack, Default is max speed that hardware controller could support with on-chip PHY
#define CFG_TUH_ENABLED       1
#define CFG_TUH_MAX_SPEED     BOARD_TUH_MAX_SPEED

// Use pico-pio-usb as host controller for raspberry rp2040
#ifndef CFG_TUH_RPI_PIO_USB
#define CFG_TUH_RPI_PIO_USB   0 
#endif
// Without PIO USB the host owns RHPort 0. Pin it to host mode only when USB
// drive mode is not built in: with FRENS_USB_MSC that port changes role at
// runtime (tuh_deinit -> tud_init and back), so it must not be nailed down here.
#if !CFG_TUH_RPI_PIO_USB && !FRENS_USB_MSC
#define CFG_TUSB_RHPORT0_MODE OPT_MODE_HOST
#endif
// An RP2040 LCD board (HW_CONFIG 21) may still take the console there for bring-up builds: it
// then has no USB host at all (Frens::initAll does not start one).
#if FRENS_USB_CDC_STDIO && !CFG_TUH_RPI_PIO_USB && !FRENS_LCD
#error "FRENS_USB_CDC_STDIO needs the USB host on PIO USB: the native port is the console"
#endif

/* USB DMA on some MCUs can only access a specific SRAM region with restriction on alignment.
 * Tinyusb use follows macros to declare transferring memory so that they can be put
 * into those specific section.
 * e.g
 * - CFG_TUSB_MEM SECTION : __attribute__ (( section(".usb_ram") ))
 * - CFG_TUSB_MEM_ALIGN   : __attribute__ ((aligned(4)))
 */
#ifndef CFG_TUD_MEM_SECTION
#define CFG_TUD_MEM_SECTION
#endif

#ifndef CFG_TUD_MEM_ALIGN
#define CFG_TUD_MEM_ALIGN        __attribute__ ((aligned(4)))
#endif

//--------------------------------------------------------------------
// DEVICE CONFIGURATION
//--------------------------------------------------------------------

#ifndef CFG_TUD_ENDPOINT0_SIZE
#define CFG_TUD_ENDPOINT0_SIZE    64
#endif

//------------- CLASS -------------//
#if FRENS_USB_CDC_STDIO
// The console, and the SD card while USB drive mode is on.
#define CFG_TUD_CDC              1
#define CFG_TUD_MSC              FRENS_USB_MSC
#define CFG_TUD_CDC_RX_BUFSIZE   256
#define CFG_TUD_CDC_TX_BUFSIZE   1024
#define CFG_TUD_CDC_EP_BUFSIZE   64
#define CFG_TUD_MSC_EP_BUFSIZE   512
#elif FRENS_USB_MSC
// USB drive mode is a mass storage device and nothing else. CDC has to be off:
// it was harmless while CFG_TUD_ENABLED was 0, but with the device stack live
// it would add a second interface to the configuration descriptor.
#define CFG_TUD_CDC              0
#define CFG_TUD_MSC              1
// 512 bytes is one SD sector. tud_task() is pumped in a tight loop by the USB
// drive screen rather than once per frame, so a bigger endpoint buffer would
// only cost .bss without buying throughput.
#define CFG_TUD_MSC_EP_BUFSIZE   512
#else
#define CFG_TUD_CDC              1

// CDC FIFO size of TX and RX
#define CFG_TUD_CDC_RX_BUFSIZE   (TUD_OPT_HIGH_SPEED ? 512 : 64)
#define CFG_TUD_CDC_TX_BUFSIZE   (TUD_OPT_HIGH_SPEED ? 512 : 64)

// CDC Endpoint transfer buffer size, more is faster
#define CFG_TUD_CDC_EP_BUFSIZE   (TUD_OPT_HIGH_SPEED ? 512 : 64)
#endif

//--------------------------------------------------------------------
// HOST CONFIGURATION
//--------------------------------------------------------------------

// Size of buffer to hold descriptors and other data used for enumeration
#define CFG_TUH_ENUMERATION_BUFSIZE 256

#ifndef CFG_TUH_MEM_SECTION
#define CFG_TUH_MEM_SECTION
#endif

#ifndef CFG_TUH_MEM_ALIGN
#define CFG_TUH_MEM_ALIGN           __attribute__ ((aligned(4)))
#endif

#define CFG_TUH_HUB                 1
// max device support (excluding hub device)
#define CFG_TUH_DEVICE_MAX          (CFG_TUH_HUB ? 4 : 1) // hub typically has 4 ports

#define CFG_TUH_HID                 (3*CFG_TUH_DEVICE_MAX)
#define CFG_TUH_HID_EPIN_BUFSIZE    64
#define CFG_TUH_HID_EPOUT_BUFSIZE   64

#define CFG_TUH_XINPUT 1

#ifdef __cplusplus
 }
#endif

#endif
