#!/usr/bin/env python3
"""Converts a picture to a C header with 8-bit pixels and a palette (MenuGfx::Picture8).

  mkpicture8.py cover.png 160 240 splashPicture ../splash_picture.h
  mkpicture8.py cover.png 126 190 splashPicture ../splash_picture.h --clip frames 12 [colours]

The palette is written with FRENS_RGB, so one header serves both pixel formats (RGB555 on HDMI
and LCD, RGB444 on PicoDVI). Needs ImageMagick (convert).

--clip makes a part of the picture move (MenuGfx::Clip, `<name>Clip` in the same header): the
pictures in the folder `frames` by name, 12 a second, over and over. They are as large as the
cover and differ from it only in the part that moves; the cover gets the first one. `colours`
limits what they add to the palette, fewer make it smaller (default: up to 256 in all). Each
frame is stored as the change from the one before, see drawClip() in menu_gfx.cpp.
"""
import multiprocessing, os, subprocess, sys

args = sys.argv[1:]
clip = None
if '--clip' in args:
    i = args.index('--clip')
    clip, args = args[i + 1:], args[:i]
if len(args) != 5 or (clip is not None and len(clip) not in (2, 3)):
    sys.exit(__doc__)
src, w, h, name, out = args[0], int(args[1]), int(args[2]), args[3], args[4]


STILL = 12 # of 255


def convert(files, *options):
    rgb = subprocess.run(['convert', *files, '-resize', f'{w}x{h}^', '-gravity', 'center', '-extent', f'{w}x{h}',
                          *options, '-depth', '8', 'rgb:-'], check=True, stdout=subprocess.PIPE).stdout
    assert len(rgb) == w * h * 3 * len(files)
    pixels = [tuple(rgb[i:i + 3]) for i in range(0, len(rgb), 3)]
    return [pixels[i:i + w * h] for i in range(0, len(pixels), w * h)]


def fewer(pixels, colours):
    """The pixels in at most so many colours, without dithering: that would change every frame"""
    if len(set(pixels)) <= colours:
        return pixels
    rows = -(-len(pixels) // 256)
    raw = bytes(v for p in pixels + pixels[-1:] * (rows * 256 - len(pixels)) for v in p)
    raw = subprocess.run(['convert', '-size', f'256x{rows}', '-depth', '8', 'rgb:-', '+dither', '-colors',
                          str(colours), 'rgb:-'], input=raw, check=True, stdout=subprocess.PIPE).stdout
    return [tuple(raw[i:i + 3]) for i in range(0, 3 * len(pixels), 3)]


def number(kind, n):
    n -= 1
    if n < 63:
        return bytes([kind << 6 | n])
    n -= 63
    return bytes([kind << 6 | 63]) + b'\xff' * (n // 255) + bytes([n % 255])


def change(args):
    """The steps from one frame to the next: the smallest found by looking back from the end"""
    old, new, width = args
    size = len(new)
    # the longest copy from each pixel on, over a short distance and over any: up to 4 rows and 12 pixels away
    best = {True: [(0, 0)] * size, False: [(0, 0)] * size}
    for dy in range(-4, 5):
        for dx in range(-12, 13):
            d = dy * width + dx
            if not d:
                continue
            pic, n, longest = old if d > 0 else new, 0, best[-128 <= d <= 127]
            for i in range(min(size, size - d) - 1, max(0, -d) - 1, -1):
                if pic[i + d] == new[i]:
                    n += 1
                    if n > longest[i][0]:
                        longest[i] = n, d
                else:
                    n = 0
    cost, step = [0] * (size + 1), [None] * size
    row, run, same = [1 << 30] * (size + 1), [0] * (size + 1), 0  # new pixels from i on: their cost, how many
    for i in range(size - 1, -1, -1):
        more = row[i + 1] < cost[i + 1]
        row[i], run[i] = 1 + (row[i + 1] if more else cost[i + 1]), 1 + (run[i + 1] if more else 0)
        cost[i], step[i] = row[i] + len(number(1, run[i])), ('new', run[i])
        same = same + 1 if old[i] == new[i] else 0
        choices = [('same', same, 0)] + [(best[short][i][1], best[short][i][0], 1 if short else 2) for short in best]
        for what, n, extra in choices:
            for m in {n, min(63, n), n - 1, n - 2} if n > 2 else {n}:
                if m > 0 and cost[i + m] + len(number(0, m)) + extra < cost[i]:
                    cost[i], step[i] = cost[i + m] + len(number(0, m)) + extra, (what, m)
    data, i = b'', 0
    while i < size:
        what, n = step[i]
        if what == 'same':
            data += number(0, n)
        elif what == 'new':
            data += number(1, n) + new[i:i + n]
        elif -128 <= what <= 127:
            data += number(3, n) + what.to_bytes(1, 'little', signed=True)
        else:
            data += number(2, n) + what.to_bytes(2, 'little', signed=True)
        i += n
    return data


def play(old, data):
    """What drawClip() does, to check the steps"""
    pic, i, at = bytearray(old), 0, 0
    while i < len(pic):
        kind, n = data[at] >> 6, data[at] & 63
        at += 1
        if n == 63:
            while True:
                n += data[at]
                at += 1
                if data[at - 1] != 255:
                    break
        n += 1
        if kind == 1:
            pic[i:i + n] = data[at:at + n]
            at += n
        elif kind:
            d = int.from_bytes(data[at:at + 4 - kind], 'little', signed=True)
            at += 4 - kind
            for k in range(n):
                pic[i + k] = pic[i + k + d]
        i += n
    assert at == len(data)
    return bytes(pic)


if not clip:
    pixels = convert([src], '+dither', '-colors', '256')[0]
    frames = []
else:
    files = sorted(os.path.join(clip[0], f) for f in os.listdir(clip[0]) if f.lower().endswith(('.png', '.ppm')))
    assert 2 <= len(files) <= 255, 'a clip has 2 to 255 frames'
    cover, frames = convert([src])[0], convert(files)
    moving = [i for i in range(w * h) if any(f[i] != cover[i] for f in frames)]
    x0, y0 = min(i % w for i in moving), moving[0] // w
    cw, ch = max(i % w for i in moving) + 1 - x0, moving[-1] // w + 1 - y0
    part = [(y0 + y) * w + x0 + x for y in range(ch) for x in range(cw)]
    inside = set(part)
    still = fewer([cover[i] for i in range(w * h) if i not in inside], 160)
    most = 256 - len(set(still))
    if len(clip) == 3:
        most = min(most, int(clip[2]))
    shown, moved = [frames[0][i] for i in part], []
    for f in frames: # a pixel that hardly changes stays as it is: a recording is never quite still
        shown = [was if max(abs(a - b) for a, b in zip(was, f[i])) <= STILL else f[i] for was, i in zip(shown, part)]
        moved += shown
    moved = fewer(moved, most)
    frames = [moved[i:i + len(part)] for i in range(0, len(moved), len(part))]
    first, rest = dict(zip(part, frames[0])), iter(still)
    pixels = [first[i] if i in inside else next(rest) for i in range(w * h)]
palette = sorted(set(pixels).union(*frames), key=lambda c: (sum(c), c))
assert len(palette) <= 256
index = {c: i for i, c in enumerate(palette)}


def table(f, values):
    for i in range(0, len(values), 40):
        f.write('    ' + ','.join(map(str, values[i:i + 40])) + ',\n')


with open(out, 'w') as f:
    f.write(f'// Made by pico_shared/tools/mkpicture8.py from {src.split("/")[-1]}: {w}x{h}, {len(palette)} colours.\n')
    f.write('#pragma once\n#include "menu_gfx.h"\n\n')
    f.write(f'static const frens_pixel_t {name}Palette[{len(palette)}] = {{\n')
    for i in range(0, len(palette), 6):
        f.write('    ' + ' '.join('FRENS_RGB(%d, %d, %d),' % c for c in palette[i:i + 6]) + '\n')
    f.write(f'}};\nstatic const uint8_t {name}Pixels[{w * h}] = {{\n')
    table(f, [index[p] for p in pixels])
    f.write(f'}};\nstatic const MenuGfx::Picture8 {name} = {{{w}, {h}, {name}Palette, {name}Pixels}};\n')
    data = b''
    if clip:
        frames = [bytes(index[p] for p in frame) for frame in frames]
        pairs = list(zip(frames, frames[1:] + frames[:1]))
        with multiprocessing.Pool(min(8, os.cpu_count())) as pool:
            steps = pool.map(change, [(old, new, cw) for old, new in pairs], 1)
        for (old, new), step in zip(pairs, steps):
            assert play(old, step) == new
            data += step
        f.write(f'\n// {len(frames)} frames of {cw}x{ch}, {clip[1]} a second: {len(data)} bytes\n')
        f.write(f'static const uint8_t {name}ClipData[{len(data)}] = {{\n')
        table(f, data)
        f.write(f'}};\nstatic const MenuGfx::Clip {name}Clip = {{{x0}, {y0}, {cw}, {ch}, {len(frames)}, {clip[1]}, '
                f'{name}ClipData}};\n')
print(f'{out}: {w * h + 2 * len(palette) + len(data)} bytes of flash' +
      (f', the clip {len(data)} ({len(data) // len(frames)} a frame of {cw}x{ch}, {len(palette)} colours)' if clip else ''))
