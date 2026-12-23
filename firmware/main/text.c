#include "text.h"
#include <string.h>
#include "font.h"

static const font_t *font_of(size_e size) { return size == BIG ? &font_big : &font_small; }

static const glyph_t *glyph(const font_t *f, char c)
{
    const char *at = strchr(f->letters, c);
    if (!at || !c) at = strchr(f->letters, '?');
    return at ? &f->glyphs[at - f->letters] : NULL;
}

void text_draw(const char *text, float x, float y, size_e size, colour_t c)
{
    const font_t *f = font_of(size);
    while (1) {
        size_t length = strcspn(text, "\n");
        int width = 0;
        for (size_t i = 0; i < length; i++) {
            const glyph_t *g = glyph(f, text[i]);
            if (g) width += g->advance;
        }
        int at = x - width / 2;
        for (size_t i = 0; i < length; i++) {
            const glyph_t *g = glyph(f, text[i]);
            if (!g) continue;
            draw_mask(f->pixels + g->start, g->width, g->height, at + g->left, (int)y + g->top, c);
            at += g->advance;
        }
        if (!text[length]) return;
        text += length + 1;
        y += f->line;
    }
}

int text_height(const char *text, size_e size)
{
    int lines = 1;
    for (; *text; text++) lines += *text == '\n';
    return lines * font_of(size)->line;
}
