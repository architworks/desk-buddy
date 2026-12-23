"""Turns a font file into main/font.c.

    pip install pillow
    python make_font.py Nunito.ttf ../main/font.c

The font is Nunito (https://github.com/googlefonts/nunito), which may be used
freely under the SIL Open Font License.
"""

import sys

from PIL import Image, ImageDraw, ImageFont

# text.c turns these two into one-byte letters, because C counts in bytes
DEGREE, RUPEE = "\x7f", "\x01"
REAL = {DEGREE: "°", RUPEE: "₹"}

EVERYTHING = "".join(chr(c) for c in range(32, 127)) + DEGREE + RUPEE
NUMBERS = "0123456789:-" + DEGREE
# name, height in pixels, weight (400 = normal, 700 = bold), letters
SIZES = [
    ("18", 18, 500, EVERYTHING),
    ("27", 27, 500, EVERYTHING),
    ("40", 40, 500, EVERYTHING),
    ("60", 60, 500, NUMBERS),
    ("80", 80, 400, NUMBERS),
]


def quoted(letters: str) -> str:
    codes = {"\\": "\\\\", '"': '\\"', DEGREE: "\\177", RUPEE: "\\001"}
    return "".join(codes.get(letter, letter) for letter in letters)


def make(path: str, name: str, size: int, weight: int, letters: str) -> str:
    font = ImageFont.truetype(path, size)
    font.set_variation_by_axes([weight])
    spacing = -0.03 * size if size > 30 else -0.005 * size   # big letters look better closer together
    pixels, glyphs = bytearray(), []
    for letter in letters:
        real = REAL.get(letter, letter)
        left, top, right, bottom = font.getbbox(real, anchor="ls")   # measured from the line it stands on
        width, height = max(right - left, 0), max(bottom - top, 0)
        start = len(pixels)
        if width and height:
            picture = Image.new("L", (width, height))
            ImageDraw.Draw(picture).text((-left, -top), real, font=font, fill=255, anchor="ls")
            shades = [round(v / 17) for v in picture.tobytes()]
            shades += [0] * (len(shades) % 2)
            pixels += bytes(a << 4 | b for a, b in zip(shades[::2], shades[1::2]))
        advance = round((font.getlength(real) + spacing) * 16)
        glyphs.append(f"{{{start},{width},{height},{left},{top},{advance}}}")

    rows = [",".join(map(str, pixels[i:i + 32])) for i in range(0, len(pixels), 32)]
    return (
        f"static const uint8_t pixels_{name}[] = {{\n" + ",\n".join(rows) + "};\n"
        f"static const glyph_t glyphs_{name}[] = {{\n" + ",\n".join(glyphs) + "};\n"
        f'const font_t font_{name} = {{ "{quoted(letters)}", glyphs_{name}, pixels_{name} }};\n'
    )


source, target = sys.argv[1:]
with open(target, "w") as file:
    file.write("// Made by tools/make_font.py from Nunito (SIL Open Font License). Don't edit.\n")
    file.write('#include "font.h"\n\n')
    file.write("\n".join(make(source, *size) for size in SIZES))
