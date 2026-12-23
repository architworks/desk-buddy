// Words and numbers on the screen.
#pragma once
#include "draw.h"

typedef enum { SMALL, BIG } size_e;   // BIG has only what clocks need, plus a few letters

// Centred on x, starting at y. A \n starts a new line.
void text_draw(const char *text, float x, float y, size_e size, colour_t c);
int text_height(const char *text, size_e size);
