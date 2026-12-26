#!/usr/bin/env python3
"""Converts a picture to a C header with 8-bit pixels and a palette (MenuGfx::Picture8).

  mkpicture8.py cover.png 160 240 splashPicture ../splash_picture.h

The palette is written with FRENS_RGB, so one header serves both pixel formats (RGB555 on HDMI
and LCD, RGB444 on PicoDVI). Needs ImageMagick (convert).
"""
import subprocess, sys

if len(sys.argv) != 6:
    sys.exit(__doc__)
src, w, h, name, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4], sys.argv[5]
rgb = subprocess.run(['convert', src, '-resize', f'{w}x{h}^', '-gravity', 'center', '-extent', f'{w}x{h}',
                      '+dither', '-colors', '256', '-depth', '8', 'rgb:-'], check=True, stdout=subprocess.PIPE).stdout
assert len(rgb) == w * h * 3
pixels = [tuple(rgb[i:i + 3]) for i in range(0, len(rgb), 3)]
palette = sorted(set(pixels), key=sum)
assert len(palette) <= 256
index = {c: i for i, c in enumerate(palette)}
with open(out, 'w') as f:
    f.write(f'// Made by pico_shared/tools/mkpicture8.py from {src.split("/")[-1]}: {w}x{h}, {len(palette)} colours.\n')
    f.write('#pragma once\n#include "menu_gfx.h"\n\n')
    f.write(f'static const frens_pixel_t {name}Palette[{len(palette)}] = {{\n')
    for i in range(0, len(palette), 6):
        f.write('    ' + ' '.join('FRENS_RGB(%d, %d, %d),' % c for c in palette[i:i + 6]) + '\n')
    f.write(f'}};\nstatic const uint8_t {name}Pixels[{w * h}] = {{\n')
    for i in range(0, len(pixels), 40):
        f.write('    ' + ','.join(str(index[p]) for p in pixels[i:i + 40]) + ',\n')
    f.write(f'}};\nstatic const MenuGfx::Picture8 {name} = {{{w}, {h}, {name}Palette, {name}Pixels}};\n')
print(f'{out}: {w * h + 2 * len(palette)} bytes of flash')
