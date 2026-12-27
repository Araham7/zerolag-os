#!/usr/bin/env python3
"""make-font.py: TTF font se zl-ui ka bitmap font (C header) banata hai.

Use: make-font.py FONT.ttf PIXEL_SIZE NAME > font-NAME.h
ASCII 32..126, har glyph 8-bit alpha (antialiased), monospace (ek hi advance).
Header mein sirf data hai; zl-ui ka text code ise padhta hai. Font ka license wahi
rehta hai jo source TTF ka hai (header ke upar likha jata hai).
"""
import sys
from PIL import Image, ImageDraw, ImageFont

path, size, name = sys.argv[1], int(sys.argv[2]), sys.argv[3]
font = ImageFont.truetype(path, size)
asc, desc = font.getmetrics()
h = asc + desc
adv = int(round(font.getlength("M")))
chars = [chr(c) for c in range(32, 127)]
fam, style = font.getname()
out = [f"/* {name}: {fam} {style}, {size}px, {adv}x{h} per glyph, ASCII 32..126, 8-bit alpha.",
       f" * make-font.py se bana (source: {path.split('/')[-1]}). Glyph shapes us font ke hain aur",
       " * * uske license ke saath aate hain: FONT-LICENSE.txt dekho (Bitstream Vera license: free use, copy,",
       " * modify; naam 'Bitstream Vera'/'DejaVu' sirf original ke liye). Credit: DejaVu font project. */",
       "#include <stdint.h>",
       f"#define ZL_FONT_{name.upper()}_W {adv}",
       f"#define ZL_FONT_{name.upper()}_H {h}",
       f"#define ZL_FONT_{name.upper()}_ASCENT {asc}",
       f"static const uint8_t zl_font_{name}[95][{h}][{adv}] = {{"]
for ch in chars:
    im = Image.new("L", (adv, h), 0)
    ImageDraw.Draw(im).text((0, 0), ch, font=font, fill=255)
    px = im.tobytes()
    rows = []
    for y in range(h):
        rows.append("{" + ",".join(str(px[y * adv + x]) for x in range(adv)) + "}")
    out.append(f"  /* {ch!r} */ {{" + ",".join(rows) + "},")
out.append("};")
print("\n".join(out))
