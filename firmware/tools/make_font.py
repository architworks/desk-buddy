"""Turns a font file into main/font.c.

    pip install pillow
    python make_font.py Nunito.ttf ../main/font.c

The font is Nunito (https://github.com/googlefonts/nunito), which may be used
freely under the SIL Open Font License.
"""

import sys

from PIL import Image, ImageDraw, ImageFont

EVERYTHING = "".join(chr(c) for c in range(32, 127))
SIZES = [("small", 21, 700, EVERYTHING), ("big", 50, 800, " 0123456789:!?AaeilmrT")]


def make(path: str, name: str, size: int, weight: int, letters: str) -> str:
    font = ImageFont.truetype(path, size)
    font.set_variation_by_axes([weight])
    ascent, descent = font.getmetrics()
    pixels, glyphs = bytearray(), []
    for letter in letters:
        left, top, right, bottom = font.getbbox(letter)
        width, height = max(right - left, 0), max(bottom - top, 0)
        start = len(pixels)
        if width and height:
            picture = Image.new("L", (width, height))
            ImageDraw.Draw(picture).text((-left, -top), letter, font=font, fill=255)
            shades = [round(v / 17) for v in picture.tobytes()]
            shades += [0] * (len(shades) % 2)
            pixels += bytes(a << 4 | b for a, b in zip(shades[::2], shades[1::2]))
        glyphs.append(f"{{{start},{width},{height},{left},{top},{round(font.getlength(letter))}}}")

    quoted = letters.replace("\\", "\\\\").replace('"', '\\"')
    rows = [",".join(map(str, pixels[i:i + 32])) for i in range(0, len(pixels), 32)]
    return (
        f"static const uint8_t {name}_pixels[] = {{\n" + ",\n".join(rows) + "};\n"
        f"static const glyph_t {name}_glyphs[] = {{\n" + ",\n".join(glyphs) + "};\n"
        f'const font_t font_{name} = {{ "{quoted}", {name}_glyphs, {name}_pixels, {ascent + descent - size // 6} }};\n'
    )


source, target = sys.argv[1:]
with open(target, "w") as file:
    file.write("// Made by tools/make_font.py from Nunito (SIL Open Font License). Don't edit.\n")
    file.write('#include "font.h"\n\n')
    file.write("\n".join(make(source, *size) for size in SIZES))
