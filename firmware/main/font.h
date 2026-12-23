// Letters as small pictures. font.c is made by tools/make_font.py.
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t start;              // where its pixels are
    uint8_t width, height;
    int8_t left, top;            // from the pen to the picture. The pen moves along the line letters stand on.
    uint16_t advance;            // how far the pen moves on, in 1/16 pixel
} glyph_t;

typedef struct {
    const char *letters;         // which letters there are, in the order of glyphs
    const glyph_t *glyphs;
    const uint8_t *pixels;       // two pixels in a byte, each 0 (empty) to 15 (full)
} font_t;

extern const font_t font_18, font_27, font_40, font_60, font_80;
