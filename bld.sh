:
# Generic build script for the project
#
cd `dirname $0`/.. || exit 1
# APP=piconesPlus
# PROJECT="pico-InfoNESPlus"
[ -f CMakeLists.txt ] || { echo "CMakeLists.txt not found"; exit 1; }
# find string set(projectname in CMakeLists.txt
PROJECT=`grep -m 1 "set(projectname" CMakeLists.txt | cut -f2 -d"(" | cut -f2 -d" " | cut -f1 -d")"`
# exit if the project name is not found
[ -z "$PROJECT" ] && { echo "Project name not found"; exit 1; }	
APP=${PROJECT}
function usage() {
	echo "Build script for the ${PROJECT} project"
	echo  ""
	echo "Usage: $0 [-d] [-2 | -r] [-w] [-u] [-m] [-D] [-e] [-b] [-t path to toolchain] [ -p nprocessors] [-c <hwconfig>]"
	echo "Options:"
	echo "  -d: build in DEBUG configuration"
	echo "  -2: build for Pico 2 board (RP2350)"
	echo "  -r: build for Pico 2 board (RP2350) with riscv core"
	echo "  -u: (RP2350 only, must also use -2) enable PIO USB support (RP2350 only) disabled by default except for HWCONFIG 7, 8, 9, 14, 18 and 19."
	echo "  -w: build for Pico_w or Pico2_w"
	echo "  -b: (RP2350 only, must also use -2) build for the resident emuLoader bootloader (passes -DBUILD_FOR_BOOTLOADER=ON;"
	echo "      relinks the image to the application partition at 0x10080000 instead of 0x10000000)."
	echo "      Copies the resulting UF2 to releases_bl instead of releases."
	echo "  -t <path to riscv toolchain>: only needed for riscv, specify the path to the riscv toolchain bin folder"
	echo "     Default is \$PICO_SDK_PATH/toolchain/RISCV_RPI_2_0_0_2/bin"
	echo "  -p <nprocessors>: specify the number of processors to use for the build"
	echo "  -D Force DVI over HSTX."
	echo "  -c <hwconfig>: specify the hardware configuration"
	echo "     1: Pimoroni Pico DV Demo Base (Default)"
	echo "     2: Breadboard with Adafruit AdaFruit DVI Breakout Board and AdaFruit MicroSD card breakout board"
	echo "        Custom pcb"
	echo "     3: Adafruit Feather RP2040 DVI"
	echo "     4: Waveshare RP2040-PiZero"
	echo "     5: Adafruit Metro RP2350"
	echo "     6: Waveshare RP2040-Zero/RP2350-Zero with custom PCB"
	echo "     7: WaveShare RP2350-PiZero - PIO USB enabled,  -u implied."
	echo "     8: Adafruit Fruit Jam - PIO USB enabled, -u implied."
	echo "     9: WaveShare RP2350-USBA - PIO USB enabled, -u implied."
	echo "     10: Spotpear HDMI board. https://spotpear.com/index/product/detail/id/1207.html"
	echo "     11: RP2350-USB-A - OLD config with different SD pins. Deprecated, do not use."
	echo "     12: Murmulator M1"
	echo "     13: Murmulator M2 (rp2350 only)"
	echo "     14: Adafruit Feather RP2350 with TLV320DAC3100 I2S DAC and sdcard breakout board and PIO USB."
	echo "     15: Olimex RP2040-PICO-PC with a Pico 2 (rp2350 only)"
	echo "     16: Waveshare RP2350-PiZero (z0p2): PicoDVI video on GPIO32-39, I2S audio, USB keyboard (rp2350 only)"
	echo "     17: Pico Computer 3 (PC3): HSTX video, I2S audio, USB hub (rp2350 only)"
	echo "     18: Waveshare RP2350-PiZero on a PCB designed by Liu Szuping: HSTX video, I2S audio, BlueRetro - PIO USB enabled, -u implied."
	echo "     19: Adafruit Fruit Jam with the Fruit Jam Touch Deck 2.8\" (ILI9341 LCD). Console over USB - PIO USB enabled, -u implied."
	echo "     20: PicoPocket and PicoPocket Royale handhelds: ST7789 LCD, GPIO buttons, PWM speaker (rp2040, or rp2350 arm with -2)"
	echo "     21: Waveshare Pico-ResTouch-LCD-2.8 with a Raspberry Pi Pico: ST7789 LCD, no audio (rp2040 only)"
	echo "     22: Waveshare Pico-Eval-Board with a Raspberry Pi Pico: 3.5\" ILI9488 LCD, I2S audio (rp2040 only)"
	echo "  -m: Run cmake only, do not build the project"
	echo "  -e: use the pico-extras based I2S audio driver (default: legacy custom driver)"
	echo "  -h: display this help"
	echo ""
	echo "To install the RISC-V toolchain:"
	echo " - Raspberry Pi: https://github.com/raspberrypi/pico-sdk-tools/releases/download/v2.0.0-5/riscv-toolchain-14-aarch64-lin.tar.gz"
	echo " - X86/64 Linux: https://github.com/raspberrypi/pico-sdk-tools/releases/download/v2.0.0-5/riscv-toolchain-14-x86_64-lin.tar.gz"
	echo "and extract it to \$PICO_SDK_PATH/toolchain/RISCV_RPI_2_0_0_2"	
	echo ""
	echo "Example riscv toolchain install for Raspberry Pi OS:"
	echo ""
	echo -e "\tcd"
	echo -e "\tsudo apt-get install wget"
	echo -e "\twget https://github.com/raspberrypi/pico-sdk-tools/releases/download/v2.0.0-5/riscv-toolchain-14-aarch64-lin.tar.gz"
	echo -e "\tmkdir -p \$PICO_SDK_PATH/toolchain/RISCV_RPI_2_0_0_2"
	echo -e "\ttar -xzvf riscv-toolchain-14-aarch64-lin.tar.gz -C \$PICO_SDK_PATH/toolchain/RISCV_RPI_2_0_0_2"
	echo ""
	echo "To build for riscv:"
	echo ""
	echo -e "\t./bld.sh -c <hwconfig> -r -t \$PICO_SDK_PATH/toolchain/RISCV_RPI_2_0_0_2/bin"
	echo ""
	echo "Note: All .uf2 files are copied to the releases folder, except for the bootloader (-b) build which is copied to releases_bl"
} 
NPROC=$(nproc)
BUILDPROC=$NPROC
PICO_BOARD=pico
PICO_PLATFORM=rp2040
BUILD=Release
HWCONFIG=1
UF2="${APP}PimoroniDV.uf2"
# check if var PICO_SDK is set and points to the SDK
if [ -z "$PICO_SDK_PATH" ] ; then
	echo "PICO_SDK_PATH not set. Please set the PICO_SDK_PATH environment variable to the location of the Pico SDK"
	exit 1
fi
# check if the SDK is present
if [ ! -d "$PICO_SDK_PATH" ] ; then
	echo "Pico SDK not found. Please set the PICO_SDK_PATH environment variable to the location of the Pico SDK"
	exit 1
fi
SDKVERSION=`cat $PICO_SDK_PATH/pico_sdk_version.cmake | grep "set(PICO_SDK_VERSION_MAJOR" | cut -f2  -d\( | cut -f2 -d" " | cut -f1 -d\)`
TOOLCHAIN_PATH=
picoarmIsSet=0
picoRiscIsSet=0
USEPICOW=0
USEPIOUSB=0
CMAKEONLY=0
USESIMPLEFILENAMES=0
FORCEDVI=0
USEEXTRASI2S=0
USEBOOTLOADER=0
while getopts "muwhd2rc:t:p:iDeb" opt; do
  case $opt in
    p)
	  BUILDPROC=$OPTARG
	  if [[ $BUILDPROC -lt 1 || $BUILDPROC -gt $NPROC ]] ; then
		  echo "Invalid value for -p, must be between 1 and $NPROC"
		  exit 1
	  fi
	  echo "Using $BUILDPROC processors for the build"
	  ;;
    d)
      BUILD=RelWithDebInfo
      ;;
    c)
      HWCONFIG=$OPTARG
	  # imply pico2 for HWCONFIG 5, 7, 8, 9, 13, 14, 15, 16, 17, 18 and 19 (20: Pico, or Pico 2 with -2)
	  if [[ $HWCONFIG -eq 5 || $HWCONFIG -eq 7 || $HWCONFIG -eq 8 || $HWCONFIG -eq 9 || $HWCONFIG -eq 13 || $HWCONFIG -eq 14 || $HWCONFIG -eq 15 || $HWCONFIG -eq 16 || $HWCONFIG -eq 17 || $HWCONFIG -eq 18 || $HWCONFIG -eq 19 ]] ; then
		  PICO_BOARD=pico2
		  PICO_PLATFORM=rp2350-arm-s
		  picoarmIsSet=0    # not set via command line argument
		  echo "Using Pico 2 for HWCONFIG $HWCONFIG"
		  USESIMPLEFILENAMES=1
	  fi
	  # imply PIO USB for 7, 8, 9, 14, 18 and 19
	  if [[ $HWCONFIG -eq 7 || $HWCONFIG -eq 8 || $HWCONFIG -eq 9 || $HWCONFIG -eq 14 || $HWCONFIG -eq 18 || $HWCONFIG -eq 19 ]] ; then
		  USEPIOUSB=1
		  echo "Using PIO USB for HWCONFIG $HWCONFIG"
	  fi
      ;;
	2) 
	  PICO_BOARD=pico2
	  PICO_PLATFORM=rp2350-arm-s
	  picoarmIsSet=1
	  ;;
	r)
	  PICO_BOARD=pico2
	  picoriscIsSet=1
	  PICO_PLATFORM=rp2350-riscv
	  ;;	
	t) TOOLCHAIN_PATH=$OPTARG
	  ;;
	u) USEPIOUSB=1
	  ;;
	m) CMAKEONLY=1
	  ;;
	h)
	  usage
	  exit 0
	  ;;
	w) USEPICOW=1 
	  ;;
	D) FORCEDVI=1
	  ;;
	e) USEEXTRASI2S=1
	  ;;
	b) USEBOOTLOADER=1
	  ;;
    \?)
      #echo "Invalid option: -$OPTARG" >&2
	  usage
      exit 1
      ;;
    :)
      echo "Option -$OPTARG requires an argument." >&2
	  usage
      exit 1
      ;;
	*)
	  usage
	  exit 1
	  ;;
  esac
done
if [[ $PICO_BOARD != "pico2" && $USEPIOUSB -eq 1 ]] ; then
	echo "Option -u is only valid for RP2350 boards"
	exit 1
fi

if [[ $PICO_BOARD != "pico2" && $USEBOOTLOADER -eq 1 ]] ; then
	echo "Option -b is only valid for RP2350 boards"
	exit 1
fi

# check toolchain if -r is set
if [[ $picoriscIsSet -eq 1 && -z "$TOOLCHAIN_PATH" ]] ; then
	# use default path
	TOOLCHAIN_PATH=$PICO_SDK_PATH/toolchain/RISCV_RPI_2_0_0_2/bin
fi

if [[ $picoriscIsSet -eq 0 && ! -z "$TOOLCHAIN_PATH" ]] ; then
	# -t is only valid  when using the riscv toolchain
	echo "Option -t is only valid with -r"
	exit 1
fi
# When PICOTOOLCHAIN_PATH is not empty it must containt the riscv toolchan
if [ ! -z "$TOOLCHAIN_PATH" ] ; then
	if [ ! -x "$TOOLCHAIN_PATH/riscv32-unknown-elf-gcc" ] ; then
		echo "riscv toolchain not found in $TOOLCHAIN_PATH"
		exit 1
	fi
fi

# -2 and -r are mutually exclusive
if [[ $picoarmIsSet -eq 1 && $picoriscIsSet -eq 1 ]] ; then
	echo "Options -2 and -r are mutually exclusive"
	exit 1
fi	

# HWCONFIG 20 (PicoPocket): a Pico (no option) or a Pico 2 with the ARM cores (-2), not RISC-V
if [[ $HWCONFIG -eq 20 && $picoriscIsSet -eq 1 ]] ; then
	echo "HWCONFIG 20 is not compatible with -r, use -2 (Pico 2) or no option (Pico)"
	exit 1
fi

# HWCONFIG 21 (Waveshare Pico-ResTouch-LCD-2.8) and 22 (Waveshare Pico-Eval-Board) have the RP2040
# LCD back-end only
if [[ ( $HWCONFIG -eq 21 || $HWCONFIG -eq 22 ) && ( $picoarmIsSet -eq 1 || $picoriscIsSet -eq 1 ) ]] ; then
	echo "HWCONFIG $HWCONFIG is RP2040 only, do not use -2 or -r"
	exit 1
fi

# if PICO_PLATFORM starts with rp2350, check if the SDK version is 2 or higher
if [[ $SDKVERSION -lt 2 && $PICO_PLATFORM == rp2350* ]] ; then
		echo "Pico SDK version $SDKVERSION does not support RP2350 (pico2). Please update the SDK to version 2 or higher"
		echo ""
		exit 1
fi
if [[ $PICO_PLATFORM == rp2350* ]] ; then
	# HWCONFIG 3 and 4 are not compatible with Pico 2
	if [[ $HWCONFIG -eq 3 || $HWCONFIG -eq 4 ]] ; then
		echo "HWCONFIG $HWCONFIG is not compatible with Pico 2"
		echo "Please use -c 1 or -c 2 or -c 5"
		exit 1
	fi
else
	# HWCONFIG 5, 7, 8, 9, 15, 16, 17, 18 and 19 is not compatible with pico
	if [[ $HWCONFIG -eq 5 || $HWCONFIG -eq 7 || $HWCONFIG -eq 8 || $HWCONFIG -eq 9 || $HWCONFIG -eq 15 || $HWCONFIG -eq 16 || $HWCONFIG -eq 17 || $HWCONFIG -eq 18 || $HWCONFIG -eq 19 ]] ; then
		echo "HWCONFIG $HWCONFIG is not compatible with Pico"
		exit 1
	fi
fi

# -w is not compatible with HWCONFIG 3, 4 and 5 those boards have no Wifi module
if [[ $USEPICOW -eq 1 && $HWCONFIG -gt 2 ]] ; then
	echo "Option -w is not compatible with HWCONFIG 3, 4, 5 and 6. Those boards have no Wifi module"
	exit 1
fi

# The TinyUSB that pico-sdk 2.2.0 ships (0.18.0) is used for every board, PIO USB included.
# TinyUSB master of 2026 is not: devices behind a hub on the native USB port were often lost.
if [[ $USEPIOUSB -eq 1 ]] ; then
	piovalid=1
	# check if environment var PICO_PIO_USB_PATH is set and points to a valid path
	if [ -z "$PICO_PIO_USB_PATH" ] ; then
		echo "PICO_PIO_USB_PATH not set."
		echo "Please set the PICO_PIO_USB_PATH environment variable to the location of the PIO USB library"
		piovalid=0
	elif [ ! -r "${PICO_PIO_USB_PATH}/src/pio_usb.h" ] ; then
		echo "No valid PIO USB repo found."
		echo "Please set the PICO_PIO_USB_PATH environment variable to the location of the PIO USB library"
		piovalid=0
	fi
	if [ $piovalid -eq 0 ] ; then
		echo "To install the PIO USB library:"
		echo " git clone https://github.com/sekigon-gonnoc/Pico-PIO-USB.git"
		echo " and set the PICO_PIO_USB_PATH environment variable to the location of the Pico-PIO-USB repository"
		echo " Example: export PICO_PIO_USB_PATH=~/Pico-PIO-USB"
		echo " or add it to your .bashrc file"
		echo "Please fix the above errors and try again."
		exit 1
	fi
fi
# use -u option only for RP2350 boards
if [[ $USEPIOUSB -eq 1 && $PICO_PLATFORM != rp2350* ]] ; then
	echo "Option -u (enable PIO-Usb) is only valid for RP2350 boards"
	exit 1
fi
case $HWCONFIG in
	1)
		UF2="PimoroniDVI"
		;;
	2)
		UF2="AdafruitDVISD"
		;;
	3) 
		UF2="AdafruitFeatherDVI"
		USESIMPLEFILENAMES=1
		;;
	4)
		UF2="WaveShareRP2040PiZero"
		USESIMPLEFILENAMES=1
		;;
	5)
		UF2="AdafruitMetroRP2350"
		USESIMPLEFILENAMES=1
		;;
	6)
		USESIMPLEFILENAMES=1
		if [[ $PICO_PLATFORM == rp2350* ]] ; then
			UF2="WaveShareRP2350ZeroWithPCB"
		else
			UF2="WaveShareRP2040ZeroWithPCB"
		fi
		;;
	7)
		UF2="WaveShareRP2350PiZero"
		USESIMPLEFILENAMES=1
		;;
	8)
		UF2="AdafruitFruitJam"
		USESIMPLEFILENAMES=1
		;;
	9)
		UF2="WaveShare2350USBA"
		USESIMPLEFILENAMES=1
		;;
	10)
		UF2="SpotpearHDMI"
		;;
	11)
		UF2="RP2350USBA-Old"
		USESIMPLEFILENAMES=1
		;;
	12)
		UF2="MurmulatorM1"
		;;
	13)
		UF2="MurmulatorM2"
		USESIMPLEFILENAMES=1
		;;
	14)
		UF2="AdafruitFeatherRP2350_TLV320DAC3100"
		USESIMPLEFILENAMES=1
		;;
	15)
		UF2="OlimexPicoPC"
		USESIMPLEFILENAMES=1
		;;
	16)
		UF2="WaveShareRP2350PiZero_z0p2_I2S"
		USESIMPLEFILENAMES=1
		;;
	17)
		UF2="PicoComputer3"
		USESIMPLEFILENAMES=1
		;;
	18)
		UF2="WaveShareRP2350PiZeroLiuPCB"
		USESIMPLEFILENAMES=1
		;;
	19)
		UF2="AdafruitFruitJamTouchDeck"
		USESIMPLEFILENAMES=1
		;;
	20)
		USESIMPLEFILENAMES=1
		if [[ $PICO_PLATFORM == rp2350* ]] ; then
			UF2="PicoPocket"
		else
			UF2="PicoPocketRP2040"
		fi
		;;
	21)
		UF2="WaveshareResTouchLCD28"
		USESIMPLEFILENAMES=1
		;;
	22)
		UF2="WaveshareEvalBoard"
		USESIMPLEFILENAMES=1
		;;
	*)
		echo "Invalid value: $HWCONFIG specified for option -c, must be 1 to 22"
		exit 1
		;;
esac

# add _w to PICO_BOARD if -w is set
if [ $USEPICOW -eq 1 ] ; then
	PICO_BOARD="${PICO_BOARD}_w"
fi
# if [ "$PICO_PLATFORM" = "rp2350-arm-s" ] ; then
# 	UF2="pico2_$UF2"
# fi	
PIOUSB=
if [ $USEPIOUSB -eq 1 ] ; then
	PIOUSB="_piousb"
fi
PEI2S=
if [ $USEEXTRASI2S -eq 1 ] ; then
	PEI2S="_pe"
fi
BLSUFFIX=
if [ $USEBOOTLOADER -eq 1 ] ; then
	BLSUFFIX="_bl"
fi
# Only when SIMPLEFILENAMES=0
if [ $USESIMPLEFILENAMES -eq 0 ] ; then
	if [ "$PICO_PLATFORM" = "rp2350-riscv" ] ; then
		UF2="${UF2}_${PICO_BOARD}_riscv${PIOUSB}${PEI2S}${BLSUFFIX}"
	else
		UF2="${UF2}_${PICO_BOARD}_arm${PIOUSB}${PEI2S}${BLSUFFIX}"
	fi
else
	if [ "$PICO_PLATFORM" = "rp2350-riscv" ] ; then
		UF2="${UF2}_riscv${PIOUSB}${PEI2S}${BLSUFFIX}"
	else
		UF2="${UF2}_arm${PIOUSB}${PEI2S}${BLSUFFIX}"
	fi
fi
UF2="${APP}_${UF2}.uf2"
echo "Building $PROJECT"
echo "Using Pico SDK version: $SDKVERSION"
echo "Building for $PICO_BOARD, platform $PICO_PLATFORM with $BUILD configuration and HWCONFIG=$HWCONFIG"
if [ $USEEXTRASI2S -eq 1 ] ; then
	echo "Using pico-extras based I2S audio driver"
else
	echo "Using legacy custom I2S audio driver"
fi
if [ $USEBOOTLOADER -eq 1 ] ; then
	echo "Building for the resident emuLoader bootloader (relinked to 0x10080000)"
fi
[ ! -z "$TOOLCHAIN_PATH" ]  && echo "Toolchain path: $TOOLCHAIN_PATH"
echo "UF2 file: $UF2"

[ -d releases ] || mkdir releases || exit 1
[ -d releases_bl ] || mkdir releases_bl || exit 1
if [ -d build ] ; then
	rm -rf build || exit 1
fi
mkdir build || exit 1
cd build || exit 1
FORCEDVIOPT=""
if [ $FORCEDVI -eq 1 ] ; then
	echo "Forcing DVI over HSTX configuration"
	FORCEDVIOPT="-DFORCE_DVI=1"
fi
# Project-specific cmake options can be passed through without this shared
# script needing to know about them, e.g.
#   EXTRA_CMAKE_ARGS=-DPEANUT_FULL_GBC_SUPPORT=OFF ./bld.sh -c 1
[ -n "$EXTRA_CMAKE_ARGS" ] && echo "Extra cmake args: $EXTRA_CMAKE_ARGS"
if [ -z "$TOOLCHAIN_PATH" ] ; then
	cmake -DCMAKE_BUILD_TYPE=$BUILD -DPICO_BOARD=$PICO_BOARD -DHW_CONFIG=$HWCONFIG -DPICO_PLATFORM=$PICO_PLATFORM -DENABLE_PIO_USB=$USEPIOUSB -DUSE_PICO_EXTRAS_I2S=$USEEXTRASI2S -DBUILD_FOR_BOOTLOADER=$USEBOOTLOADER $FORCEDVIOPT $EXTRA_CMAKE_ARGS .. || exit 1
else
	cmake -DCMAKE_BUILD_TYPE=$BUILD -DPICO_BOARD=$PICO_BOARD -DHW_CONFIG=$HWCONFIG -DPICO_PLATFORM=$PICO_PLATFORM -DENABLE_PIO_USB=$USEPIOUSB -DUSE_PICO_EXTRAS_I2S=$USEEXTRASI2S -DBUILD_FOR_BOOTLOADER=$USEBOOTLOADER -DPICO_TOOLCHAIN_PATH=$TOOLCHAIN_PATH $FORCEDVIOPT $EXTRA_CMAKE_ARGS .. ||  exit 1
fi
if [ $CMAKEONLY -eq 1 ] ; then
	echo "CMake configuration done, exiting as requested."
	exit 0
fi
make -j $BUILDPROC || exit 1
cd ..
echo ""
if [ -f build/${APP}.uf2 ] ; then
	if [ $USEBOOTLOADER -eq 1 ] ; then
		cp build/${APP}.uf2 releases_bl/${UF2} || exit 1
	else
		cp build/${APP}.uf2 releases/${UF2} || exit 1
	fi
#	picotool info releases/${UF2}
fi
