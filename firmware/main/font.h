// Letters as small pictures. font.c is made by tools/make_font.py.
#pragma once
#include <stdint.h>

typedef struct { uint32_t start; uint8_t width, height; int8_t left, top; uint8_t advance; } glyph_t;

typedef struct {
    const char *letters;         // which letters there are, in the order of glyphs
    const glyph_t *glyphs;
    const uint8_t *pixels;       // two pixels in a byte, each 0 (empty) to 15 (full)
    int line;                    // from one line to the next
} font_t;

extern const font_t font_small, font_big;
