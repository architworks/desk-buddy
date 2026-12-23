// Words and numbers on the screen.
#pragma once
#include <stddef.h>
#include "draw.h"

// Height in pixels. 60 and 80 only have what clocks and temperatures need.
typedef enum { PX18, PX27, PX40, PX60, PX80 } size_e;
typedef enum { LEFT, CENTRE, RIGHT } align_t;

#define DEGREE "\177"            // the degree sign, as one byte

// One line. y is the line the letters stand on. strength: 1 = solid, 0 = invisible
void text_draw(const char *text, float x, float y, size_e size, align_t align, colour_t c, float strength);
float text_width(const char *text, size_e size);
float text_width_of(const char *text, size_t length, size_e size);   // only its first letters

// Words from the server may have letters our font lacks. This swaps them for
// the nearest plain ones, and leaves out what has none, such as emoji.
void text_plain(const char *from, char *to, size_t size);
