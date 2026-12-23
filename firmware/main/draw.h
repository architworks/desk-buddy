// The drawing tools: they change the picture, and know nothing about faces.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "screen.h"

#define DOTS 32   // dots in a loop: half of them along the top, half back along the bottom
#define MOST_DOTS 48   // in one path or solid shape

typedef struct { float x, y; } dot_t;
typedef struct { dot_t dot[DOTS]; } loop_t;
typedef struct { float r, g, b; } colour_t;   // each 0 to 255

// Every frame goes: draw_begin, some shapes, draw_end
void draw_begin(void);   // wipe the previous frame
void draw_end(void);     // send the new one

// The picture behind everything, for things too slow to draw every frame, such as
// a sky. Paint it, then show it. When it's off, the background is black.
uint16_t (*draw_backdrop(void))[SCREEN_W];
void draw_backdrop_show(bool on);
void draw_to_backdrop(bool on);     // the shapes below change the backdrop now, not the picture

// The shapes below don't count in screen pixels. They count in units of a view,
// so the same face can be drawn at any size and in any place: the view starts at
// left, top on the screen, and each unit is `scale` pixels. At first: 0, 0, 1.
void draw_view(float left, float top, float scale);

// The same, turned by an angle around a point: from_x, from_y in the view goes
// to x, y on the screen.
void draw_view_turned(float x, float y, float from_x, float from_y, float scale, float angle);

// A smaller view inside this one: its 0, 0 is at x, y here. Pop goes back.
void draw_view_push(float x, float y, float scale, float angle);
void draw_view_pop(void);

void draw_dim(float brightness);   // every colour from now on: 1 = as given, 0 = black

// In all of these, strength is how solid the colour is: 1 = solid, 0 = invisible

// A thick line with round ends, and a circle
void draw_line(float ax, float ay, float bx, float by, float radius, colour_t c, float strength);
void draw_circle(float x, float y, float radius, colour_t c, float strength);

// A line that starts with one thickness and ends with another: tears, hearts, "!"
void draw_taper(float ax, float ay, float a_radius,
                float bx, float by, float b_radius, colour_t c, float strength);

// A pen line through up to MOST_DOTS points. closed joins the last one to the first.
void draw_path(const dot_t *points, int count, bool closed, float pen, colour_t c, float strength);

// A closed, filled shape
void draw_solid(const dot_t *points, int count, float pen, colour_t c, float strength);

// A circle outline
void draw_ring(float x, float y, float radius, float pen, colour_t c, float strength);

// A circle with round pieces missing, each of radius `bite`
void draw_bitten(float x, float y, float radius, const dot_t *bites, int count, float bite, colour_t c, float strength);

// Part of a ring, from the top and clockwise. part: 1 = all of it
void draw_arc(float x, float y, float radius, float pen, float part, colour_t c, float strength);

// A filled box with round corners
void draw_box(float left, float top, float width, float height, float corner, colour_t c, float strength);

// A pupil: a circle that is cut off where it would stick out of the eye
void draw_circle_inside(const loop_t *loop, float cx, float cy, float pen,
                        float x, float y, float radius, colour_t c);

// Until draw_clip_off, only paint inside this circle (what you see through a lens)
void draw_clip(float x, float y, float radius);
void draw_clip_off(void);

// Not affected by the view: left and top are screen pixels.
// A small picture in one colour, such as a letter. Two pixels in a byte, 0 to 15 each.
void draw_mask(const uint8_t *shades, int width, int height, int left, int top, colour_t c, float strength);
