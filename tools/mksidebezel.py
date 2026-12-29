#!/usr/bin/env python3
"""Makes the bezel beside a magnified picture (drivers/pico_hdmi/side_bezel.h) from a PNG.

    tools/mksidebezel.py <picture.png> <name> <output.c> [--glow]

The PNG has 320 x 240 pixels and shows the picture of the game in columns 26 to 292 over the full height,
so only the 26 columns left of it and the 27 right of it are used. The strips in the C file are 40 columns
wide, for a picture of 240 columns: what is drawn is in the middle, with the plain colour of the strip
beside it. --glow: with the colours of its first and last column instead, for a strip with a light that
shines over the full width.

Needs Python 3 with Pillow and numpy.
"""
import sys
import numpy as np
from PIL import Image

args = [a for a in sys.argv[1:] if a != "--glow"]
glow = "--glow" in sys.argv
if len(args) != 3:
    sys.exit(__doc__)
png, name, output = args
picture = Image.open(png).convert("RGBA")
if picture.size != (320, 240):
    sys.exit(f"{png}: {picture.size[0]} x {picture.size[1]} pixels, it must be 320 x 240")
black = Image.new("RGBA", picture.size, (0, 0, 0, 255))
black.alpha_composite(picture)
p = np.asarray(black.convert("RGB")).astype(np.uint16) >> 3
p = p[:, :, 0] << 10 | p[:, :, 1] << 5 | p[:, :, 2]
left, right = p[:, :25 + glow], p[:, 294:]              # without the shadow beside the picture


def beside(strip, column):
    if glow:
        return strip[:, column]
    colours, count = np.unique(strip, return_counts=True)
    return np.full(240, colours[count.argmax()])


out = np.empty((240, 80), np.uint16)
out[:, :40] = beside(left, -1)[:, None]
out[:, :7] = beside(left, 0)[:, None]
out[:, 7:7 + left.shape[1]] = left
out[:, 40:] = beside(right, 0)[:, None]
out[:, 73:] = beside(right, -1)[:, None]
out[:, 47:73] = right
palette, index = np.unique(out, return_inverse=True)
if len(palette) > 256:
    sys.exit(f"{png}: {len(palette)} colours, at most 256 are possible")
index = index.reshape(out.shape)


def rows(values, form, n):
    return "".join("        " + ", ".join(form % v for v in values[i:i + n]) + ",\n" for i in range(0, len(values), n))


with open(output, "w", newline="\n") as f:
    f.write(f"// Made with pico_shared/tools/mksidebezel.py from {png.rsplit('/', 1)[-1]}\n"
            '#include "side_bezel.h"\n\n'
            f"const side_bezel_t {name} = {{\n    {{\n" + rows(palette, "0x%04X", 16) + "    },\n    {\n")
    for r in index:
        f.write("        {" + ", ".join(map(str, r)) + "},\n")
    f.write("    },\n};\n")
print(f"{output}: {len(palette)} colours, {512 + out.size} bytes")
