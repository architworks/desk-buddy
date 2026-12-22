#include "shapes.h"
#include <math.h>

#define HALF (DOTS / 2)
#define PI   3.14159265f

// Push a circle outwards a little, so it looks slightly square
static float squarer(float v) { return copysignf(powf(fabsf(v), 0.82f), v); }

// Dot i along the top has a partner straight below it, on the way back along
// the bottom. Moving the two rows apart opens the shape. When they are the
// same, we see a single line.
void shape_make(const shape_t *s, loop_t *out)
{
    const float w = s->w, h = s->h;

    for (int i = 0; i < HALF; i++) {
        float part = (float)i / (HALF - 1);      // 0 at the left, 1 at the right
        float across = 2 * part - 1;             // -1 at the left, 1 at the right
        float c = cosf(PI * part), sn = sinf(PI * part);   // half a circle, left to right
        dot_t top = { 0, 0 }, bottom;

        switch (s->kind) {
        case ROUND_:
            top    = (dot_t){ -w * squarer(c), -h * squarer(sn) };
            bottom = (dot_t){ top.x, -top.y };
            break;
        case HILL_:
            top = bottom = (dot_t){ -w * c, h / 2 - h * sn };
            break;
        case BOWL_:
            top = bottom = (dot_t){ -w * c, h * sn - h / 2 };
            break;
        case ARROW_:
            top = bottom = (dot_t){ w - 2 * w * fabsf(across), h * across };
            break;
        case FLAT_:
            top = bottom = (dot_t){ w * across, h * across };
            break;
        case GRIN_:
            top    = (dot_t){ w * across, -0.4f * h };
            bottom = (dot_t){ -w * squarer(c), h * squarer(sn) - 0.4f * h };
            break;
        case LID_: {
            float lid = s->a + (s->b - s->a) * part;       // from the outer to the inner corner
            top    = (dot_t){ w * across, lid };
            bottom = (dot_t){ -w * c, fmaxf(h * sn, lid) };
            break;
        }
        default:
            bottom = top;
        }
        out->dot[i] = top;
        out->dot[DOTS - 1 - i] = bottom;
    }
}

void shape_mirror(loop_t *loop)
{
    for (int i = 0; i < DOTS; i++) loop->dot[i].x = -loop->dot[i].x;
}

void shape_scale(const loop_t *in, float x, float y, loop_t *out)
{
    for (int i = 0; i < DOTS; i++)
        out->dot[i] = (dot_t){ in->dot[i].x * x, in->dot[i].y * y };
}
