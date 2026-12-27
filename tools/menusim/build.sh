#!/bin/bash
# Builds menusim (see menusim.cpp) and browsertest (browsertest.cpp), once per pixel format: 555
# (HDMI, LCD) and 444 (PicoDVI). The first argument is the folder to build in; the second, optional, an application's
# splashPage(), such as pico-infonesPlus/splash_gfx.cpp.
# char is unsigned, as on the board.
set -e
cd "$(dirname "$0")/../.."
OUT=${1:?folder to build in}
SPLASH=()
CODE=()
[ -n "$2" ] && SPLASH=(-DSPLASH "$(realpath "$2")")
[ -n "$2" ] && [ -f "$(dirname "$2")/metadata_code.h" ] && CODE=("-DCODE=\"$(realpath "$(dirname "$2")/metadata_code.h")\"")
for f in 1 0; do
    g++ -std=gnu++17 -funsigned-char -O1 -g -Wall -Wextra -fsanitize=address,undefined -DMENU_GFX_HOST -DFRENS_GFX_MENU=1 -DHSTX=$f -I. -Itools/menusim "${SPLASH[@]}" \
        -o "$OUT/menusim$([ $f = 1 ] && echo 555 || echo 444)" tools/menusim/menusim.cpp menu_gfx.cpp FrensFonts.cpp &
    g++ -std=gnu++17 -funsigned-char -O1 -g -Wall -Wextra -fsanitize=address,undefined -DMENU_GFX_HOST -DFRENS_GFX_MENU=1 -DHSTX=$f -I. -Itools/menusim "${CODE[@]}" \
        -o "$OUT/browsertest$([ $f = 1 ] && echo 555 || echo 444)" tools/menusim/browsertest.cpp menu_browser.cpp menu_gfx.cpp FrensFonts.cpp &
done
wait -n; wait -n; wait -n; wait -n
