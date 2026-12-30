#!/usr/bin/env python3
"""Makes the QR code of a link for the graphical menu (MenuGfx::Code).

usage: mkqr.py <link> <name> <out.h> [largest size in modules, 41]      needs: pip install segno
"""
import sys
import segno

CODE_MAX = 41  # MenuGfx::CODE_MAX: version 6

if len(sys.argv) not in (4, 5):
    sys.exit(__doc__)
link, name, out = sys.argv[1:4]
if len(sys.argv) == 5:
    CODE_MAX = min(CODE_MAX, int(sys.argv[4]))
qr = segno.make(link, error="l", mode="byte", micro=False)
for level in "mqh":  # the best error correction that still fits
    better = segno.make(link, error=level, mode="byte", micro=False, boost_error=False)
    if better.symbol_size(border=0)[0] <= CODE_MAX:
        qr = better
size = qr.symbol_size(border=0)[0]
if size > CODE_MAX:
    sys.exit(f"{link}: {size} modules, at most {CODE_MAX} fit in the box art window")
rows = []
for row in qr.matrix:
    bits = "".join("1" if m else "0" for m in row).ljust((size + 7) // 8 * 8, "0")
    rows.append(", ".join(f"0x{int(bits[i:i + 8], 2):02x}" for i in range(0, len(bits), 8)))
with open(out, "w") as f:
    f.write(f"// Made with pico_shared/tools/mkqr.py: {link}\n#pragma once\n#include \"menu_gfx.h\"\n\n"
            f"static const uint8_t {name}Bits[] = {{\n" + "".join(f"    {r},\n" for r in rows) + "};\n"
            f"static const MenuGfx::Code {name} = {{{size}, {name}Bits}};\n")
print(f"{out}: {size} x {size} modules, error correction {qr.error}, {len(link)} characters")
