#include "text.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "font.h"

static const font_t *const FONTS[] = { &font_18, &font_27, &font_40, &font_60, &font_80 };

static const glyph_t *glyph(const font_t *f, char c)
{
    const char *at = c ? strchr(f->letters, c) : NULL;
    return at ? &f->glyphs[at - f->letters] : NULL;
}

float text_width_of(const char *text, size_t length, size_e size)
{
    int width = 0;
    for (size_t i = 0; i < length && text[i]; i++) {
        const glyph_t *g = glyph(FONTS[size], text[i]);
        if (g) width += g->advance;
    }
    return width / 16.0f;
}

float text_width(const char *text, size_e size) { return text_width_of(text, strlen(text), size); }

void text_draw(const char *text, float x, float y, size_e size, align_t align, colour_t c, float strength)
{
    const font_t *f = FONTS[size];
    if (align != LEFT) x -= text_width(text, size) / (align == CENTRE ? 2 : 1);
    for (; *text; text++) {
        const glyph_t *g = glyph(f, *text);
        if (!g) continue;
        draw_mask(f->pixels + g->start, g->width, g->height, (int)(x + 0.5f) + g->left, (int)(y + 0.5f) + g->top, c, strength);
        x += g->advance / 16.0f;
    }
}

// ---- Only letters we have ----------------------------------------------

// The accented letters À to ÿ without their accents, in the order of Unicode
static const char PLAIN[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

static const char *nearest(uint32_t code)
{
    static char one[2];
    if (code == '\n' || (code >= 32 && code < 127)) one[0] = code;
    else if (code >= 0xC0 && code <= 0xFF) one[0] = PLAIN[code - 0xC0];
    else switch (code) {
        case 0xB0:                                return DEGREE;
        case 0x20B9:                              return "\001";        // the rupee sign
        case 0x2026:                              return "...";
        case 0x2018: case 0x2019: case 0x02BC:    return "'";
        case 0x201C: case 0x201D:                 return "\"";
        case 0x2010: case 0x2011: case 0x2012:
        case 0x2013: case 0x2014: case 0x2212:    return "-";
        case 0xA0: case 0x202F: case 0x2009:      return " ";
        default:                                  return "";
    }
    return one;
}

void text_plain(const char *from, char *to, size_t size)
{
    const uint8_t *in = (const uint8_t *)from;
    size_t used = 0;
    while (*in) {
        // UTF-8: the first byte says how many more belong to this letter
        int more = *in >= 0xF0 ? 3 : *in >= 0xE0 ? 2 : *in >= 0xC0 ? 1 : 0;
        uint32_t code = more == 3 ? *in & 7 : more == 2 ? *in & 15 : more == 1 ? *in & 31 : *in;
        in++;
        while (more-- && (*in & 0xC0) == 0x80) code = code << 6 | (*in++ & 63);

        const char *plain = nearest(code);
        size_t length = strlen(plain);
        if (used + length + 1 > size) break;
        memcpy(to + used, plain, length);
        used += length;
    }
    to[used] = 0;
}
