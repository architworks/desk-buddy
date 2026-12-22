// Ready-made loops for eyes and mouths.
#pragma once
#include "draw.h"

typedef enum { NO_SHAPE, ROUND_, HILL_, BOWL_, ARROW_, FLAT_, GRIN_, LID_ } shape_kind_t;
typedef struct { shape_kind_t kind; float w, h, a, b; } shape_t;

// w = half the width, h = height or half-height
#define ROUND(w, h)   { ROUND_, w, h, 0, 0 }     // open eye, or a round mouth
#define HILL(w, h)    { HILL_, w, h, 0, 0 }      // closed happy eye; a frown
#define BOWL(w, h)    { BOWL_, w, h, 0, 0 }      // closed resting eye; a smile
#define ARROW(w, h)   { ARROW_, w, h, 0, 0 }     // >
#define FLAT(w, tilt) { FLAT_, w, tilt, 0, 0 }   // a straight mouth
#define GRIN(w, h)    { GRIN_, w, h, 0, 0 }      // wide open mouth: flat top, round bottom
#define LID(w, outer, inner, h) { LID_, w, h, outer, inner }   // straight eyelid, round bottom

void shape_make(const shape_t *shape, loop_t *out);
void shape_mirror(loop_t *loop);                       // the same thing for the other eye
void shape_scale(const loop_t *in, float x, float y, loop_t *out);
