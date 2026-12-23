// The drawing tools: they change the picture, and know nothing about faces.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DOTS 24   // dots in a loop: 12 along the top, 12 back along the bottom

typedef struct { float x, y; } dot_t;
typedef struct { dot_t dot[DOTS]; } loop_t;
typedef struct { float r, g, b; } colour_t;   // each 0 to 255

// Every frame goes: draw_begin, some shapes, draw_end
void draw_begin(void);   // wipe the previous frame
void draw_end(void);     // send the new one

// The shapes below don't count in screen pixels. They count in units of a view,
// so the same face can be drawn at any size and in any place: the view starts at
// left, top on the screen, and each unit is `scale` pixels. At first: 0, 0, 1.
void draw_view(float left, float top, float scale);

// In all of these, strength is how solid the colour is: 1 = solid, 0 = invisible

// A thick line with round ends, and a circle
void draw_line(float ax, float ay, float bx, float by, float radius, colour_t c, float strength);
void draw_circle(float x, float y, float radius, colour_t c, float strength);

// A line that starts with one thickness and ends with another: tears, hearts, "!"
void draw_taper(float ax, float ay, float a_radius,
                float bx, float by, float b_radius, colour_t c, float strength);

// A pen line through up to DOTS points. closed joins the last one to the first.
void draw_path(const dot_t *points, int count, bool closed, float pen, colour_t c, float strength);

// A closed, filled shape
void draw_solid(const dot_t *points, int count, float pen, colour_t c, float strength);

// A circle outline
void draw_ring(float x, float y, float radius, float pen, colour_t c, float strength);

// A pupil: a circle that is cut off where it would stick out of the eye
void draw_circle_inside(const loop_t *loop, float cx, float cy, float pen,
                        float x, float y, float radius, colour_t c);

// Until draw_clip_off, only paint inside this circle (what you see through a lens)
void draw_clip(float x, float y, float radius);
void draw_clip_off(void);

// Not affected by the view: left and top are screen pixels.
// A small picture in one colour, such as a letter. Two pixels in a byte, 0 to 15 each.
void draw_mask(const uint8_t *shades, int width, int height, int left, int top, colour_t c);
