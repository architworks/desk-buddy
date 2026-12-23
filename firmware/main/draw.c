#include "draw.h"
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "screen.h"

// Every shape answers one question: how far is this pixel from your edge?
// Negative = inside, 0 = on the edge, positive = outside.
typedef float (*distance_fn)(const void *shape, float x, float y);

static inline float smaller(float a, float b) { return a < b ? a : b; }
static inline float larger(float a, float b)  { return a > b ? a : b; }
static inline float limit(float v, float low, float high) { return smaller(larger(v, low), high); }

// ---- Which rows have something on them? -------------------------------

typedef struct { int top, bottom; } rows_t;
static const rows_t NOTHING = { SCREEN_H, -1 };

static rows_t now    = { SCREEN_H, -1 };        // rows painted in this frame
static rows_t before = { 0, SCREEN_H - 1 };     // rows painted in the last one (at first: assume all)

void draw_begin(void)
{
    if (before.bottom >= before.top)
        memset(picture[before.top], 0, (before.bottom - before.top + 1) * sizeof(picture[0]));
    now = NOTHING;
}

void draw_end(void)
{
    // Send the rows we painted, plus the ones we wiped
    int top    = now.top < before.top ? now.top : before.top;
    int bottom = now.bottom > before.bottom ? now.bottom : before.bottom;
    if (bottom >= top) screen_show(top, bottom);
    before = now;
}

// ---- From view units to screen pixels ---------------------------------

static struct { float left, top, scale; } view = { 0, 0, 1 };

void draw_view(float left, float top, float scale)
{
    view.left = left;
    view.top = top;
    view.scale = scale;
}

static inline float px(float x) { return view.left + x * view.scale; }
static inline float py(float y) { return view.top + y * view.scale; }

// ---- Painting ----------------------------------------------------------

static struct { bool on; float x, y, radius; } clip;

void draw_clip(float x, float y, float radius)
{
    clip.on = true;
    clip.x = px(x);
    clip.y = py(y);
    clip.radius = radius * view.scale;
}

void draw_clip_off(void) { clip.on = false; }

// Paint any shape, looking only at pixels inside the box around it.
// strength: 1 = solid, 0 = invisible
// From here on, everything is in screen pixels.
static void paint(distance_fn distance, const void *shape,
                  float left, float top, float right, float bottom,
                  colour_t c, float strength)
{
    if (clip.on) {
        left = larger(left, clip.x - clip.radius);   right  = smaller(right, clip.x + clip.radius);
        top  = larger(top, clip.y - clip.radius);    bottom = smaller(bottom, clip.y + clip.radius);
    }
    int x0 = larger(left - 1, 0), x1 = smaller(right + 1, SCREEN_W - 1);
    int y0 = larger(top - 1, 0),  y1 = smaller(bottom + 1, SCREEN_H - 1);
    if (strength <= 0.01f || x1 < x0 || y1 < y0) return;
    strength = smaller(strength, 1);

    if (y0 < now.top) now.top = y0;
    if (y1 > now.bottom) now.bottom = y1;

    // The colour in RGB565 sizes: red 0-31, green 0-63, blue 0-31
    float cr = limit(c.r, 0, 255) * (31 / 255.0f);
    float cg = limit(c.g, 0, 255) * (63 / 255.0f);
    float cb = limit(c.b, 0, 255) * (31 / 255.0f);
    uint16_t solid = (int)(cr + 0.5f) << 11 | (int)(cg + 0.5f) << 5 | (int)(cb + 0.5f);

    for (int y = y0; y <= y1; y++) {
        int x = x0;
        while (x <= x1) {
            float d = distance(shape, x, y);
            if (clip.on) {
                float ex = x - clip.x, ey = y - clip.y;
                d = larger(d, sqrtf(ex * ex + ey * ey) - clip.radius);
            }

            // Smooth edge: a pixel the edge passes through is only partly covered
            float amount = limit(0.5f - d, 0, 1) * strength;

            // Shortcut: moving one pixel changes the distance by 1 at most. So if
            // the edge is 10 pixels away, the next 9 pixels give the same answer.
            // (0.9 is a safety margin, because tapered lines change a little faster.)
            int same = ((d < 0 ? -d : d) - 0.5f) * 0.9f;
            if (same < 1) same = 1;
            if (same > x1 - x + 1) same = x1 - x + 1;

            uint16_t *p = &picture[y][x];
            x += same;
            if (amount <= 0) continue;                     // outside: nothing to do
            if (amount >= 1) {                             // fully inside: just copy
                while (same--) *p++ = solid;
                continue;
            }
            for (; same--; p++) {                          // in between: mix with what's there
                float r = *p >> 11, g = (*p >> 5) & 63, b = *p & 31;
                r += (cr - r) * amount;
                g += (cg - g) * amount;
                b += (cb - b) * amount;
                *p = (int)(r + 0.5f) << 11 | (int)(g + 0.5f) << 5 | (int)(b + 0.5f);
            }
        }
    }
}

// ---- Shape 1: a thick line --------------------------------------------

typedef struct { float ax, ay, dx, dy, inv, radius, grow; } line_t;

static float line_distance(const void *shape, float x, float y)
{
    const line_t *l = shape;
    float fx = x - l->ax, fy = y - l->ay;

    // How far along the line is the nearest point? 0 = start, 1 = end
    float along = limit((fx * l->dx + fy * l->dy) * l->inv, 0, 1);

    float ex = fx - l->dx * along, ey = fy - l->dy * along;
    return sqrtf(ex * ex + ey * ey) - (l->radius + l->grow * along);
}

void draw_taper(float ax, float ay, float a_radius,
                float bx, float by, float b_radius, colour_t c, float strength)
{
    ax = px(ax);  ay = py(ay);  a_radius *= view.scale;
    bx = px(bx);  by = py(by);  b_radius *= view.scale;
    float r = larger(a_radius, b_radius);
    if (r < 0.3f) return;
    float dx = bx - ax, dy = by - ay, length2 = dx * dx + dy * dy;
    line_t l = { ax, ay, dx, dy, length2 > 0 ? 1 / length2 : 0, a_radius, b_radius - a_radius };
    paint(line_distance, &l, smaller(ax, bx) - r, smaller(ay, by) - r,
          larger(ax, bx) + r, larger(ay, by) + r, c, strength);
}

void draw_line(float ax, float ay, float bx, float by, float radius, colour_t c, float strength)
{
    draw_taper(ax, ay, radius, bx, by, radius, c, strength);
}

void draw_circle(float x, float y, float radius, colour_t c, float strength)
{
    draw_taper(x, y, radius, x, y, radius, c, strength);
}

// ---- Shape 2: a ring ---------------------------------------------------

typedef struct { float x, y, radius, pen; } ring_t;

static float ring_distance(const void *shape, float x, float y)
{
    const ring_t *r = shape;
    float ex = x - r->x, ey = y - r->y;
    return fabsf(sqrtf(ex * ex + ey * ey) - r->radius) - r->pen;
}

void draw_ring(float x, float y, float radius, float pen, colour_t c, float strength)
{
    x = px(x);  y = py(y);  radius *= view.scale;  pen *= view.scale;
    ring_t r = { x, y, radius, pen };
    float out = radius + pen;
    paint(ring_distance, &r, x - out, y - out, x + out, y + out, c, strength);
}

// ---- Shape 3: points joined up ----------------------------------------

typedef struct {
    int count;                        // how many pieces of outline
    float x[DOTS], y[DOTS];           // where each piece starts
    float dx[DOTS], dy[DOTS];         // the step to its other end
    float inv[DOTS];                  // 1 / length squared, worked out once
    float left, right, top, bottom;   // the box around it
    float pen;
    float cut_x, cut_y, cut_radius;   // only for draw_circle_inside

    // Things that stay the same along a whole row of pixels, so we work them
    // out once per row and not once per pixel
    float row;
    float py[DOTS], py_dy[DOTS];
    int crossings;
    float cross_x[DOTS];              // where this row crosses the outline
} placed_t;

static void place(placed_t *l, const dot_t *points, int count, bool closed,
                  float cx, float cy, float pen)
{
    pen *= view.scale;
    l->left = l->top = 1e9f;
    l->right = l->bottom = -1e9f;
    l->pen = pen;
    l->row = -1e9f;
    l->count = 0;

    for (int i = 0; i < count; i++) {
        float x = px(cx + points[i].x), y = py(cy + points[i].y);
        l->left = smaller(l->left, x - pen);   l->right  = larger(l->right, x + pen);
        l->top  = smaller(l->top, y - pen);    l->bottom = larger(l->bottom, y + pen);

        if (i == count - 1 && !closed) break;
        const dot_t *next = &points[(i + 1) % count];
        float dx = px(cx + next->x) - x, dy = py(cy + next->y) - y;
        float length2 = dx * dx + dy * dy;
        if (length2 < 1e-6f && l->count > 0) continue;    // two dots in the same place

        int n = l->count++;
        l->x[n] = x;    l->y[n] = y;
        l->dx[n] = dx;  l->dy[n] = dy;
        l->inv[n] = length2 > 1e-6f ? 1 / length2 : 0;
    }
}

static void start_row(placed_t *l, float y)
{
    l->row = y;
    l->crossings = 0;
    for (int i = 0; i < l->count; i++) {
        l->py[i] = y - l->y[i];
        l->py_dy[i] = l->py[i] * l->dy[i];
        int j = i + 1 < l->count ? i + 1 : 0;
        if ((l->y[i] > y) != (l->y[j] > y))
            l->cross_x[l->crossings++] = l->x[i] + l->dx[i] * l->py[i] / l->dy[i];
    }
}

// Distance to the outline itself, never negative
static float outline_distance(placed_t *l, float x, float y)
{
    if (y != l->row) start_row(l, y);
    float nearest2 = 1e9f;
    for (int i = 0; i < l->count; i++) {
        float fx = x - l->x[i];
        float along = limit((fx * l->dx[i] + l->py_dy[i]) * l->inv[i], 0, 1);
        float ex = fx - l->dx[i] * along, ey = l->py[i] - l->dy[i] * along;
        nearest2 = smaller(nearest2, ex * ex + ey * ey);
    }
    return sqrtf(nearest2);
}

static float path_distance(const void *shape, float x, float y)
{
    placed_t *l = (placed_t *)shape;
    return outline_distance(l, x, y) - l->pen;
}

static float solid_distance(const void *shape, float x, float y)
{
    placed_t *l = (placed_t *)shape;
    float d = outline_distance(l, x, y);

    // Walk right from the pixel. Crossing the outline an odd number of times
    // means we started inside it.
    int inside = 0;
    for (int i = 0; i < l->crossings; i++)
        if (l->cross_x[i] > x) inside = !inside;
    return (inside ? -d : d) - l->pen;
}

static float inside_distance(const void *shape, float x, float y)
{
    const placed_t *l = shape;
    float ex = x - l->cut_x, ey = y - l->cut_y;
    float circle = sqrtf(ex * ex + ey * ey) - l->cut_radius;
    if (circle > 1) return circle;                         // outside the circle anyway
    return larger(circle, solid_distance(shape, x, y) + 2.5f * view.scale);
}

void draw_path(const dot_t *points, int count, bool closed, float pen, colour_t c, float strength)
{
    placed_t l;
    place(&l, points, count, closed, 0, 0, pen);
    paint(path_distance, &l, l.left, l.top, l.right, l.bottom, c, strength);
}

void draw_solid(const dot_t *points, int count, float pen, colour_t c, float strength)
{
    placed_t l;
    place(&l, points, count, true, 0, 0, pen);
    paint(solid_distance, &l, l.left, l.top, l.right, l.bottom, c, strength);
}

void draw_circle_inside(const loop_t *loop, float cx, float cy, float pen,
                        float x, float y, float radius, colour_t c)
{
    if (radius < 0.5f) return;
    placed_t l;
    place(&l, loop->dot, DOTS, true, cx, cy, pen);

    // Usually the eye is wide open and nothing needs cutting off
    float sx = px(x), sy = py(y), sr = radius * view.scale;
    if (solid_distance(&l, sx, sy) + 2.5f * view.scale < -sr) {
        draw_circle(x, y, radius, c, 1);
        return;
    }
    l.cut_x = sx;
    l.cut_y = sy;
    l.cut_radius = sr;
    paint(inside_distance, &l, sx - sr, sy - sr, sx + sr, sy + sr, c, 1);
}

// ---- Letters -----------------------------------------------------------

void draw_mask(const uint8_t *shades, int width, int height, int left, int top, colour_t c)
{
    if (width <= 0 || top >= SCREEN_H || top + height <= 0) return;
    if (top < now.top) now.top = top < 0 ? 0 : top;
    if (top + height - 1 > now.bottom) now.bottom = top + height > SCREEN_H ? SCREEN_H - 1 : top + height - 1;

    int cr = c.r * 31 / 255, cg = c.g * 63 / 255, cb = c.b * 31 / 255;
    for (int i = 0; i < width * height; i++) {
        int shade = i & 1 ? shades[i / 2] & 15 : shades[i / 2] >> 4;
        int x = left + i % width, y = top + i / width;
        if (!shade || x < 0 || x >= SCREEN_W || y < 0 || y >= SCREEN_H) continue;
        uint16_t *p = &picture[y][x];
        int r = *p >> 11, g = (*p >> 5) & 63, b = *p & 31;
        r += (cr - r) * shade / 15;
        g += (cg - g) * shade / 15;
        b += (cb - b) * shade / 15;
        *p = r << 11 | g << 5 | b;
    }
}
